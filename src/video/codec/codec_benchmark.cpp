// Manual codec measurement. No capture device, sockets, rendering or display.
#include "video/codec/codec_benchmark.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kvmux {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
constexpr int width = 3840, height = 2160, count = benchmark_frames;
using Frames = std::array<AvFramePtr, 12>;

Frames make_frames() {
  Frames frames;
  int offset = 0;
  for (auto& frame : frames) {
    frame = {av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); }};
    if (!frame) throw std::bad_alloc();
    frame->width = width;
    frame->height = height;
    frame->format = AV_PIX_FMT_NV12;
    frame->color_range = AVCOL_RANGE_MPEG;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->sample_aspect_ratio = {1, 1};
    if (av_frame_get_buffer(frame.get(), 32) < 0) throw std::bad_alloc();
    for (int y = 0; y < height; ++y) {
      auto* row =
          frame->data[0] + static_cast<std::ptrdiff_t>(y) * frame->linesize[0];
      for (int x = 0; x < width; ++x) {
        const int r = y + offset;
        int luma = (x / 640 + r / 360) % 2 ? 65 : 180;
        if (r % 24 < 13 && x % 12 < 8 && x % 640 < 460)
          luma += (x / 12 + r / 24) % 2 ? 42 : -40;
        row[x] = static_cast<std::uint8_t>(luma + (x * y % 7));
      }
    }
    for (int y = 0; y < height / 2; ++y)
      for (int x = 0; x < width; ++x)
        frame->data[1][y * frame->linesize[1] + x] = static_cast<std::uint8_t>(
            96 + ((x / 640 + y / 180 + x % 2) % 2) * 64);
    offset += 4;
  }
  return frames;
}

double ms(Time start, Time end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}
StageTiming timing(std::vector<double> values) {
  const auto first = values.front();
  values.erase(values.begin());
  std::sort(values.begin(), values.end());
  return {first, values[(values.size() - 1) / 2],
          values[(values.size() * 95 + 99) / 100 - 1]};
}
void check(const CodecResult& r) {
  if (!r.ok()) throw std::runtime_error(r.message);
}

// Poll through backpressure and drain delayed frames at EOS.
template <class Codec, class Output, class Consume>
void pump(Codec& codec, Consume consume, auto submit, bool finish = false) {
  const auto deadline = Clock::now() + 5s;
  bool accepted = false;
  while (Clock::now() < deadline) {
    if (!accepted) {
      auto r = submit();
      if (r.status != CodecStatus::again) {
        check(r);
        accepted = true;
      }
    }
    Output output;
    auto r = codec.poll(output);
    if (r.status == CodecStatus::end_of_stream && finish && accepted) return;
    if (r.status == CodecStatus::again) {
      if (accepted && !finish) return;
      std::this_thread::sleep_for(1ms);
    } else {
      check(r);
      consume(std::move(output));
    }
  }
  throw std::runtime_error("Codec made no progress for 5 seconds");
}

}  // namespace
BenchmarkResult benchmark_codec(VideoCodec codec, std::atomic<int>& progress,
                                std::stop_token stop) {
  const auto frames = make_frames();
  if (stop.stop_requested()) return {};

  CodecConfig config;
  config.width = width;
  config.height = height;
  config.codec = codec;
  config.generation = 1;
  std::string error;
  auto encoder = create_video_encoder(CodecBackend::automatic, error);
  check(encoder->configure(config));
  std::array<Time, count> arrivals{}, encoded{}, submitted{}, decoded{};
  std::binary_semaphore empty(1), ready(0);
  EncodedAccessUnit slot;
  std::stop_source stopped;
  auto receiver = std::async(std::launch::async, [&] {
    std::string reason;
    auto decoder = create_video_decoder(CodecBackend::automatic, reason);
    check(decoder->configure(config));
    std::size_t received = 0;
    auto consume = [&](const VideoFrame& frame) {
      if (frame.sequence != received + 1)
        throw std::runtime_error("Unexpected decoded sequence");
      decoded.at(received++) = Clock::now();
      progress.store(static_cast<int>(received), std::memory_order_relaxed);
    };
    while (!stopped.stop_requested() && !stop.stop_requested()) {
      if (!ready.try_acquire_for(100ms)) continue;
      auto unit = std::exchange(slot, {});
      empty.release();
      if (stop.stop_requested()) return std::string{};
      if (!unit.capture_sequence) {
        pump<VideoDecoder, VideoFrame>(
            *decoder, consume, [&] { return decoder->finish(); }, true);
        if (received != count)
          throw std::runtime_error("Missing decoded frames");
        return decoder->diagnostic().detail;
      }
      submitted.at(unit.capture_sequence - 1) = Clock::now();
      pump<VideoDecoder, VideoFrame>(*decoder, consume,
                                     [&] { return decoder->submit(unit); });
    }
    return std::string{};
  });
  // The consumer must exit before its borrowed frame slot is destroyed.
  struct StopOnExit {
    std::stop_source& source;
    ~StopOnExit() { source.request_stop(); }
  } guard{stopped};
  auto send = [&](EncodedAccessUnit unit) {
    if (unit.capture_sequence)
      encoded.at(unit.capture_sequence - 1) = Clock::now();
    if (stop.stop_requested()) return;
    if (!empty.try_acquire_for(5s)) {
      if (receiver.wait_for(0s) == std::future_status::ready)
        (void)receiver.get();
      throw std::runtime_error("Decoder stalled");
    }
    slot = std::move(unit);
    ready.release();
  };
  auto start = Clock::now();
  for (std::size_t i = 0; i < count; ++i) {
    if (stop.stop_requested()) return {};
    if (i == 1) start = Clock::now();
    if (i)
      std::this_thread::sleep_until(
          start + std::chrono::nanoseconds((static_cast<std::int64_t>(i) - 1) *
                                           1000000000LL / 60));
    EncoderInput input;
    input.frame = frames[i % frames.size()];
    input.generation = 1;
    input.capture_sequence = i + 1;
    input.pts_ns = 1 + static_cast<std::int64_t>(i) * 1000000000LL / 60;
    arrivals[i] = input.arrival = Clock::now();
    pump<VideoEncoder, EncodedAccessUnit>(
        *encoder, send, [&] { return encoder->submit(input); });
  }
  pump<VideoEncoder, EncodedAccessUnit>(
      *encoder, send, [&] { return encoder->finish(); }, true);
  send({});
  const auto detail = receiver.get();
  if (stop.stop_requested()) return {};
  std::vector<double> enc, dec, all;
  for (std::size_t i = 0; i < count; ++i) {
    enc.push_back(ms(arrivals[i], encoded[i]));
    dec.push_back(ms(submitted[i], decoded[i]));
    all.push_back(ms(arrivals[i], decoded[i]));
  }
  return {timing(std::move(enc)),
          timing(std::move(dec)),
          timing(std::move(all)),
          (count - 1) * 1000 / ms(arrivals[1], decoded.back()),
          encoder->diagnostic().detail,
          detail};
}
}  // namespace kvmux
