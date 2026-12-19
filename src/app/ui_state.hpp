#pragma once

#include <SDL3/SDL.h>
#include <imgui.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/kvm_session.hpp"
#include "app/recording.hpp"
#include "network/relay_client.hpp"
#include "support/config.hpp"
#include "support/diagnostics.hpp"
#include "video/codec/codec_benchmark.hpp"

namespace kvmux {

// One link's display text. `ready` is the predicate the status dot and the
// connections auto-close already shared: video uses video_fresh, control
// uses ControlConnectionState::ready. `hint` stays empty until a caller has
// a sentence that is neither the state label nor the raw error.
struct LinkStatus {
  std::string state;
  std::string error;
  std::string hint;
  bool ready{false};
};

inline const char* capture_state_label(CaptureState state) {
  switch (state) {
    case CaptureState::stopped:
      return "已停止";
    case CaptureState::starting:
      return "正在启动";
    case CaptureState::streaming:
      return "正在采集";
    case CaptureState::stopping:
      return "正在停止";
    case CaptureState::permission_denied:
      return "无访问权限";
    case CaptureState::fault:
      return "故障";
  }
  return "未知";
}
inline const char* control_state_label(ControlConnectionState state) {
  switch (state) {
    case ControlConnectionState::disconnected:
      return "未连接";
    case ControlConnectionState::opening:
      return "正在连接";
    case ControlConnectionState::monitoring:
      return "USB 未就绪";
    case ControlConnectionState::clearing:
      return "正在释放键鼠";
    case ControlConnectionState::ready:
      return "已就绪";
    case ControlConnectionState::stalled:
      return "连接停滞";
    case ControlConnectionState::reconnecting:
      return "正在重新连接";
    case ControlConnectionState::fault:
      return "故障";
    case ControlConnectionState::stopping:
      return "正在停止";
  }
  return "未知";
}
inline const char* recording_state_label(RecordingState state) {
  switch (state) {
    case RecordingState::idle:
      return "空闲";
    case RecordingState::starting:
      return "正在启动";
    case RecordingState::recording:
      return "录制中";
    case RecordingState::paused:
      return "已暂停";
    case RecordingState::stopping:
      return "正在停止";
    case RecordingState::failed:
      return "失败";
  }
  return "未知";
}
inline const char* input_state_label(InputState state) {
  switch (state) {
    case InputState::preview:
      return "预览";
    case InputState::arming:
      return "正在接管";
    case InputState::captured:
      return "已接管";
    case InputState::recovering:
      return "正在恢复";
    case InputState::releasing:
      return "正在释放";
    case InputState::fault:
      return "故障";
  }
  return "未知";
}
inline const char* text_paste_error_label(TextPasteError error) {
  switch (error) {
    case TextPasteError::none:
      return "已就绪";
    case TextPasteError::empty:
      return "请输入文本。";
    case TextPasteError::bare_carriage_return:
      return "不支持单独的回车符。";
    case TextPasteError::non_ascii:
      return "文本包含非 ASCII 字符。";
    case TextPasteError::unsupported:
      return "文本包含不支持的字符。";
    case TextPasteError::invalid_utf8:
      return "文本包含无效的 UTF-8 编码，未发送。";
    case TextPasteError::surrogate:
      return "文本包含 Unicode 代理项，未发送。";
    case TextPasteError::above_bmp:
      return "文本包含基本多文种平面以外的字符，未发送。";
    case TextPasteError::control:
      return "文本包含不支持的控制字符，未发送。";
    case TextPasteError::num_lock:
      return "目标电脑的 Num Lock 未开启或状态未知，未发送按键。";
    case TextPasteError::too_long:
      return "文本长度不能超过 65,536 个字符。";
    case TextPasteError::canceled:
      return "粘贴已取消。";
  }
  return "无法处理当前文本。";
}
inline const char* paste_cancel_message(PasteCancelReason reason) {
  switch (reason) {
    case PasteCancelReason::none:
    case PasteCancelReason::user:
      return "粘贴已取消。";
    case PasteCancelReason::key_press:
      return "检测到按键，粘贴已取消。";
    case PasteCancelReason::focus_lost:
      return "窗口失去焦点，粘贴已取消。";
    case PasteCancelReason::video_stale:
      return "画面中断，粘贴已取消。";
    case PasteCancelReason::ui_stall:
      return "界面无响应，粘贴已取消。";
    case PasteCancelReason::link_lost:
      return "控制链路中断，粘贴已取消。";
    case PasteCancelReason::ack_timeout:
      return "设备应答超时，粘贴已取消。";
    case PasteCancelReason::device_fault:
      return "控制设备故障，粘贴已取消。";
    case PasteCancelReason::shutdown:
      return "正在退出，粘贴已取消。";
    case PasteCancelReason::not_ready:
      return "当前无法开始粘贴。";
    case PasteCancelReason::unknown:
      return "粘贴已停止（原因未知）";
  }
  return "粘贴已取消。";
}
inline const char* debug_text_paste_error(TextPasteError error) {
  switch (error) {
    case TextPasteError::none:
      return "idle";
    case TextPasteError::empty:
      return "error-empty";
    case TextPasteError::bare_carriage_return:
      return "error-line-ending";
    case TextPasteError::non_ascii:
      return "error-non-ascii";
    case TextPasteError::unsupported:
      return "error-unsupported";
    case TextPasteError::invalid_utf8:
      return "error-invalid-utf8";
    case TextPasteError::surrogate:
      return "error-surrogate";
    case TextPasteError::above_bmp:
      return "error-above-bmp";
    case TextPasteError::control:
      return "error-control";
    case TextPasteError::num_lock:
      return "error-num-lock";
    case TextPasteError::too_long:
      return "error-too-long";
    case TextPasteError::canceled:
      return "canceled";
  }
  return "error-unknown";
}
inline const char* debug_recording_state(RecordingState state) {
  switch (state) {
    case RecordingState::idle:
      return "idle";
    case RecordingState::starting:
      return "starting";
    case RecordingState::recording:
      return "recording";
    case RecordingState::paused:
      return "paused";
    case RecordingState::stopping:
      return "stopping";
    case RecordingState::failed:
      return "failed";
  }
  return "unknown";
}
inline const char* decoder_backend_label(CodecBackend backend) {
  switch (backend) {
    case CodecBackend::automatic:
      return "自动";
    case CodecBackend::videotoolbox:
      return "VideoToolbox";
    case CodecBackend::ffmpeg_software:
      return "FFmpeg 软件解码";
    case CodecBackend::d3d11va:
      return "D3D11VA";
    case CodecBackend::nvv4l2:
      return "Jetson NVV4L2";
    case CodecBackend::cuda:
      return "CUDA";
    case CodecBackend::vaapi:
      return "VAAPI";
    case CodecBackend::media_foundation:
      return "Media Foundation";
    case CodecBackend::nvenc:
      return "NVENC";
    case CodecBackend::jetson_gstreamer:
      return "Jetson GStreamer";
  }
  return "未知";
}
inline std::string mode_text(const CaptureMode& mode) {
  return std::to_string(mode.width) + "x" + std::to_string(mode.height) +
         " @ " + std::to_string(mode.frame_rate.numerator) + "/" +
         std::to_string(mode.frame_rate.denominator) + " " +
         mode.device_format_name;
}
inline const char* link_error_token(const LinkStatus& link) {
  return link.error.empty() ? "none" : "present";
}
inline bool link_has_hint(const LinkStatus& link) { return !link.hint.empty(); }

inline LinkStatus make_video_link(const KvmSessionSnapshot& snapshot) {
  LinkStatus link;
  link.state =
      snapshot.capture.state == CaptureState::streaming && !snapshot.video_fresh
          ? "正在等待视频帧"
          : capture_state_label(snapshot.capture.state);
  link.error = snapshot.capture.error;
  link.ready = snapshot.video_fresh;
  return link;
}
inline LinkStatus make_control_link(const KvmSessionSnapshot& snapshot) {
  LinkStatus link;
  link.state = control_state_label(snapshot.control.state);
  link.error = snapshot.control.error;
  link.ready = snapshot.control.state == ControlConnectionState::ready;
  return link;
}
inline bool links_ready(const LinkStatus& video, const LinkStatus& control,
                        bool require_control) {
  return video.ready && (!require_control || control.ready);
}

// Floating icon pointer gestures, owned before ImGui and remote routing.
// Keyboard and lifecycle events must still reach the session while the icon
// owns a click.
struct FloatingMenuIcon {
  ImVec2 pos{16.F, 64.F};
  static constexpr float size = 32.F;
  Uint32 buttons{}, abandoned_buttons{};
  bool cancelled{}, clicked{}, dragging{}, visible{};
  ImVec2 press{}, offset{}, shown{};

  void clamp(float width, float height) {
    pos.x = std::clamp(pos.x, 0.F, std::max(0.F, width - size));
    pos.y = std::clamp(pos.y, 0.F, std::max(0.F, height - size));
  }
  bool contains(float x, float y) const {
    return x >= pos.x && x < pos.x + size && y >= pos.y && y < pos.y + size;
  }
  bool consume(const SDL_Event& event, bool enabled, float width,
               float height) {
    clamp(width, height);
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
        event.type == SDL_EVENT_WINDOW_MINIMIZED ||
        event.type == SDL_EVENT_WINDOW_HIDDEN) {
      abandoned_buttons |= buttons;
      buttons = 0;
      dragging = false;
      cancelled = true;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        (abandoned_buttons & SDL_BUTTON_MASK(event.button.button))) {
      abandoned_buttons &= ~SDL_BUTTON_MASK(event.button.button);
      return true;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
      abandoned_buttons &= ~SDL_BUTTON_MASK(event.button.button);
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        (buttons || (enabled && contains(event.button.x, event.button.y)))) {
      if (!buttons) {
        cancelled = event.button.button != SDL_BUTTON_LEFT;
        press = {event.button.x, event.button.y};
        offset = {press.x - pos.x, press.y - pos.y};
      } else
        cancelled = true;
      buttons |= SDL_BUTTON_MASK(event.button.button);
      return true;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        (buttons & SDL_BUTTON_MASK(event.button.button))) {
      buttons &= ~SDL_BUTTON_MASK(event.button.button);
      clicked = !buttons && !cancelled && !dragging &&
                contains(event.button.x, event.button.y);
      if (!buttons) dragging = false;
      return true;
    }
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
      if (buttons) {
        const float dx = event.motion.x - press.x;
        const float dy = event.motion.y - press.y;
        if (!cancelled && (dragging || dx * dx + dy * dy >= 16.F)) {
          dragging = true;
          pos = {event.motion.x - offset.x, event.motion.y - offset.y};
          clamp(width, height);
        }
        return true;
      }
      return enabled && contains(event.motion.x, event.motion.y);
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL)
      return buttons ||
             (enabled && contains(event.wheel.mouse_x, event.wheel.mouse_y));
    return false;
  }
};

enum class ConnectionPage { connect, share, input };
struct ConnectionForm {
  ConnectionPage page{ConnectionPage::connect};
  bool same_relay{true};
  VideoSource video_source{VideoSource::local};
  ControlTarget control_target{ControlTarget::local_serial};
  VideoSource draft_video{VideoSource::local};
  ControlTarget draft_control{ControlTarget::local_serial};
  char video_host[64]{"127.0.0.1"};
  char control_host[64]{"127.0.0.1"};
  int video_control_port{17000};
  int video_port{17001};
  int control_relay_port{17000};
  std::vector<DeviceInfo> devices;
  std::vector<CaptureMode> modes;
  std::vector<SerialPortInfo> ports;
  std::vector<CaptureMode> modes2;
  bool scanning{};
  int selected_device{-1};
  int selected_mode{-1};
  int selected_port{-1};
  int selected_device2{-1};
  int selected_mode2{-1};
  std::string primary_device_id;
  std::string second_device_id;
  bool close_connections_when_ready{false};
  bool open_connections{false};
  bool capture_only{false};
  bool screen2_open{false};
  std::chrono::steady_clock::time_point next_serial_scan{};
};

enum class NoticeSource { general, recording, region, benchmark };
struct MediaUi {
  NoticeSource source{};
  bool new_error{};
  std::string media_message;
  std::chrono::steady_clock::time_point notice_until{};
  std::filesystem::path displayed_recording_path;
  std::string displayed_recording_error;
  bool media_is_error{false};
  std::filesystem::path displayed_snapshot_path;
  std::filesystem::path displayed_scroll_path;
  std::string displayed_snapshot_error;
  std::string displayed_scroll_error;
  bool snapshot_queued{false};
  std::optional<FrameCrop> saved_region;
  bool region_selecting{false};
  bool region_dragging{false};
  bool region_ready{false};
  bool region_confirm_requested{false};
  bool region_buttons{false};
  Rect region_confirm_hit{};
  Rect region_cancel_hit{};
  bool scroll_active{false};
  bool scroll_passive{false};
  bool scroll_waiting{}, scroll_source_changed{};
  bool scroll_automatic{}, scroll_fixed_step{};
  std::uint32_t scroll_no_progress{};
  std::optional<std::pair<std::uint64_t, std::uint64_t>> scroll_sample_after;
  std::optional<std::pair<std::uint64_t, std::uint64_t>> scroll_last_submitted;
  std::chrono::steady_clock::time_point scroll_next_sample_at{}, scroll_until{};
  ImVec2 region_start{};
  ImVec2 region_end{};
  Rect displayed_video_rect{};
};

struct PasteUi {
  std::array<char, 65537> buffer{};
  std::size_t removed{0};
  TextPasteError error{TextPasteError::none};
  PasteCancelReason cancel_reason{PasteCancelReason::none};
  std::size_t clipboard_loaded_bytes{0};
  std::size_t clipboard_loaded_characters{0};
  bool open{false};
  bool hex_open{false};
  bool hex_draft{};
  bool was_active{false};
  bool cancelled{false};
  bool seen_active{false};
};

struct OverlayFlags {
  bool show_status{true};
  bool fullscreen{false};
  bool diagnostics_open{false};
  bool chrome_visible{true};
  double chrome_until{0.0};
  double captured_at{0.0};
  bool was_captured{false};
  bool open_floating_menu{false};
  bool popup_open{false};
  bool local_ui_input_seen{false};
  std::string dismissed_errors;

  FloatingMenuIcon menu_icon{};
  std::vector<ImVec4> local_regions;
};

// Use the same visible rectangle for drawing and next frame's input.
inline bool overlay_fits(const OverlayFlags& overlay, ImVec2 pos, ImVec2 size) {
  return std::none_of(overlay.local_regions.begin(),
                      overlay.local_regions.end(), [&](const ImVec4& r) {
                        return pos.x < r.z && pos.y < r.w &&
                               pos.x + size.x > r.x && pos.y + size.y > r.y;
                      });
}

// Share this machine: settings the panel edits, and the text main refreshes.
// `encoding` indexes kShareEncodings: MJPEG, then H.264/H.265 quality/size.
enum class SharePhase { idle, starting, running, stopping };
inline constexpr const char* kShareEncodings[] = {
    "MJPEG 直通", "H.264（画质优先）", "H.264（体积优先）", "H.265（画质优先）",
    "H.265（体积优先）"};
struct ShareUi {
  SharePhase phase{SharePhase::idle};
  bool rebinding{};
  relay::MediaReason media_reason{relay::MediaReason::none};
  std::optional<CaptureState> capture_state;
  std::optional<ControlConnectionState> control_state;
  int encoding{0};
  char bind_address[64]{"127.0.0.1"};
  int control_port{17000};
  int video_port{17001};
  std::string error;
  std::string status;
};

enum class ToolPage { none, doctor, benchmark, guide, about };
struct BenchmarkUi {
  VideoCodec codec{VideoCodec::h264};
  std::atomic<int> progress{};
  std::atomic_bool stop{false};
  std::optional<BenchmarkResult> result;
  std::string error;
  std::future<BenchmarkResult> worker;
};
struct UiState {
  ToolPage tool{ToolPage::none};
  BenchmarkUi benchmark;

  ConnectionForm connection;
  MediaUi media;
  PasteUi paste;
  ShareUi share;
  OverlayFlags overlay;
  Config* config{nullptr};
  Recording* recording{nullptr};
  SDL_Window* window{nullptr};
  bool debug{false};
  unsigned brand_texture{0};
  std::string last_debug_status;
};

// Read-only session picture for one frame. Link text is only `video` and
// `control`. Pointer and relay fields are filled after the calls that change
// them, matching the previous read points in the frame.
struct SessionView {
  KvmSessionSnapshot snapshot{};
  LinkStatus video{};
  LinkStatus control{};
  RecordingStatus recording{};
  TextPasteSnapshot paste{};
  bool retiring{false};
  bool captured{false};
  bool remote_input{false};
  bool relative_capture{false};
  bool valid_visible_cpu_frame{false};
  const VideoFrame* frame{nullptr};
  std::string resolution{"--"};
  DiagnosticsSnapshot diagnostics{};
  bool relay_video_open{false};
  bool relay_control_open{false};
  unsigned video_retry{}, control_retry{};
  std::optional<double> video_bytes_per_second;
  std::optional<double> control_bytes_per_second;
  std::optional<relay::ClientVideoSnapshot> relay_video;
  InputPointerSnapshot pointer{};
  int renderer_width{0};
  int renderer_height{0};
  std::uintptr_t texture{0};
  bool has_texture{false};
};

enum class UiActionKind {
  set_keep_alive,
  set_capture_only,
  refresh_devices,
  rebuild_local,
  connect_relay,
  disconnect_relay,
  enumerate_modes,
  enumerate_screen2_modes,
  start_preview,
  connect_serial,
  disconnect_serial,
  open_screen2,
  close_screen2,
  set_mouse_mode,
  set_relative_gain,
  send_special,
  set_host_key,
  cancel_text_paste,
  start_text_paste,
  start_windows_hex_paste,
  activate_control,
  set_video_rect,
  start_share,
  stop_share,
};

// Drawn panels append these. The frame loop runs each panel's list before
// the next panel uses the session, in the order the widgets produced them.
struct UiAction {
  UiActionKind kind{};
  bool flag{false};
  double gain{};
  std::uint16_t usage{};
  SpecialKeys special{SpecialKeys::control_alt_delete};
  MouseMode mouse{MouseMode::absolute};
  Rect video_rect{};
  std::string text;
};

struct UiActions {
  std::vector<UiAction> items;
  void add(UiAction action) { items.push_back(std::move(action)); }
};

inline void clear_notice(MediaUi& media, NoticeSource source) {
  if (media.source != source) return;
  media.media_message.clear();
  media.media_is_error = false;
}

inline void set_media_notice(MediaUi& media, std::string text, bool error,
                             NoticeSource source = NoticeSource::general) {
  media.source = source;
  media.new_error = error;
  media.media_message = std::move(text);
  media.media_is_error = error;
  media.notice_until =
      std::chrono::steady_clock::now() + std::chrono::seconds(4);
}

// Saves the dragged rectangle into MediaUi. A failed confirm stays in
// selection so the user can drag again.
inline void commit_region(MediaUi& media, int width, int height) {
  const auto mapped =
      width > 0 && height > 0
          ? crop_from_display(
                media.displayed_video_rect.x, media.displayed_video_rect.y,
                media.displayed_video_rect.width,
                media.displayed_video_rect.height, media.region_start.x,
                media.region_start.y, media.region_end.x, media.region_end.y,
                static_cast<unsigned>(width), static_cast<unsigned>(height))
          : std::nullopt;
  const FrameCrop raw = mapped.value_or(FrameCrop{});
  const auto crop = mapped ? align_even_crop(raw, static_cast<unsigned>(width),
                                             static_cast<unsigned>(height))
                           : std::nullopt;
  if (mapped && crop) {
    spdlog::debug("region align: raw={}x{}+{},{} aligned={}x{}+{},{}",
                  mapped->width, mapped->height, mapped->x, mapped->y,
                  crop->width, crop->height, crop->x, crop->y);
    media.saved_region = crop;
    set_media_notice(media, "选区已保存", false);
    media.region_selecting = false;
    media.region_dragging = false;
    media.region_ready = false;
    media.region_confirm_requested = false;
    media.region_buttons = false;
  } else {
    set_media_notice(media, mapped ? "选区至少需要 2 × 2 像素" : "请扩大选区",
                     true, NoticeSource::region);
  }
}

inline void begin_region_selection(MediaUi& media) {
  media.region_selecting = true;
  media.region_dragging = false;
  media.region_ready = false;
  media.region_confirm_requested = false;
  media.region_buttons = false;
  spdlog::debug("region select: enter");
}

inline void cancel_region_selection(MediaUi& media, const char* reason) {
  const bool active =
      media.region_selecting || media.region_dragging || media.region_ready;
  media.region_selecting = false;
  media.region_dragging = false;
  media.region_ready = false;
  media.region_confirm_requested = false;
  media.region_buttons = false;
  if (active) {
    clear_notice(media, NoticeSource::region);
    spdlog::debug("region cancel: reason={}", reason != nullptr ? reason : "-");
  }
}

inline bool confirm_region_selection(MediaUi& media, int width, int height) {
  if (!media.region_selecting) return false;
  commit_region(media, width, height);
  if (!media.region_selecting && media.saved_region) {
    const FrameCrop& crop = *media.saved_region;
    spdlog::debug("region confirm: x={} y={} width={} height={}", crop.x,
                  crop.y, crop.width, crop.height);
    return true;
  }
  spdlog::debug("region confirm: rejected message={}", media.media_message);
  return false;
}

inline void clear_saved_region(MediaUi& media) {
  if (!media.saved_region) return;
  const FrameCrop crop = *media.saved_region;
  media.saved_region.reset();
  set_media_notice(media, "选区已清除", false);
  spdlog::debug("region clear: x={} y={} width={} height={}", crop.x, crop.y,
                crop.width, crop.height);
}

inline void clear_scroll_ui(MediaUi& media) noexcept {
  media.scroll_active = false;
  media.scroll_passive = false;
  media.scroll_waiting = media.scroll_source_changed = false;
  media.scroll_automatic = media.scroll_fixed_step = false;
  media.scroll_no_progress = 0;
  media.scroll_sample_after.reset();
  media.scroll_last_submitted.reset();
  media.scroll_next_sample_at = {};
  media.scroll_until = {};
}

inline bool decoded_video_fresh(
    const KvmSessionSnapshot& snapshot,
    std::chrono::steady_clock::time_point now) noexcept {
  return snapshot.video_fresh && snapshot.video.processed_frames > 0 &&
         snapshot.video.latest_arrival !=
             std::chrono::steady_clock::time_point{} &&
         now - snapshot.video.latest_arrival < std::chrono::milliseconds(500);
}

inline bool control_ready_for_wheel_scroll(const KvmSessionSnapshot& snapshot,
                                           bool capture_only) noexcept {
  return !capture_only && snapshot.input_state == InputState::preview &&
         snapshot.control.state == ControlConnectionState::ready &&
         snapshot.control.target_usb_ready &&
         snapshot.control.release_confirmed;
}

}  // namespace kvmux
