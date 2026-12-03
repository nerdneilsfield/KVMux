#include "app/recording.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
}

using namespace std::chrono_literals;

static void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

static kvmux::VideoFrame frame(int width = 64, int height = 64) {
  kvmux::VideoFrame value;
  value.arrival = std::chrono::steady_clock::now();
  value.frame = {av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }};
  value.frame->format = AV_PIX_FMT_YUV420P;
  value.frame->width = width;
  value.frame->height = height;
  require(av_frame_get_buffer(value.frame.get(), 32) >= 0, "frame buffer");
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      value.frame->data[0][y * value.frame->linesize[0] + x] =
          static_cast<std::uint8_t>(32 + 192 * x / width);
  for (int plane = 1; plane < 3; ++plane)
    for (int y = 0; y < height / 2; ++y)
      std::fill_n(value.frame->data[plane] + y * value.frame->linesize[plane],
                  width / 2, 128);
  return value;
}

// Stride is wider than the width, and the limited range lives on VideoFrame.
// That is the CPU frame process_raw builds from macOS 420v. AVFrame.color_range
// stays unspecified, as it does in that path.
static kvmux::VideoFrame nv12_frame() {
  constexpr int width = 64;
  constexpr int height = 48;
  constexpr int stride = 96;
  kvmux::VideoFrame value;
  value.arrival = std::chrono::steady_clock::now();
  value.color_range = kvmux::ColorRange::limited;
  value.frame = {av_frame_alloc(),
                 [](AVFrame* frame) { av_frame_free(&frame); }};
  auto* frame = value.frame.get();
  require(frame != nullptr, "nv12 frame");
  frame->format = AV_PIX_FMT_NV12;
  frame->width = width;
  frame->height = height;
  const auto bytes = static_cast<std::size_t>(stride) * (height + height / 2);
  auto* storage = static_cast<std::uint8_t*>(av_malloc(bytes));
  require(storage != nullptr, "nv12 storage");
  std::fill_n(storage, bytes, 0);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      storage[static_cast<std::size_t>(y * stride + x)] =
          static_cast<std::uint8_t>(16 + (219 * x) / (width - 1));
    }
  }
  const auto chroma = static_cast<std::size_t>(stride) * height;
  std::fill_n(storage + chroma, static_cast<std::size_t>(stride) * (height / 2),
              128);
  frame->buf[0] =
      av_buffer_create(storage, bytes, av_buffer_default_free, nullptr, 0);
  if (frame->buf[0] == nullptr) {
    av_free(storage);
    require(false, "nv12 buffer");
  }
  frame->data[0] = storage;
  frame->data[1] = storage + chroma;
  frame->linesize[0] = stride;
  frame->linesize[1] = stride;
  frame->extended_data = frame->data;
  return value;
}

static kvmux::RecordingStatus wait_snapshot(
    kvmux::Recording& recording, const std::filesystem::path& previous = {}) {
  for (int i = 0; i < 500; ++i) {
    auto status = recording.status();
    if ((!status.last_snapshot_path.empty() &&
         status.last_snapshot_path != previous) ||
        !status.snapshot_error.empty())
      return status;
    std::this_thread::sleep_for(10ms);
  }
  return recording.status();
}

static kvmux::RecordingStatus wait(kvmux::Recording& recording,
                                   kvmux::RecordingState desired) {
  for (int i = 0; i < 200; ++i) {
    auto status = recording.status();
    if (status.state == desired ||
        status.state == kvmux::RecordingState::failed)
      return status;
    std::this_thread::sleep_for(10ms);
  }
  return recording.status();
}

static void parse_output(const std::filesystem::path& path,
                         int expected_width = 0, int expected_height = 0) {
  AVFormatContext* context = nullptr;
  const auto utf8_path = path.u8string();
  require(avformat_open_input(&context,
                              reinterpret_cast<const char*>(utf8_path.c_str()),
                              nullptr, nullptr) >= 0,
          "open output");
  require(avformat_find_stream_info(context, nullptr) >= 0, "stream info");
  bool found = false;
  for (unsigned i = 0; i < context->nb_streams; ++i)
    found |= context->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO;
  if (expected_width) {
    const AVCodecParameters* parameters = nullptr;
    for (unsigned i = 0; i < context->nb_streams; ++i)
      if (context->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        parameters = context->streams[i]->codecpar;
    require(parameters && parameters->width == expected_width &&
                parameters->height == expected_height,
            "crop dimensions");
  }
  avformat_close_input(&context);
  require(found && std::filesystem::file_size(path) > 0,
          "video stream/output bytes");
}

static void require_nonblank_jpeg(const std::filesystem::path& path) {
  AVFormatContext* format = nullptr;
  const auto utf8_path = path.u8string();
  require(avformat_open_input(&format,
                              reinterpret_cast<const char*>(utf8_path.c_str()),
                              nullptr, nullptr) >= 0,
          "open JPEG");
  const int stream =
      av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  require(stream >= 0, "find JPEG stream");
  const auto* codec =
      avcodec_find_decoder(format->streams[stream]->codecpar->codec_id);
  AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;
  require(context, "allocate JPEG decoder");
  require(avcodec_parameters_to_context(
              context, format->streams[stream]->codecpar) >= 0 &&
              avcodec_open2(context, codec, nullptr) >= 0,
          "open JPEG decoder");
  AVPacket* packet = av_packet_alloc();
  AVFrame* decoded = av_frame_alloc();
  bool received = false;
  while (!received && av_read_frame(format, packet) >= 0) {
    if (packet->stream_index == stream &&
        avcodec_send_packet(context, packet) >= 0)
      received = avcodec_receive_frame(context, decoded) >= 0;
    av_packet_unref(packet);
  }
  require(received && decoded->data[0], "decode JPEG");
  std::uint8_t minimum = 255, maximum = 0;
  for (int y = 0; y < decoded->height; ++y)
    for (int x = 0; x < decoded->width; ++x) {
      const auto value = decoded->data[0][y * decoded->linesize[0] + x];
      minimum = std::min(minimum, value);
      maximum = std::max(maximum, value);
    }
  av_frame_free(&decoded);
  av_packet_free(&packet);
  avcodec_free_context(&context);
  avformat_close_input(&format);
  require(maximum - minimum > 32, "JPEG contains visible image content");
}

static void require_crop(const std::optional<kvmux::FrameCrop>& crop,
                         unsigned x, unsigned y, unsigned width,
                         unsigned height, const char* message) {
  const kvmux::FrameCrop value = crop.value_or(kvmux::FrameCrop{});
  require(crop.has_value() && value.x == x && value.y == y &&
              value.width == width && value.height == height,
          message);
}

// Display pixels below are chosen so each expected source edge is an exact
// half or whole source pixel. The numbers are the pixels that drag covers,
// not the floor/ceil expression in crop_from_display.
static void require_region_confirm_mapping() {
  // Fitted video 200x200 at the origin, source 100x100: two display pixels
  // cover one source pixel. Drag (3, 1) -> (81, 41):
  //   3 px = 1.5 source px, first included column is 1
  //   1 px = 0.5 source px, first included row is 0
  //   81 px = 40.5 source px, exclusive end column is 41
  //   41 px = 20.5 source px, exclusive end row is 21
  const auto partial =
      kvmux::crop_from_display(0, 0, 200, 200, 3, 1, 81, 41, 100, 100);
  require_crop(partial, 1, 0, 40, 21, "partial region");
  const auto reversed =
      kvmux::crop_from_display(0, 0, 200, 200, 81, 41, 3, 1, 100, 100);
  require_crop(reversed, 1, 0, 40, 21, "reversed drag");
  // 4 display px is exactly source column 2, so a press and release on that
  // point covers no area.
  require(!kvmux::crop_from_display(0, 0, 200, 200, 4, 2, 4, 2, 100, 100),
          "empty drag");

  // Fitted video at (8, 4), 128x96, source 64x48. The drag starts on the
  // fitted video's top-left and ends on its bottom-right, so the crop is the
  // whole 64x48 frame.
  const auto full =
      kvmux::crop_from_display(8, 4, 128, 96, 8, 4, 136, 100, 64, 48);
  require_crop(full, 0, 0, 64, 48, "fitted video is the whole frame");
  // This drag contains that fitted video, including area outside it.
  const auto covered =
      kvmux::crop_from_display(8, 4, 128, 96, -20, -10, 400, 300, 64, 48);
  require_crop(covered, 0, 0, 64, 48, "drag covering the fitted video");
}

static kvmux::RecordingStatus wait_scroll(kvmux::Recording& recording,
                                          kvmux::ScrollCaptureState desired) {
  for (int i = 0; i < 200; ++i) {
    auto status = recording.status();
    if (status.scroll_state == desired ||
        status.scroll_state == kvmux::ScrollCaptureState::failed)
      return status;
    std::this_thread::sleep_for(10ms);
  }
  return recording.status();
}

// Edges below are the pixels the drag covers. Expected crops are those edges
// snapped by hand: left/top to the even pixel at or before, right/bottom to
// the even pixel at or after, then clipped to the even frame size.
static void require_even_region_alignment() {
  // 316+551 = 867, next even edge 868. 387+261 = 648, already even.
  // Top moves 387 -> 386. Width 868-316 = 552. Height 648-386 = 262.
  require_crop(kvmux::align_even_crop({316, 387, 551, 261}, 1920, 1080), 316,
               386, 552, 262, "logged region");
  // Pixel (100,100) ends at 101. Both ends move to 102, so the crop is 2x2.
  require_crop(kvmux::align_even_crop({100, 100, 1, 1}, 1920, 1080), 100, 100,
               2, 2, "one pixel");
  // Last column of a 1920-wide frame. Left becomes 1918 and right stays 1920.
  require_crop(kvmux::align_even_crop({1919, 0, 1, 10}, 1920, 1080), 1918, 0, 2,
               10, "right edge");
  // 101x81 frame has an even limit of 100x80. Crop ends at 101 and 81.
  require_crop(kvmux::align_even_crop({98, 78, 3, 3}, 101, 81), 98, 78, 2, 2,
               "odd frame clamp");
  require(!kvmux::align_even_crop({100, 80, 1, 1}, 101, 81),
          "odd frame last pixel");
  require(!kvmux::align_even_crop({0, 0, 0, 4}, 1920, 1080), "empty crop");
  require(!kvmux::align_even_crop({10, 10, 20, 20}, 16, 16), "outside frame");
}

static void require_scroll_even_crop(const std::filesystem::path& directory) {
  kvmux::Recording recording(directory);
  auto source = frame(64, 48);
  require(!recording.start_scroll(source, kvmux::FrameCrop{0, 0, 63, 48}),
          "odd scroll crop rejected");
  const auto rejected = recording.status();
  require(rejected.scroll_state == kvmux::ScrollCaptureState::idle,
          "odd scroll stays idle");
  require(!rejected.scroll_error.empty(), "odd scroll error");
  require(recording.start_scroll(source, kvmux::FrameCrop{0, 0, 64, 48}),
          "even scroll crop accepted");
  const auto started =
      wait_scroll(recording, kvmux::ScrollCaptureState::capturing);
  require(started.scroll_state == kvmux::ScrollCaptureState::capturing,
          started.scroll_error.c_str());
  require(started.scroll_width == 64 && started.scroll_height == 48,
          "scroll crop size");
  recording.cancel_scroll("test");
  const auto idle = wait_scroll(recording, kvmux::ScrollCaptureState::idle);
  require(idle.scroll_state == kvmux::ScrollCaptureState::idle,
          "scroll cancel returns idle");
  recording.shutdown();
}

static kvmux::VideoFrame textured_scroll_frame(int width, int height,
                                               int scroll_y) {
  kvmux::VideoFrame value;
  value.arrival = std::chrono::steady_clock::now();
  value.frame = {av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }};
  value.frame->format = AV_PIX_FMT_YUV420P;
  value.frame->width = width;
  value.frame->height = height;
  require(av_frame_get_buffer(value.frame.get(), 32) >= 0,
          "passive scroll frame buffer");
  for (int y = 0; y < height; ++y) {
    const unsigned gy = static_cast<unsigned>(y + scroll_y);
    const unsigned line = gy / 14U;
    const unsigned in_line = gy % 14U;
    const unsigned hash = (line * 2654435761U) ^ (line >> 3U);
    const unsigned margin_l = 8U + (hash % 16U);
    const unsigned margin_r =
        static_cast<unsigned>(width) - 8U - ((hash >> 4U) % 24U);
    for (int x = 0; x < width; ++x) {
      std::uint8_t luma = 240;
      if (in_line >= 3U && in_line <= 10U &&
          static_cast<unsigned>(x) >= margin_l &&
          static_cast<unsigned>(x) < margin_r) {
        const unsigned cell = static_cast<unsigned>(x) / 6U;
        const unsigned cell_hash =
            ((line + 17U) * 73856093U) ^ (cell * 19349663U);
        if (((cell_hash >> (in_line & 7U)) & 3U) != 0U &&
            (static_cast<unsigned>(x) % 6U) < 4U) {
          luma = static_cast<std::uint8_t>(28U + (cell_hash & 47U));
        }
      }
      value.frame
          ->data[0][static_cast<std::ptrdiff_t>(y) * value.frame->linesize[0] +
                    x] = luma;
    }
  }
  for (int plane = 1; plane < 3; ++plane)
    for (int y = 0; y < height / 2; ++y)
      std::fill_n(value.frame->data[plane] + static_cast<std::ptrdiff_t>(y) *
                                                 value.frame->linesize[plane],
                  width / 2, 128);
  return value;
}

static void require_passive_scroll(const std::filesystem::path& directory) {
  kvmux::Recording recording(directory);
  constexpr kvmux::FrameCrop crop{16, 20, 160, 120};
  require(recording.start_scroll(textured_scroll_frame(192, 160, 0), crop,
                                 kvmux::ScrollCaptureMode::passive),
          "passive scroll start");
  const auto started =
      wait_scroll(recording, kvmux::ScrollCaptureState::capturing);
  require(started.scroll_state == kvmux::ScrollCaptureState::capturing &&
              started.scroll_mode == kvmux::ScrollCaptureMode::passive,
          "passive scroll capturing");

  require(recording.sample_scroll(textured_scroll_frame(192, 160, 60)),
          "passive checkpoint sample");
  kvmux::RecordingStatus mid;
  for (int i = 0; i < 200; ++i) {
    mid = recording.status();
    if (mid.scroll_height == 180 ||
        mid.scroll_state == kvmux::ScrollCaptureState::failed)
      break;
    std::this_thread::sleep_for(10ms);
  }
  require(mid.scroll_height == 180 &&
              mid.scroll_tracking == kvmux::ScrollTrackingState::appended,
          "passive checkpoint appended");

  require(recording.sample_scroll(textured_scroll_frame(192, 160, 76)),
          "passive settling sample");
  for (int i = 0; i < 200; ++i) {
    mid = recording.status();
    if (mid.scroll_tracking == kvmux::ScrollTrackingState::settling ||
        mid.scroll_state == kvmux::ScrollCaptureState::failed)
      break;
    std::this_thread::sleep_for(10ms);
  }
  require(mid.scroll_tracking == kvmux::ScrollTrackingState::settling,
          "passive sample entered settling");

  require(recording.finish_scroll(), "passive scroll finish");
  const auto done = wait_scroll(recording, kvmux::ScrollCaptureState::idle);
  require(done.scroll_state == kvmux::ScrollCaptureState::idle &&
              done.scroll_error.empty() && !done.last_scroll_path.empty(),
          done.scroll_error.c_str());
  parse_output(done.last_scroll_path, 160, 196);
  require_nonblank_jpeg(done.last_scroll_path);
  recording.shutdown();
}

static void require_full_frame_recording(
    const std::filesystem::path& directory) {
  const auto crop =
      kvmux::crop_from_display(8, 4, 128, 96, 8, 4, 136, 100, 64, 48);
  require_crop(crop, 0, 0, 64, 48, "full-frame crop");
  kvmux::Recording recording(directory);
  auto source = frame(64, 48);
  require(recording.start(source, crop.value_or(kvmux::FrameCrop{})),
          "queue full-frame crop");
  const auto started = wait(recording, kvmux::RecordingState::recording);
  require(started.state == kvmux::RecordingState::recording,
          started.error.c_str());
  require(started.width == 64 && started.height == 48,
          "full-frame recording dimensions");
  require(recording.append(frame(64, 48)), "append full-frame recording");
  require(recording.stop(), "stop full-frame recording");
  const auto done = wait(recording, kvmux::RecordingState::idle);
  require(done.state == kvmux::RecordingState::idle, done.error.c_str());
  parse_output(done.output_path, 64, 48);
  recording.shutdown();

  kvmux::Recording odd(directory);
  require(!odd.start(frame(64, 48), kvmux::FrameCrop{0, 0, 63, 48}),
          "odd width crop rejected");
  require(odd.status().state == kvmux::RecordingState::idle, "odd stays idle");
  require(!odd.status().error.empty(), "odd crop error");
  odd.shutdown();
}

int main() {
  const auto directory =
      std::filesystem::temp_directory_path() / u8"kvmux-recording-测试";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);
  require_region_confirm_mapping();
  require_even_region_alignment();
  require_scroll_even_crop(directory);
  require_passive_scroll(directory);
  require_full_frame_recording(directory);
  kvmux::Recording recording(directory);
  auto first = frame();

  require(recording.start(first), "queue start");
  const auto started = wait(recording, kvmux::RecordingState::recording);
  require(started.state == kvmux::RecordingState::recording,
          started.error.c_str());
  require(started.output_path.extension() == ".mp4", "recording path");

  require(recording.snapshot(first), "queue snapshot during recording");
  kvmux::RecordingStatus snapshot;
  for (int i = 0; i < 200; ++i) {
    snapshot = recording.status();
    if (!snapshot.last_snapshot_path.empty() ||
        !snapshot.snapshot_error.empty())
      break;
    std::this_thread::sleep_for(10ms);
  }
  require(snapshot.snapshot_error.empty(), snapshot.snapshot_error.c_str());
  require(snapshot.last_snapshot_path.extension() == ".jpeg", "snapshot path");
  require(snapshot.output_path == started.output_path,
          "snapshot preserves recording path");
  parse_output(snapshot.last_snapshot_path);

  const auto full_snapshot_path = snapshot.last_snapshot_path;
  require(recording.snapshot(first, kvmux::FrameCrop{8, 12, 24, 20}),
          "queue crop snapshot");
  for (int i = 0; i < 200; ++i) {
    snapshot = recording.status();
    if (snapshot.last_snapshot_path != full_snapshot_path ||
        !snapshot.snapshot_error.empty())
      break;
    std::this_thread::sleep_for(10ms);
  }
  require(snapshot.snapshot_error.empty(), snapshot.snapshot_error.c_str());
  parse_output(snapshot.last_snapshot_path, 24, 20);

  kvmux::Recording high_resolution(directory);
  auto four_k = frame(3840, 2160);
  require(high_resolution.snapshot(four_k), "queue 4K full snapshot");
  auto four_k_snapshot = wait_snapshot(high_resolution);
  require(four_k_snapshot.snapshot_error.empty(),
          four_k_snapshot.snapshot_error.c_str());
  parse_output(four_k_snapshot.last_snapshot_path, 3840, 2160);
  require_nonblank_jpeg(four_k_snapshot.last_snapshot_path);
  const auto four_k_full_path = four_k_snapshot.last_snapshot_path;
  require(
      high_resolution.snapshot(four_k, kvmux::FrameCrop{641, 359, 1280, 720}),
      "queue 4K region snapshot");
  four_k_snapshot = wait_snapshot(high_resolution, four_k_full_path);
  require(four_k_snapshot.snapshot_error.empty(),
          four_k_snapshot.snapshot_error.c_str());
  parse_output(four_k_snapshot.last_snapshot_path, 1280, 720);
  require_nonblank_jpeg(four_k_snapshot.last_snapshot_path);
  high_resolution.shutdown();

  require(recording.snapshot(first, kvmux::FrameCrop{60, 0, 8, 8}),
          "queue invalid crop");
  for (int i = 0; i < 200 && recording.status().snapshot_error.empty(); ++i)
    std::this_thread::sleep_for(10ms);
  require(!recording.status().snapshot_error.empty(), "reject invalid crop");
  require(recording.append(frame()), "append");
  require(recording.pause(), "pause");
  require(!recording.append(frame()), "paused rejects frame");
  std::this_thread::sleep_for(20ms);
  require(recording.stop(), "stop paused");
  const auto done = wait(recording, kvmux::RecordingState::idle);
  require(done.state == kvmux::RecordingState::idle, done.error.c_str());
  require(done.output_path == started.output_path, "completed recording path");
  parse_output(done.output_path);

  kvmux::Recording cropped(directory);
  auto cropped_first = frame();
  require(cropped.start(cropped_first, kvmux::FrameCrop{8, 12, 24, 20}),
          "queue cropped start");
  const auto cropped_started = wait(cropped, kvmux::RecordingState::recording);
  require(cropped_started.state == kvmux::RecordingState::recording,
          cropped_started.error.c_str());
  require(cropped_started.width == 24 && cropped_started.height == 20,
          "cropped recording status dimensions");
  require(cropped.append(frame()), "append cropped recording");
  require(cropped.stop(), "stop cropped recording");
  const auto cropped_done = wait(cropped, kvmux::RecordingState::idle);
  require(cropped_done.state == kvmux::RecordingState::idle,
          cropped_done.error.c_str());
  parse_output(cropped_done.output_path, 24, 20);
  cropped.shutdown();
  recording.shutdown();

  kvmux::Recording nv12(directory);
  auto nv12_first = nv12_frame();
  require(nv12.snapshot(nv12_first), "queue nv12 snapshot");
  const auto nv12_shot = wait_snapshot(nv12);
  require(nv12_shot.snapshot_error.empty(), nv12_shot.snapshot_error.c_str());
  parse_output(nv12_shot.last_snapshot_path, 64, 48);
  require_nonblank_jpeg(nv12_shot.last_snapshot_path);
  require(nv12.start(nv12_first), "queue nv12 recording");
  const auto nv12_started = wait(nv12, kvmux::RecordingState::recording);
  require(nv12_started.state == kvmux::RecordingState::recording,
          nv12_started.error.c_str());
  require(nv12.append(nv12_frame()), "append nv12");
  require(nv12.stop(), "stop nv12");
  const auto nv12_done = wait(nv12, kvmux::RecordingState::idle);
  require(nv12_done.state == kvmux::RecordingState::idle,
          nv12_done.error.c_str());
  parse_output(nv12_done.output_path, 64, 48);

  kvmux::Recording nv12_crop(directory);
  require(nv12_crop.start(nv12_frame(), kvmux::FrameCrop{8, 4, 32, 24}),
          "queue nv12 cropped recording");
  const auto nv12_crop_started =
      wait(nv12_crop, kvmux::RecordingState::recording);
  require(nv12_crop_started.state == kvmux::RecordingState::recording,
          nv12_crop_started.error.c_str());
  require(nv12_crop_started.width == 32 && nv12_crop_started.height == 24,
          "nv12 cropped recording dimensions");
  require(nv12_crop.append(nv12_frame()), "append nv12 crop");
  require(nv12_crop.stop(), "stop nv12 crop");
  const auto nv12_crop_done = wait(nv12_crop, kvmux::RecordingState::idle);
  require(nv12_crop_done.state == kvmux::RecordingState::idle,
          nv12_crop_done.error.c_str());
  parse_output(nv12_crop_done.output_path, 32, 24);
  nv12_crop.shutdown();
  nv12.shutdown();
  std::filesystem::remove_all(directory);
  std::cout << "JPEG snapshots and full/cropped MP4 outputs parsed\n";
}
