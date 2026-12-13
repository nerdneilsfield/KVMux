#include <SDL3/SDL.h>
#include <glad/gl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "app/capture_mode_query.hpp"
#include "app/event_router.hpp"
#include "app/inter_font.hpp"
#include "app/kvm_session.hpp"
#include "app/recording.hpp"
#include "app/ui_panels.hpp"
#include "app/ui_state.hpp"
#include "app/ui_theme.hpp"
#include "control/serial_worker.hpp"
#include "network/relay_client.hpp"
#include "network/relay_selection.hpp"
#include "network/relay_server.hpp"
#include "render/video_renderer.hpp"
#include "support/config.hpp"
#include "support/diagnostics.hpp"

namespace {
using namespace kvmux;

// Swap interval is per drawable on some GL platforms and per context on
// others, so skip the call only when both already hold the wanted value.
struct SwapInterval {
  SDL_WindowID window{};
  int value{-1};
};
void set_swap_interval(SwapInterval& window_state, int& context_value,
                       SDL_Window* window, int value) {
  const auto id = SDL_GetWindowID(window);
  if (window_state.window == id && window_state.value == value &&
      context_value == value)
    return;
  if (!SDL_GL_SetSwapInterval(value)) return;
  window_state = {id, value};
  context_value = value;
}

struct TrafficRate {
  std::optional<relay::TrafficSnapshot> baseline;
  std::chrono::steady_clock::time_point sampled_at{};
  std::optional<double> bytes_per_second;
  void clear() noexcept {
    baseline.reset();
    bytes_per_second.reset();
  }
};

// Capture source, CH9329 sink and relay server for "Share this machine".
// Member order makes the destructor stop the server before the sources it
// reads. stop() joins threads, so destroy this off the UI thread.
struct ShareHost {
  std::unique_ptr<CaptureSource> capture;
  std::unique_ptr<Ch9329ControlSink> sink;
  std::unique_ptr<relay::RelayServer> server;

  // Like KvmSession::shutdown, give the serial worker time to send the key and
  // button release before the sink is destroyed; its own destructor waits only
  // 50 ms.
  ~ShareHost() {
    server.reset();
    if (!sink) return;
    sink->disconnect();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < deadline &&
           sink->snapshot().state != ControlConnectionState::disconnected)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  // Mirrors kvmux-relay --serve. A null mode_index means no capture, an empty
  // serial means no sink.
  bool start(const relay::ServerOptions& options,
             const std::vector<CaptureMode>& modes,
             std::optional<std::size_t> mode_index, const std::string& serial,
             int baud, std::uint8_t address, std::string& error) {
    try {
      if (mode_index) {
        const auto mode = relay::select_mode(modes, mode_index, options.codec,
                                             relay::ModeSelection::advertised);
        capture = create_platform_capture_source();
        capture->start(modes[mode]);
        if (capture->snapshot().state == CaptureState::fault) {
          error = capture->snapshot().error;
          return false;
        }
      }
      if (!serial.empty()) {
        sink = std::make_unique<Ch9329ControlSink>();
        sink->connect(serial, baud, address);
      }
      server = std::make_unique<relay::RelayServer>(capture.get(), sink.get());
      return server->start(options, error);
    } catch (const std::exception& failure) {
      error = failure.what();
      return false;
    }
  }
  std::string status() const {
    std::string text =
        "Listening: " + std::to_string(server->control_port()) + " (control)";
    if (server->video_port())
      text += ", " + std::to_string(server->video_port()) + " (video)";
    const auto line = [&](const char* name, const char* state,
                          const std::string& detail) {
      text += std::string("\n") + name + ": " + state;
      if (!detail.empty()) text += " - " + detail;
    };
    if (capture) {
      const auto snapshot = capture->snapshot();
      line("Capture", capture_state_label(snapshot.state),
           snapshot.error.empty() ? mode_text(snapshot.actual_mode)
                                  : snapshot.error);
    }
    if (sink) {
      const auto snapshot = sink->snapshot();
      line("Control", control_state_label(snapshot.state), snapshot.error);
    }
    if (capture) {
      const auto media = server->snapshot();
      line("Media", relay::media_reason_name(media.last_reason), {});
      if (!media.encoder_diagnostic.empty())
        text += "\nEncoder: " + media.encoder_diagnostic;
    }
    return text;
  }
};

// Result of starting a ShareHost on a worker thread. A failed or cancelled
// start keeps its host so the UI thread can hand it to a stop task.
struct ShareStart {
  std::unique_ptr<ShareHost> host;
  std::string error;
  bool ok{false};
};

GLuint load_brand_texture() {
  const char* base = SDL_GetBasePath();
  if (!base) return 0;
  const std::string path = std::string(base) + "assets/branding/logo.png";
  SDL_Surface* loaded = SDL_LoadPNG(path.c_str());
  if (!loaded) {
    spdlog::warn("Cannot load brand icon: {}", SDL_GetError());
    return 0;
  }
  SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (!rgba) {
    spdlog::warn("Cannot convert brand icon: {}", SDL_GetError());
    return 0;
  }
  GLuint texture{};
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                  GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, rgba->pitch / 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rgba->w, rgba->h, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, rgba->pixels);
  glGenerateMipmap(GL_TEXTURE_2D);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glBindTexture(GL_TEXTURE_2D, 0);
  SDL_DestroySurface(rgba);
  return texture;
}

std::optional<std::filesystem::path> preference_file() {
  char* raw = SDL_GetPrefPath("kvmux", "kvmux");
  if (!raw) return std::nullopt;
  std::filesystem::path result(raw);
  SDL_free(raw);
  return result / "config.json";
}

void copy_host(char* dest, std::size_t size, const std::string& value) {
  if (size == 0) return;
  const auto count = std::min(size - 1, value.size());
  std::memcpy(dest, value.data(), count);
  dest[count] = '\0';
}

bool same_saved_mode(const CaptureMode& saved, const CaptureMode& listed) {
  return saved.width == listed.width && saved.height == listed.height &&
         saved.frame_rate == listed.frame_rate &&
         saved.device_format == listed.device_format &&
         saved.delivered_format == listed.delivered_format;
}

const char* listed_device_name(const ConnectionForm& form,
                               std::string_view stable_id) {
  for (const auto& device : form.devices) {
    if (device.stable_id == stable_id) {
      return device.display_name.empty() ? "(unnamed)"
                                         : device.display_name.c_str();
    }
  }
  return "(unknown device)";
}

void request_capture_modes(
    std::optional<std::future<std::vector<CaptureMode>>>& pending,
    KvmSession& session, const ConnectionForm& form, std::string stable_id,
    const char* screen) {
  spdlog::debug("Capture enumerate modes requested: device={} screen={}",
                listed_device_name(form, stable_id), screen);
  pending = session.enumerate_capture_modes(std::move(stable_id));
}

void store_connection(Config& config, const ConnectionForm& form) {
  config.video_source = form.video_source;
  config.control_target = form.control_target;
  config.video_host = form.video_host;
  const bool linked = form.same_relay &&
                      form.video_source == VideoSource::relay &&
                      form.control_target == ControlTarget::relay;
  config.control_host = linked ? form.video_host : form.control_host;
  config.video_control_port = form.video_control_port;
  config.video_port = form.video_port;
  config.control_relay_port =
      linked ? form.video_control_port : form.control_relay_port;
  if (form.selected_device >= 0 &&
      form.selected_device < static_cast<int>(form.devices.size())) {
    const auto& device =
        form.devices[static_cast<std::size_t>(form.selected_device)];
    config.capture_stable_id = device.stable_id;
    if (form.selected_mode >= 0 &&
        form.selected_mode < static_cast<int>(form.modes.size())) {
      config.capture_mode =
          form.modes[static_cast<std::size_t>(form.selected_mode)];
    }
    config.capture_mode.device_id = config.capture_stable_id;
  }
  if (form.selected_port >= 0 &&
      form.selected_port < static_cast<int>(form.ports.size())) {
    config.serial_port =
        form.ports[static_cast<std::size_t>(form.selected_port)].name;
  }
}

void load_connection(ConnectionForm& form, const Config& config) {
  form.video_source = config.video_source;
  form.control_target = config.control_target;
  form.draft_video = config.video_source;
  form.draft_control = config.control_target;
  copy_host(form.video_host, sizeof(form.video_host), config.video_host);
  copy_host(form.control_host, sizeof(form.control_host), config.control_host);
  form.video_control_port = config.video_control_port;
  form.video_port = config.video_port;
  form.control_relay_port = config.control_relay_port;
  form.same_relay = config.video_host == config.control_host &&
                    config.video_control_port == config.control_relay_port;
  form.capture_only = config.control_target == ControlTarget::none;
}

void collect_codepoints(std::vector<unsigned>& points, std::string_view text) {
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    unsigned codepoint = lead;
    std::size_t width = 1;
    if ((lead & 0xE0U) == 0xC0U && index + 1 < text.size()) {
      codepoint = (lead & 0x1FU) << 6U |
                  (static_cast<unsigned char>(text[index + 1]) & 0x3FU);
      width = 2;
    } else if ((lead & 0xF0U) == 0xE0U && index + 2 < text.size()) {
      codepoint = (lead & 0x0FU) << 12U |
                  (static_cast<unsigned char>(text[index + 1]) & 0x3FU) << 6U |
                  (static_cast<unsigned char>(text[index + 2]) & 0x3FU);
      width = 3;
    } else if ((lead & 0xF8U) == 0xF0U && index + 3 < text.size()) {
      codepoint = (lead & 0x07U) << 18U |
                  (static_cast<unsigned char>(text[index + 1]) & 0x3FU) << 12U |
                  (static_cast<unsigned char>(text[index + 2]) & 0x3FU) << 6U |
                  (static_cast<unsigned char>(text[index + 3]) & 0x3FU);
      width = 4;
    }
    index += width;
    if (codepoint >= 0x80U && codepoint <= 0xFFFFU) points.push_back(codepoint);
  }
}

const ImWchar* ui_chinese_ranges() {
  static const ImWchar* published = nullptr;
  static std::vector<ImWchar> ranges;
  if (published != nullptr) return published;
  constexpr std::string_view kText[] = {
      "连接",
      "显示",
      "输入",
      "媒体",
      "工具",
      "帮助",
      "连接检查性能测试实时诊断快速上手关于",
      "选择视频源 → 开始预览 → 连接控制 → 点击画面开始控制",
      "点击画面开始控制，Host 键：",
      "Local · Preview",
      "粘贴已取消。",
      "检测到按键，粘贴已取消。",
      "窗口失去焦点，粘贴已取消。",
      "画面中断，粘贴已取消。",
      "界面无响应，粘贴已取消。",
      "控制链路中断，粘贴已取消。",
      "设备应答超时，粘贴已取消。",
      "控制设备故障，粘贴已取消。",
      "正在退出，粘贴已取消。",
      "当前无法开始粘贴。",
      "粘贴已停止（原因未知）",
  };
  std::vector<unsigned> points;
  for (const auto text : kText) collect_codepoints(points, text);
  std::sort(points.begin(), points.end());
  points.erase(std::unique(points.begin(), points.end()), points.end());
  if (points.empty()) {
    ranges.push_back(0);
    published = ranges.data();
    return published;
  }
  unsigned start = points.front();
  unsigned previous = start;
  for (std::size_t i = 1; i < points.size(); ++i) {
    if (points[i] == previous + 1U) {
      previous = points[i];
      continue;
    }
    ranges.push_back(static_cast<ImWchar>(start));
    ranges.push_back(static_cast<ImWchar>(previous));
    start = previous = points[i];
  }
  ranges.push_back(static_cast<ImWchar>(start));
  ranges.push_back(static_cast<ImWchar>(previous));
  ranges.push_back(0);
  published = ranges.data();
  return published;
}

void load_ui_font() {
  ImGuiIO& io = ImGui::GetIO();
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;
  if (io.Fonts->AddFontFromMemoryTTF(
          const_cast<std::uint8_t*>(font::kInterRegular),
          static_cast<int>(font::kInterRegularSize), 13.F,
          &config) == nullptr) {
    spdlog::warn("UI font failed to load; using the built-in font");
    io.Fonts->AddFontDefault();
  }
}

void attach_cjk_fallback() {
  const ImWchar* ranges = ui_chinese_ranges();
  if (ranges == nullptr || ranges[0] == 0) return;
  struct Candidate {
    const char* path;
    unsigned index;
  };
  constexpr Candidate kCandidates[] = {
#if defined(_WIN32)
      {"C:/Windows/Fonts/msyh.ttc", 0},
      {"C:/Windows/Fonts/msyh.ttf", 0},
      {"C:/Windows/Fonts/simhei.ttf", 0},
#elif defined(__APPLE__)
      {"/System/Library/Fonts/PingFang.ttc", 0},
      {"/System/Library/Fonts/Hiragino Sans GB.ttc", 0},
      {"/System/Library/Fonts/STHeiti Light.ttc", 0},
#else
      {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 2},
      {"/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf", 0},
#endif
  };
  ImGuiIO& io = ImGui::GetIO();
  if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
  for (const auto& candidate : kCandidates) {
    std::error_code error;
    if (!std::filesystem::exists(candidate.path, error)) continue;
    ImFontConfig config;
    config.MergeMode = true;
    config.PixelSnapH = true;
    config.FontNo = candidate.index;
    config.Flags = ImFontFlags_NoLoadError;
    if (io.Fonts->AddFontFromFileTTF(candidate.path, 0.F, &config, ranges) !=
        nullptr) {
      spdlog::debug("UI Chinese font: path={} index={}", candidate.path,
                    candidate.index);
      return;
    }
  }
  spdlog::warn("UI Chinese font was not found");
}

}  // namespace

int main(int argc, char** argv) {
  bool debug = false, help = false;
  std::string log_file;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    if (argument == "--debug")
      debug = true;
    else if (argument == "--help")
      help = true;
    else if (argument == "--log-file") {
      if (i + 1 >= argc || std::string_view(argv[i + 1]).starts_with("--")) {
        std::cerr << "kvmux: --log-file requires a path\n";
        return 2;
      }
      if (!log_file.empty()) {
        std::cerr << "kvmux: Duplicate --log-file\n";
        return 2;
      }
      log_file = argv[++i];
      if (log_file.empty()) {
        std::cerr << "kvmux: --log-file requires a path\n";
        return 2;
      }
    } else {
      std::cerr << "kvmux: Unknown argument: " << argument
                << "\nUsage: kvmux [--debug] [--log-file PATH] [--help]\n";
      return 2;
    }
  }
  if (!configure_console_logging(debug, log_file, "kvmux")) return 2;
  const ConsoleLoggingSession logging_session;
  if (help) {
    std::cout
        << "Usage: kvmux [--debug] [--log-file PATH] [--help]\n"
           "  --debug     Write diagnostic logs to stderr (time, thread, "
           "level)\n"
           "  --log-file  Append the same log to PATH (10 MiB, 3 rotations)\n"
           "  --help      Show this help without starting the GUI\n";
    return 0;
  }
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
    spdlog::error("SDL initialization failed: {}", SDL_GetError());
    return 1;
  }
  auto pref = preference_file();
  Config config = pref ? load_config(*pref) : Config{};
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS,
                      SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
  SDL_Window* window = SDL_CreateWindow(
      "KVMux", config.window.width, config.window.height,
      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window) {
    SDL_Quit();
    return 1;
  }
  SDL_SetWindowMinimumSize(window, 960, 640);
  if (config.window.maximized) SDL_MaximizeWindow(window);
  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (!context ||
      !gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress))) {
    if (context) SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_GL_SetSwapInterval(config.vsync ? 1 : 0);
  SwapInterval main_swap, second_swap;
  int context_swap = -1;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().IniFilename = nullptr;
  theme::apply();
  theme::capture_unscaled_style();
  load_ui_font();
  attach_cjk_fallback();
  const GLuint brand_texture = load_brand_texture();
  ImGui_ImplSDL3_InitForOpenGL(window, context);
  ImGui_ImplOpenGL3_Init("#version 150");

  auto diagnostics = std::make_shared<Diagnostics>();
  auto session = std::make_unique<KvmSession>(diagnostics);
  Recording recording;
  UiState ui;
  ui.config = &config;
  ui.recording = &recording;
  ui.window = window;
  ui.debug = debug;
  ui.brand_texture = brand_texture;
  EventHost host;
  host.diagnostics = diagnostics.get();
  host.window = window;
  host.main_window_id = SDL_GetWindowID(window);
  (void)session->set_mouse_mode(config.mouse_mode);
  session->set_host_key(config.host_scancode);
  session->set_relative_gain(config.sensitivity);
  session->set_keep_alive(config.keep_alive);
  std::shared_ptr<relay::RelayClient> video_client;
  std::shared_ptr<relay::RelayClient> control_client;
  TrafficRate video_rate, control_rate;
  std::vector<std::future<void>> retired_sessions;
  auto retire_session = [&] {
    video_client.reset();
    control_client.reset();
    video_rate.clear();
    control_rate.clear();
    auto old = std::move(session);
    retired_sessions.push_back(
        std::async(std::launch::async, [old = std::move(old)]() mutable {
          old->shutdown();
          old.reset();
        }));
  };
  VideoRenderer renderer;
  UploadedFrame primary_uploaded;
  const auto drop_primary_texture = [&] {
    renderer.destroy();
    primary_uploaded = {};
  };
  SDL_Window* window2 = nullptr;
  SDL_WindowID second_window_id = 0;
  std::unique_ptr<KvmSession> session2;
  VideoRenderer renderer2;
  UploadedFrame second_uploaded;
  std::optional<VideoFrame> second_frame;
  std::optional<std::future<std::vector<CaptureMode>>> modes2_future;
  bool second_valid = false;
  bool second_upload_failed = false, second_display_failed = false;
  std::chrono::steady_clock::time_point second_uploaded_at{};
  const auto close_second = [&] {
    if (!window2) return;
    if (session->text_paste_active()) log_unknown_paste_cancel("close_second");
    session->release_control(PasteCancelReason::unknown);
    auto old = std::move(session2);
    retired_sessions.push_back(
        std::async(std::launch::async, [old = std::move(old)]() mutable {
          old->shutdown();
          old.reset();
        }));
    renderer2.destroy();
    second_uploaded = {};
    second_frame.reset();
    SDL_DestroyWindow(window2);
    window2 = nullptr;
    second_window_id = 0;
    ui.connection.second_device_id.clear();
    ui.connection.screen2_open = false;
    second_valid = host.second_focused = false;
    second_upload_failed = second_display_failed = false;
    host.remote_buttons = 0;
    host.close_second_requested = false;
    ui.connection.modes2.clear();
    modes2_future.reset();
    ui.connection.selected_mode2 = -1;
  };
  std::future<std::vector<DeviceInfo>> devices_future =
      session->enumerate_capture_devices();
  std::optional<std::future<std::vector<CaptureMode>>> modes_future;
  std::string primary_modes_queried;
  std::string serial_scan_note;
  std::optional<VideoFrame> current_frame;
  std::optional<std::pair<std::uint64_t, std::uint64_t>> recorded_frame;
  const auto rebuild_local_session = [&] {
    (void)recording.stop();
    if (ui.media.scroll_active) {
      recording.cancel_scroll("session-rebuild");
      clear_scroll_ui(ui.media);
    }
    close_second();
    retire_session();
    ui.connection.capture_only =
        ui.connection.control_target == ControlTarget::none;
    diagnostics = std::make_shared<Diagnostics>();
    session = std::make_unique<KvmSession>(diagnostics);
    ui.connection.devices.clear();
    ui.connection.modes.clear();
    ui.connection.selected_device = ui.connection.selected_mode = -1;
    modes_future.reset();
    primary_modes_queried.clear();
    devices_future = session->enumerate_capture_devices();
    current_frame.reset();
    drop_primary_texture();
    (void)session->set_mouse_mode(config.mouse_mode);
    session->set_capture_only(ui.connection.capture_only);
    session->set_host_key(config.host_scancode);
    session->set_relative_gain(config.sensitivity);
    session->set_keep_alive(config.keep_alive);
  };
  const auto connect_relay = [&] {
    auto& form = ui.connection;
    const bool want_video = form.video_source == VideoSource::relay;
    const bool want_control = form.control_target == ControlTarget::relay;
    const bool same = want_video && want_control &&
                      std::strcmp(form.video_host, form.control_host) == 0 &&
                      form.video_control_port == form.control_relay_port;
    std::shared_ptr<relay::RelayClient> new_video;
    std::shared_ptr<relay::RelayClient> new_control;
    const auto make_client = [&](relay::wire::RelayRole role, const char* host,
                                 int control, int video) {
      relay::ClientOptions options{host, static_cast<std::uint16_t>(control),
                                   static_cast<std::uint16_t>(video)};
      options.decoder_backend = config.decoder_backend;
      options.role = role;
      spdlog::debug("Remote: host={} control={} video={} role={}", host,
                    control, video,
                    role == relay::wire::RelayRole::both ? "video+control"
                    : video                              ? "video"
                                                         : "control");
      return std::make_shared<relay::RelayClient>(std::move(options));
    };
    if (same) {
      new_video = new_control =
          make_client(relay::wire::RelayRole::both, form.video_host,
                      form.video_control_port, form.video_port);
    } else {
      if (want_video)
        new_video = make_client(relay::wire::RelayRole::video, form.video_host,
                                form.video_control_port, form.video_port);
      if (want_control)
        new_control =
            make_client(relay::wire::RelayRole::control, form.control_host,
                        form.control_relay_port, 0);
    }
    std::unique_ptr<relay::NetworkCaptureSource> network_capture;
    DeviceInfo relay_device;
    CaptureMode relay_mode;
    if (new_video) {
      network_capture =
          std::make_unique<relay::NetworkCaptureSource>(new_video);
      const auto relay_devices = network_capture->enumerate_devices();
      if (relay_devices.empty()) {
        set_media_notice(ui.media, "Relay returned no capture devices.", true);
        return;
      }
      relay_device = relay_devices.front();
      const auto relay_modes =
          network_capture->enumerate_modes(relay_device.stable_id);
      if (relay_modes.empty()) {
        set_media_notice(ui.media, "Relay returned no capture modes.", true);
        return;
      }
      relay_mode = relay_modes.front();
    }
    form.close_connections_when_ready = true;
    close_second();
    retire_session();
    video_client = std::move(new_video);
    control_client = std::move(new_control);
    diagnostics = std::make_shared<Diagnostics>();
    std::unique_ptr<CaptureSource> capture =
        video_client
            ? std::unique_ptr<CaptureSource>(std::move(network_capture))
            : create_platform_capture_source();
    std::unique_ptr<ControlSink> sink =
        control_client
            ? std::unique_ptr<ControlSink>(
                  std::make_unique<relay::NetworkControlSink>(control_client))
            : std::unique_ptr<ControlSink>(
                  std::make_unique<Ch9329ControlSink>(diagnostics));
    devices_future = {};
    modes_future.reset();
    primary_modes_queried.clear();
    form.devices.clear();
    form.modes.clear();
    form.selected_device = form.selected_mode = -1;
    session = std::make_unique<KvmSession>(std::move(capture), std::move(sink),
                                           diagnostics);
    session->set_host_key(config.host_scancode);
    session->set_relative_gain(config.sensitivity);
    (void)session->set_mouse_mode(config.mouse_mode);
    session->set_keep_alive(config.keep_alive);
    form.capture_only = form.control_target == ControlTarget::none;
    session->set_capture_only(form.capture_only);
    if (video_client)
      (void)session->select_capture(relay_device, relay_mode);
    else
      devices_future = session->enumerate_capture_devices();
    if (control_client && control_client != video_client)
      control_client->start();
    current_frame.reset();
    drop_primary_texture();
  };
  const auto disconnect_relay = [&] {
    session->release_control(PasteCancelReason::link_lost);
    if (video_client) {
      (void)session->stop_capture();
      video_rate.clear();
      current_frame.reset();
      drop_primary_texture();
    }
    if (control_client) {
      (void)session->disconnect_control();
      control_rate.clear();
    }
    video_client.reset();
    control_client.reset();
  };
  const auto open_screen2 = [&] {
    auto& form = ui.connection;
    const auto device_index = static_cast<std::size_t>(form.selected_device2);
    const auto mode_index = static_cast<std::size_t>(form.selected_mode2);
    window2 = SDL_CreateWindow("KVMux - Screen 2", 960, 540,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                   SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window2) {
      set_media_notice(ui.media, "Could not open the second window.", true);
      return;
    }
    second_window_id = SDL_GetWindowID(window2);
    form.second_device_id = form.devices[device_index].stable_id;
    form.screen2_open = true;
    session2 = std::make_unique<KvmSession>();
    session2->set_capture_only(true);
    (void)session2->select_capture(form.devices[device_index],
                                   form.modes2[mode_index]);
  };
  // Share this machine. The local session is retired first so the device and
  // port are free, and an idle local session stays in its place meanwhile.
  // Stopping joins threads, so it runs in an async task like retired sessions.
  struct ShareResume {
    std::optional<DeviceInfo> device;
    std::optional<CaptureMode> mode;
    std::string port;
  } share_resume;
  std::unique_ptr<ShareHost> share_host;
  std::future<void> share_stop;
  std::future<ShareStart> share_start;
  auto share_status_at = std::chrono::steady_clock::time_point{};
  const auto begin_share = [&] {
    auto& form = ui.connection;
    auto& share = ui.share;
    if (share.phase != SharePhase::idle) return;
    // A pending device or mode scan was queued on the session retired below;
    // its result would never arrive, so wait for the scan to finish.
    if (devices_future.valid() || modes_future) {
      share.error = "Device scan in progress. Try again in a moment.";
      return;
    }
    (void)recording.stop();
    if (ui.media.scroll_active) {
      recording.cancel_scroll("share-start");
      clear_scroll_ui(ui.media);
    }
    close_second();
    share_resume = {};
    const auto before = session->snapshot();
    const bool previewing = before.capture.state == CaptureState::streaming ||
                            before.capture.state == CaptureState::starting;
    if (previewing && form.video_source == VideoSource::local &&
        form.selected_device >= 0 &&
        form.selected_device < static_cast<int>(form.devices.size()) &&
        form.selected_mode >= 0 &&
        form.selected_mode < static_cast<int>(form.modes.size())) {
      share_resume.device =
          form.devices[static_cast<std::size_t>(form.selected_device)];
      share_resume.mode =
          form.modes[static_cast<std::size_t>(form.selected_mode)];
    }
    if (before.control.state != ControlConnectionState::disconnected &&
        before.control.state != ControlConnectionState::fault &&
        form.control_target == ControlTarget::local_serial &&
        form.selected_port >= 0 &&
        form.selected_port < static_cast<int>(form.ports.size()))
      share_resume.port =
          form.ports[static_cast<std::size_t>(form.selected_port)].name;
    share.error.clear();
    share.status.clear();
    share.media_reason = relay::MediaReason::none;
    retire_session();
    diagnostics = std::make_shared<Diagnostics>();
    session = std::make_unique<KvmSession>(diagnostics);
    (void)session->set_mouse_mode(config.mouse_mode);
    session->set_capture_only(form.capture_only);
    session->set_host_key(config.host_scancode);
    session->set_relative_gain(config.sensitivity);
    session->set_keep_alive(config.keep_alive);
    current_frame.reset();
    drop_primary_texture();
    form.open_connections = true;
    share.phase = SharePhase::starting;
    spdlog::info("Share: starting");
  };
  // Capture start and the server bind can block, so they run off the UI thread.
  const auto start_share_now = [&] {
    auto& form = ui.connection;
    auto& share = ui.share;
    relay::ServerOptions options;
    options.bind_address = share.bind_address;
    options.control_port = static_cast<std::uint16_t>(share.control_port);
    options.video_port = static_cast<std::uint16_t>(share.video_port);
    if (share.encoding >= 1) {
      options.codec = share.encoding <= 2 ? VideoCodec::h264 : VideoCodec::hevc;
      options.priority = share.encoding % 2 == 1 ? EncodingPriority::quality
                                                 : EncodingPriority::size;
    }
    std::optional<std::size_t> mode_index;
    if (form.video_source == VideoSource::local && form.selected_device >= 0 &&
        form.selected_device < static_cast<int>(form.devices.size()) &&
        form.selected_mode >= 0 &&
        form.selected_mode < static_cast<int>(form.modes.size()))
      mode_index = static_cast<std::size_t>(form.selected_mode);
    std::string serial;
    if (form.control_target == ControlTarget::local_serial &&
        form.selected_port >= 0 &&
        form.selected_port < static_cast<int>(form.ports.size()))
      serial = form.ports[static_cast<std::size_t>(form.selected_port)].name;
    spdlog::debug("Share: bind={} capture={} serial={} baud={} address={}",
                  options.bind_address, mode_index.has_value(),
                  serial.empty() ? "-" : serial, config.serial_baud_rate,
                  config.serial_address);
    share_start =
        std::async(std::launch::async, [options, modes = form.modes, mode_index,
                                        serial, baud = config.serial_baud_rate,
                                        address = config.serial_address] {
          ShareStart result;
          result.host = std::make_unique<ShareHost>();
          result.ok = result.host->start(options, modes, mode_index, serial,
                                         baud, address, result.error);
          return result;
        });
  };
  const auto end_share = [&] {
    auto& share = ui.share;
    if (share.phase != SharePhase::running &&
        share.phase != SharePhase::starting)
      return;
    if (share_host)
      share_stop =
          std::async(std::launch::async,
                     [old = std::move(share_host)]() mutable { old.reset(); });
    share.phase = SharePhase::stopping;
    spdlog::info("Share: stopping");
  };
  const auto tick_share = [&] {
    auto& share = ui.share;
    const auto now = std::chrono::steady_clock::now();
    if (share.phase == SharePhase::starting && retired_sessions.empty() &&
        !share_start.valid())
      start_share_now();
    if (share_start.valid() && share_start.wait_for(std::chrono::seconds(0)) ==
                                   std::future_status::ready) {
      auto result = share_start.get();
      if (share.phase == SharePhase::starting && result.ok) {
        share_host = std::move(result.host);
        share_status_at = {};
        share.phase = SharePhase::running;
        spdlog::info("Share: listening control={} video={}",
                     share_host->server->control_port(),
                     share_host->server->video_port());
      } else {
        // Failed, or cancelled while starting: stop whatever was started.
        if (share.phase == SharePhase::starting) {
          share.error =
              result.error.empty() ? "Could not start sharing." : result.error;
          spdlog::warn("Share: start failed: {}", share.error);
        }
        share_stop = std::async(
            std::launch::async,
            [old = std::move(result.host)]() mutable { old.reset(); });
        share.phase = SharePhase::stopping;
      }
    }
    if (share.phase == SharePhase::running && share_host &&
        now - share_status_at >= std::chrono::milliseconds(500)) {
      const auto server_state = share_host->server->snapshot();
      share.media_reason = server_state.last_reason;
      if (server_state.failed) {
        ui.tool = ToolPage::none;
        ui.connection.open_connections = true;
        ui.connection.page = ConnectionPage::share;
        share.error = server_state.failure;
        spdlog::warn("Share: server stopped: {}", share.error);
        end_share();
      } else {
        auto status = share_host->status();
        if (status != share.status) spdlog::debug("Share: {}", status);
        share.status = std::move(status);
        share_status_at = now;
      }
    }
    if (share.phase == SharePhase::stopping && retired_sessions.empty() &&
        !share_start.valid() &&
        (!share_stop.valid() || share_stop.wait_for(std::chrono::seconds(0)) ==
                                    std::future_status::ready)) {
      if (share_stop.valid()) share_stop.get();
      if (share_resume.device && share_resume.mode)
        (void)session->select_capture(*share_resume.device, *share_resume.mode);
      if (!share_resume.port.empty())
        (void)session->connect_control(
            share_resume.port, config.serial_baud_rate, config.serial_address);
      share_resume = {};
      share.status.clear();
      share.media_reason = relay::MediaReason::none;
      share.phase = SharePhase::idle;
      spdlog::info("Share: stopped");
    }
  };
  load_connection(ui.connection, config);
  session->set_capture_only(ui.connection.capture_only);
  bool restore_capture = config.video_source == VideoSource::local &&
                         !config.capture_stable_id.empty() &&
                         config.capture_mode.width > 0;
  bool restore_mode = false;
  if (config.video_source == VideoSource::relay ||
      config.control_target == ControlTarget::relay) {
    connect_relay();
    if (ui.connection.video_source != VideoSource::local)
      restore_capture = false;
  }
  if (config.auto_connect_serial &&
      config.control_target == ControlTarget::local_serial &&
      !config.serial_port.empty()) {
    (void)session->connect_control(config.serial_port, config.serial_baud_rate,
                                   config.serial_address);
  }
  if (!restore_capture && config.video_source != VideoSource::relay)
    ui.connection.open_connections = true;
  const auto apply = [&](const UiActions& actions) {
    for (const auto& item : actions.items) {
      switch (item.kind) {
        case UiActionKind::set_keep_alive:
          session->set_keep_alive(config.keep_alive);
          break;
        case UiActionKind::rebuild_local:
          rebuild_local_session();
          break;
        case UiActionKind::connect_relay:
          connect_relay();
          break;
        case UiActionKind::disconnect_relay:
          disconnect_relay();
          break;
        case UiActionKind::enumerate_modes:
          primary_modes_queried = item.text;
          request_capture_modes(modes_future, *session, ui.connection,
                                item.text, "primary");
          break;
        case UiActionKind::enumerate_screen2_modes:
          request_capture_modes(modes2_future, *session, ui.connection,
                                item.text, "2");
          break;
        case UiActionKind::start_preview:
          (void)session->select_capture(
              ui.connection.devices[static_cast<std::size_t>(
                  ui.connection.selected_device)],
              ui.connection.modes[static_cast<std::size_t>(
                  ui.connection.selected_mode)]);
          current_frame.reset();
          drop_primary_texture();
          break;
        case UiActionKind::connect_serial:
          (void)session->connect_control(
              ui.connection
                  .ports[static_cast<std::size_t>(ui.connection.selected_port)]
                  .name,
              config.serial_baud_rate, config.serial_address);
          break;
        case UiActionKind::disconnect_serial:
          (void)session->disconnect_control();
          break;
        case UiActionKind::open_screen2:
          open_screen2();
          break;
        case UiActionKind::close_screen2:
          close_second();
          break;
        case UiActionKind::set_mouse_mode:
          (void)session->set_mouse_mode(item.mouse);
          break;
        case UiActionKind::set_relative_gain:
          session->set_relative_gain(item.gain);
          break;
        case UiActionKind::send_special:
          if (!session->send_special(item.special))
            set_media_notice(
                ui.media,
                "Shortcut not sent. Check video and control in Doctor.", true);
          break;
        case UiActionKind::set_host_key:
          session->set_host_key(item.usage);
          break;
        case UiActionKind::cancel_text_paste:
          session->cancel_text_paste();
          break;
        case UiActionKind::start_text_paste: {
          const auto result = session->start_text_paste(item.text);
          ui.paste.error = result.error;
          ui.paste.cancel_reason = result.cancel_reason;
          if (result) {
            ui.paste.buffer.fill('\0');
            ui.paste.removed = 0;
          }
          break;
        }
        case UiActionKind::start_windows_hex_paste: {
          const auto result = session->start_windows_hex_paste(item.text);
          ui.paste.error = result.error;
          ui.paste.cancel_reason = result.cancel_reason;
          if (result) {
            ui.paste.buffer.fill('\0');
            ui.paste.removed = 0;
          }
          break;
        }
        case UiActionKind::activate_control:
          session->activate_control();
          break;
        case UiActionKind::set_video_rect:
          session->set_video_rect(item.video_rect);
          break;
        case UiActionKind::start_share:
          begin_share();
          break;
        case UiActionKind::stop_share:
          end_share();
          break;
      }
    }
  };

  // The session, second window and current frame can be replaced during an
  // iteration, so refresh these before routing any event.
  const auto refresh_host = [&] {
    host.session = session.get();
    host.diagnostics = diagnostics.get();
    host.window2 = window2;
    host.second_window_id = second_window_id;
    host.second_valid = second_valid;
    host.current_frame = current_frame ? &*current_frame : nullptr;
    host.renderer_width = renderer.width();
    host.renderer_height = renderer.height();
  };

  while (host.running) {
    const auto frame_started = std::chrono::steady_clock::now();
    std::erase_if(retired_sessions, [](auto& future) {
      return future.wait_for(std::chrono::seconds(0)) ==
             std::future_status::ready;
    });
    tick_share();
    refresh_host();
    SDL_Event event;
    while (SDL_PollEvent(&event)) route_sdl_event(event, host, ui);
    settle_window_focus(host);
    auto& form = ui.connection;
    if (devices_future.valid() && devices_future.wait_for(std::chrono::seconds(
                                      0)) == std::future_status::ready) {
      form.devices = devices_future.get();
      int matched_device = -1;
      const bool restoring_device = restore_capture;
      if (restore_capture) {
        restore_capture = false;
        for (int i = 0; i < static_cast<int>(form.devices.size()); ++i) {
          if (form.devices[static_cast<std::size_t>(i)].stable_id ==
              config.capture_stable_id) {
            matched_device = i;
            break;
          }
        }
      }
      if (matched_device >= 0) {
        form.selected_device = matched_device;
        restore_mode = true;
      } else if (restoring_device) {
        form.open_connections = true;
        spdlog::debug("Capture restore: saved device not listed");
      } else if (form.selected_device < 0 ||
                 form.selected_device >=
                     static_cast<int>(form.devices.size())) {
        form.selected_device = form.devices.empty() ? -1 : 0;
      }
      spdlog::debug("Capture devices applied: count={} selected={}",
                    form.devices.size(), form.selected_device);
    }
    if (modes_future && modes_future->wait_for(std::chrono::seconds(0)) ==
                            std::future_status::ready) {
      form.modes = modes_future->get();
      modes_future.reset();
      int matched_mode = -1;
      const bool restoring_mode =
          restore_mode && form.selected_device >= 0 &&
          form.selected_device < static_cast<int>(form.devices.size()) &&
          form.devices[static_cast<std::size_t>(form.selected_device)]
                  .stable_id == config.capture_stable_id;
      restore_mode = false;
      if (restoring_mode) {
        for (int i = 0; i < static_cast<int>(form.modes.size()); ++i) {
          if (same_saved_mode(config.capture_mode,
                              form.modes[static_cast<std::size_t>(i)])) {
            matched_mode = i;
            break;
          }
        }
      }
      if (matched_mode >= 0) {
        form.selected_mode = matched_mode;
        const auto device_index =
            static_cast<std::size_t>(form.selected_device);
        form.primary_device_id = form.devices[device_index].stable_id;
        spdlog::debug("Capture restore: mode index={} {}x{} @ {}/{}",
                      matched_mode, config.capture_mode.width,
                      config.capture_mode.height,
                      config.capture_mode.frame_rate.numerator,
                      config.capture_mode.frame_rate.denominator);
        (void)session->select_capture(
            form.devices[device_index],
            form.modes[static_cast<std::size_t>(matched_mode)]);
        current_frame.reset();
        drop_primary_texture();
      } else if (restoring_mode) {
        form.open_connections = true;
        form.selected_mode = form.modes.empty() ? -1 : 0;
        spdlog::debug(
            "Capture restore: saved mode {}x{} @ {}/{} not listed; selected={}",
            config.capture_mode.width, config.capture_mode.height,
            config.capture_mode.frame_rate.numerator,
            config.capture_mode.frame_rate.denominator, form.selected_mode);
      } else {
        form.selected_mode = form.modes.empty() ? -1 : 0;
      }
      spdlog::debug(
          "Capture modes applied: count={} selected={} screen=primary",
          form.modes.size(), form.selected_mode);
    }
    if (form.video_source == VideoSource::local) {
      const bool have_device =
          form.selected_device >= 0 &&
          form.selected_device < static_cast<int>(form.devices.size());
      const std::string_view device_id =
          have_device ? std::string_view{form.devices[static_cast<std::size_t>(
                                                          form.selected_device)]
                                             .stable_id}
                      : std::string_view{};
      if (should_query_capture_modes(
              form.selected_device, static_cast<int>(form.devices.size()),
              form.modes.empty(), modes_future.has_value(),
              primary_modes_queried, device_id)) {
        primary_modes_queried = std::string{device_id};
        request_capture_modes(modes_future, *session, form,
                              std::string{device_id}, "primary");
      }
    }
    if (form.control_target == ControlTarget::local_serial &&
        form.open_connections &&
        session->snapshot().input_state == InputState::preview &&
        std::chrono::steady_clock::now() >= form.next_serial_scan) {
      const std::string previous =
          form.selected_port >= 0 &&
                  form.selected_port < static_cast<int>(form.ports.size())
              ? form.ports[static_cast<std::size_t>(form.selected_port)].name
              : std::string{};
      form.ports = enumerate_serial_ports();
      form.selected_port = -1;
      const auto match_port = [&](const std::string& name) {
        if (name.empty()) return;
        for (int i = 0; i < static_cast<int>(form.ports.size()); ++i) {
          if (form.ports[static_cast<std::size_t>(i)].name == name) {
            form.selected_port = i;
            return;
          }
        }
      };
      match_port(previous.empty() ? config.serial_port : previous);
      if (form.selected_port < 0 && previous.empty()) {
        try {
          match_port(relay::select_serial(form.ports));
          serial_scan_note.clear();
        } catch (const std::exception& error) {
          if (serial_scan_note != error.what()) {
            serial_scan_note = error.what();
            spdlog::debug("Serial scan: {}", serial_scan_note);
          }
        }
      }
      form.next_serial_scan =
          std::chrono::steady_clock::now() + std::chrono::seconds(1);
    }
    if (host.close_second_requested) close_second();
    if (modes2_future && modes2_future->wait_for(std::chrono::seconds(0)) ==
                             std::future_status::ready) {
      form.modes2 = modes2_future->get();
      form.selected_mode2 = form.modes2.empty() ? -1 : 0;
      modes2_future.reset();
      spdlog::debug("Capture modes applied: count={} selected={} screen=2",
                    form.modes2.size(), form.selected_mode2);
    }
    if (session2) {
      session2->tick();
      if (auto newest = session2->take_latest_frame())
        second_frame = std::move(newest);
      const auto snapshot2 = session2->snapshot();
      if (second_frame &&
          second_frame->generation != snapshot2.capture.generation)
        second_frame.reset();
      if (second_frame) {
        const auto decision =
            frame_upload(second_uploaded, second_frame->generation,
                         second_frame->sequence, config.color_override);
        if (decision != FrameUpload::skip) {
          if (renderer2.upload(*second_frame, config.color_override)) {
            second_uploaded = {true, second_frame->generation,
                               second_frame->sequence, config.color_override};
            second_upload_failed = false;
            if (decision == FrameUpload::new_frame)
              second_uploaded_at = std::chrono::steady_clock::now();
          } else {
            second_upload_failed = true;
          }
        }
      }
      const bool fresh = snapshot2.video_fresh && renderer2.width() > 0 &&
                         !second_upload_failed && !second_display_failed &&
                         std::chrono::steady_clock::now() - second_uploaded_at <
                             std::chrono::milliseconds(500);
      if (second_valid && !fresh) {
        session->release_control(PasteCancelReason::video_stale);
        host.remote_buttons = 0;
      }
      second_valid = fresh;
    }
    session->tick();
    if (auto newest = session->take_latest_frame()) {
      current_frame = std::move(newest);
      diagnostics->record_decode(current_frame->decoded);
    }
    if (current_frame &&
        current_frame->generation != session->snapshot().capture.generation)
      current_frame.reset();
    if (ui.media.scroll_active && current_frame) {
      if (ui.media.scroll_passive) {
        const auto now = std::chrono::steady_clock::now();
        const auto id =
            std::pair{current_frame->generation, current_frame->sequence};
        if (id != ui.media.scroll_last_submitted &&
            now >= ui.media.scroll_next_sample_at) {
          if (recording.sample_scroll(*current_frame)) {
            ui.media.scroll_last_submitted = id;
            ui.media.scroll_next_sample_at =
                now + std::chrono::milliseconds(33);
          }
        }
      } else if (ui.media.scroll_sample_after &&
                 current_frame->generation ==
                     ui.media.scroll_sample_after->first &&
                 current_frame->sequence >
                     ui.media.scroll_sample_after->second) {
        if (recording.sample_scroll(*current_frame))
          ui.media.scroll_sample_after.reset();
      }
    }
    if (current_frame) {
      const auto decision =
          frame_upload(primary_uploaded, current_frame->generation,
                       current_frame->sequence, config.color_override);
      if (decision != FrameUpload::skip &&
          renderer.upload(*current_frame, config.color_override)) {
        primary_uploaded = {true, current_frame->generation,
                            current_frame->sequence, config.color_override};
        if (decision == FrameUpload::new_frame) {
          session->video_presented(current_frame->generation,
                                   current_frame->sequence);
          diagnostics->record_sample_to_gpu_submit(
              std::chrono::steady_clock::now() - current_frame->arrival);
          diagnostics->record_present(current_frame->generation,
                                      current_frame->sequence);
        }
      }
    }
    const auto snapshot = session->snapshot();
    const bool scroll_video_fresh =
        ui.media.scroll_passive
            ? decoded_video_fresh(snapshot, std::chrono::steady_clock::now())
            : snapshot.video_fresh;
    if (ui.media.scroll_active &&
        (!scroll_video_fresh || (!ui.media.scroll_passive &&
                                 snapshot.input_state == InputState::fault))) {
      recording.cancel_scroll(!scroll_video_fresh ? "stale-video"
                                                  : "input-fault");
      clear_scroll_ui(ui.media);
    }
    if (current_frame && snapshot.video_fresh &&
        current_frame->generation == snapshot.capture.generation &&
        recorded_frame !=
            std::pair{current_frame->generation, current_frame->sequence}) {
      recorded_frame =
          std::pair{current_frame->generation, current_frame->sequence};
      if (recording.status().state == RecordingState::recording)
        (void)recording.append(*current_frame);
    }
    const std::string resolution =
        current_frame && current_frame->frame
            ? std::to_string(current_frame->frame->width) + "x" +
                  std::to_string(current_frame->frame->height)
            : "--";
    diagnostics->set_capture_mode(form.video_source == VideoSource::relay
                                      ? "Relay (decoded video: " + resolution +
                                            ")"
                                  : snapshot.capture.actual_mode.width
                                      ? mode_text(snapshot.capture.actual_mode)
                                      : "--");
    const auto sample_rate = [](TrafficRate& rate,
                                const relay::TrafficSnapshot& traffic,
                                auto bytes_of) {
      const auto now = std::chrono::steady_clock::now();
      if (!rate.baseline) {
        rate.baseline = traffic;
        rate.sampled_at = now;
        return;
      }
      const double seconds =
          std::chrono::duration<double>(now - rate.sampled_at).count();
      if (seconds < 1.0) return;
      rate.bytes_per_second =
          static_cast<double>(bytes_of(traffic) - bytes_of(*rate.baseline)) /
          seconds;
      rate.baseline = traffic;
      rate.sampled_at = now;
    };
    if (video_client && snapshot.capture.state == CaptureState::streaming)
      sample_rate(video_rate, video_client->traffic_snapshot(),
                  [](const relay::TrafficSnapshot& traffic) {
                    return traffic.video_received_bytes;
                  });
    else
      video_rate.clear();
    if (control_client &&
        snapshot.control.state != ControlConnectionState::disconnected &&
        snapshot.control.state != ControlConnectionState::fault)
      sample_rate(control_rate, control_client->traffic_snapshot(),
                  [](const relay::TrafficSnapshot& traffic) {
                    return traffic.control_received_bytes +
                           traffic.control_sent_bytes;
                  });
    else
      control_rate.clear();
    diagnostics->set_mailbox_overwrites(snapshot.capture.overwritten_samples,
                                        snapshot.video.overwritten_frames);
    diagnostics->set_pixel_path(renderer.snapshot().pixel_path);
    if (!renderer.snapshot().error.empty())
      diagnostics->set_recent_error(renderer.snapshot().error);

    SessionView view;
    view.snapshot = snapshot;
    view.video = make_video_link(view.snapshot);
    view.control = make_control_link(view.snapshot);
    view.retiring = !retired_sessions.empty();
    view.captured = snapshot.input_state == InputState::captured ||
                    snapshot.input_state == InputState::recovering;
    view.remote_input =
        view.captured || snapshot.input_state == InputState::arming;
    view.relative_capture =
        view.captured && config.mouse_mode == MouseMode::relative;
    view.frame = current_frame ? &*current_frame : nullptr;
    view.valid_visible_cpu_frame =
        view.frame && view.frame->frame && !view.frame->frame->hw_frames_ctx &&
        view.frame->generation == snapshot.capture.generation &&
        snapshot.video_fresh && renderer.texture_id() != 0;
    view.resolution = resolution;
    view.relay_video_open = static_cast<bool>(video_client);
    view.relay_control_open = static_cast<bool>(control_client);
    view.renderer_width = renderer.width();
    view.renderer_height = renderer.height();
    view.pointer = snapshot.pointer;

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    theme::apply_content_scale(
        theme::content_scale(SDL_GetWindowDisplayScale(window),
                             ImGui::GetIO().DisplayFramebufferScale.x));
    ImGui::NewFrame();
    ui.overlay.local_regions.clear();
    prepare_overlay_frame(ui, view);
    view.recording = recording.status();
    sync_media_feedback(ui, view.recording);
    sync_paste_feedback(ui, session->text_paste_progress());
    if (debug) log_debug_session(ui, view, session->text_paste_progress());
    view.paste = session->text_paste_progress();
    if (SDL_GetWindowRelativeMouseMode(window) != view.relative_capture)
      SDL_SetWindowRelativeMouseMode(window, view.relative_capture);
    if (window2 &&
        SDL_GetWindowRelativeMouseMode(window2) != view.relative_capture)
      SDL_SetWindowRelativeMouseMode(window2, view.relative_capture);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.F);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.F);
    apply(draw_chrome(ui, view));
    view.frame = nullptr;
    view.texture = renderer.texture_id();
    view.renderer_width = renderer.width();
    view.renderer_height = renderer.height();
    view.has_texture = view.texture != 0 && view.renderer_width > 0;
    set_swap_interval(main_swap, context_swap, window, config.vsync ? 1 : 0);
    apply(draw_video(ui, view));
    draw_banners(ui, view);
    // Chrome may have replaced the diagnostics object. Read it after the
    // video rect, matching the previous status and diagnostics windows.
    view.diagnostics = diagnostics->snapshot();
    view.pointer = session->snapshot().pointer;
    view.video_bytes_per_second = video_rate.bytes_per_second;
    view.control_bytes_per_second = control_rate.bytes_per_second;
    if (video_client)
      view.relay_video = video_client->video_snapshot();
    else
      view.relay_video.reset();
    apply(draw_status(ui, view));
    ImGui::PopStyleVar(2);
    apply(draw_diagnostics(ui, view));
    draw_menu_icon(ui, view);
    ui.overlay.popup_open =
        !view.remote_input &&
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    ImGui::Render();
    int dw{}, dh{};
    SDL_GetWindowSizeInPixels(window, &dw, &dh);
    glViewport(0, 0, dw, dh);
    glClearColor(theme::unit(theme::bg.r), theme::unit(theme::bg.g),
                 theme::unit(theme::bg.b), 1.F);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    const auto before = std::chrono::steady_clock::now();
    SDL_GL_SwapWindow(window);
    diagnostics->record_present_blocking(std::chrono::steady_clock::now() -
                                         before);
    if (window2) {
      if (SDL_GL_MakeCurrent(window2, context)) {
        second_display_failed = false;
        set_swap_interval(second_swap, context_swap, window2, 0);
        int w2{}, h2{};
        SDL_GetWindowSizeInPixels(window2, &w2, &h2);
        glViewport(0, 0, w2, h2);
        glClearColor(theme::unit(theme::video_well.r),
                     theme::unit(theme::video_well.g),
                     theme::unit(theme::video_well.b), 1.F);
        glClear(GL_COLOR_BUFFER_BIT);
        if (second_valid) {
          const auto fit = fit_video_rect(
              {0, 0, static_cast<double>(w2), static_cast<double>(h2)},
              renderer2.width(), renderer2.height());
          renderer2.blit(
              static_cast<int>(std::lround(fit.x)),
              static_cast<int>(std::lround(h2 - fit.y)),
              static_cast<int>(std::lround(fit.x + fit.width)),
              static_cast<int>(std::lround(h2 - fit.y - fit.height)));
        }
        SDL_GL_SwapWindow(window2);
      } else {
        spdlog::error("Could not bind the screen 2 GL context: {}",
                      SDL_GetError());
        second_display_failed = true;
      }
      if (!SDL_GL_MakeCurrent(window, context)) {
        spdlog::error("Could not restore the main GL context: {}",
                      SDL_GetError());
        host.running = false;
      }
    }
    if (!config.vsync) {
      // Keep drawing at most 120 Hz, but route input as soon as it arrives
      // instead of letting it sit in the queue until the budget runs out.
      constexpr auto frame_budget = std::chrono::milliseconds(1000 / 120);
      refresh_host();
      while (host.running) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                frame_budget -
                (std::chrono::steady_clock::now() - frame_started))
                .count();
        if (remaining <= 0) break;
        SDL_Event waited;
        if (!SDL_WaitEventTimeout(&waited, static_cast<Sint32>(remaining)))
          break;
        route_sdl_event(waited, host, ui);
      }
    }
  }
  ui.benchmark.stop.request_stop();
  close_second();
  recording.shutdown();
  share_host.reset();
  session->shutdown();
  if (pref) {
    int w{}, h{};
    SDL_GetWindowSize(window, &w, &h);
    config.window.width = w;
    config.window.height = h;
    store_connection(config, ui.connection);
    try {
      save_config(*pref, config);
    } catch (...) {
    }
  }
  glDeleteTextures(1, &brand_texture);
  renderer.destroy();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_GL_DestroyContext(context);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
