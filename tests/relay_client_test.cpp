#include "relay_integration_fakes.hpp"
extern "C" {
#include <libavcodec/avcodec.h>
}
std::vector<kvmux::EncodedAccessUnit> read_units(const char* path) {
  using namespace kvmux;
  std::ifstream in(path, std::ios::binary);
  assert(in.good());
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
  const auto size = bytes.size();
  bytes.resize(size + AV_INPUT_BUFFER_PADDING_SIZE);
  auto* parser = av_parser_init(AV_CODEC_ID_HEVC);
  auto* context =
      avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_HEVC));
  assert(parser && context);
  std::vector<EncodedAccessUnit> units;
  auto parse = [&](const std::uint8_t* data, int count) {
    std::uint8_t* packet = nullptr;
    int packet_size = 0;
    const int used =
        av_parser_parse2(parser, context, &packet, &packet_size, data, count,
                         AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    assert(used >= 0 && (used || packet_size || !count));
    if (packet_size) {
      EncodedAccessUnit au;
      au.bytes.assign(packet, packet + packet_size);
      au.width = 1920;
      au.height = 1080;
      au.generation = 7;
      au.capture_sequence = 100 + units.size();
      au.pts_ns = static_cast<std::int64_t>(units.size()) * 16'666'667;
      au.idr = parser->key_frame == 1;
      au.color_range = AVCOL_RANGE_MPEG;
      au.color_space = AVCOL_SPC_BT709;
      au.sample_aspect_ratio = {4, 3};
      units.push_back(std::move(au));
    }
    return used;
  };
  std::size_t offset = 0;
  while (offset < size)
    offset += parse(bytes.data() + offset, static_cast<int>(size - offset));
  parse(nullptr, 0);
  av_parser_close(parser);
  avcodec_free_context(&context);
  return units;
}
struct RawCapture final : CaptureSource {
  Rational rate{50, 1};
  std::atomic<std::uint64_t> sequence{};
  std::chrono::steady_clock::time_point previous{};
  std::vector<DeviceInfo> enumerate_devices() override { return {}; }
  std::vector<CaptureMode> enumerate_modes(const std::string&) override {
    return {};
  }
  void start(const CaptureMode&) override {}
  void stop() noexcept override {}
  CaptureSnapshot snapshot() const override {
    CaptureSnapshot value;
    value.state = CaptureState::streaming;
    value.actual_mode = {
        "synthetic",       1920,  1080, rate, PixelFormat::yuy2,
        PixelFormat::yuy2, "YUY2"};
    return value;
  }
  std::optional<CaptureSample> take_latest_sample() override {
    const auto now = std::chrono::steady_clock::now();
    if (now - previous < 20ms) return {};
    previous = now;
    const std::vector<std::uint8_t> pixels(1920 * 1080 * 2, 128);
    const PlaneLayout plane{0, 3840, 3840, 1080};
    return CaptureSample::make_raw(7, (++sequence) * 10, now, 1920, 1080,
                                   PixelFormat::yuy2, {&plane, 1}, pixels);
  }
};

struct FixtureEncoder final : VideoEncoder {
  std::shared_ptr<const std::vector<EncodedAccessUnit>> units;
  CodecConfig config;
  std::optional<EncoderInput> input;
  std::size_t index{};
  std::uint64_t sequence{};
  bool refresh{};
  explicit FixtureEncoder(
      std::shared_ptr<const std::vector<EncodedAccessUnit>> value)
      : units(std::move(value)) {}
  CodecResult configure(const CodecConfig& value) override {
    std::this_thread::sleep_for(350ms);
    assert(value.fps_numerator == 240 && value.fps_denominator == 1);
    config = value;
    index = 0;
    sequence = 0;
    return {};
  }
  CodecResult submit(const EncoderInput& value) override {
    assert(value.frame && value.frame->format == AV_PIX_FMT_YUV420P);
    if (input) return {CodecStatus::again, {}};
    input = value;
    return {};
  }
  CodecResult poll(EncodedAccessUnit& unit) override {
    if (!input) return {CodecStatus::again, {}};
    if (refresh) {
      index = 30;
      refresh = false;
    }
    unit = (*units)[index++];
    if (index == units->size()) index = 0;
    unit.generation = config.generation;
    unit.encoded_sequence = ++sequence;
    unit.capture_sequence = input->capture_sequence;
    unit.arrival = input->arrival;
    unit.pts_ns = input->pts_ns;
    input.reset();
    return {};
  }
  CodecResult request_keyframe() override {
    refresh = true;
    return {};
  }
  CodecResult finish() override { return {}; }
  CodecResult reset() override {
    input.reset();
    refresh = true;
    return {};
  }
  void shutdown() noexcept override { input.reset(); }
  CodecBackend backend() const noexcept override {
    return CodecBackend::ffmpeg_software;
  }
  CodecDiagnostic diagnostic() const override {
    return {backend(), false, false, "Synthetic pre-encoded HEVC"};
  }
};
void hevc_test(const char* path) {
  auto units =
      std::make_shared<const std::vector<EncodedAccessUnit>>(read_units(path));
  assert(units->size() == 60);
  RawCapture capture;
  capture.rate = {750012, 3125};
  FakeSerial serial;
  Ch9329ControlSink sink(serial.io());
  sink.connect("fake", 115200);
  assert(until([&] { return sink.snapshot().release_confirmed; }));
  kvmux::relay::RelayServer server(
      &capture, &sink, [units](CodecBackend, std::string&) {
        return std::make_unique<FixtureEncoder>(units);
      });
  kvmux::relay::ServerOptions options;
  options.bind_address = "127.0.0.1";
  options.control_port = options.video_port = 0;
  options.codec = VideoCodec::hevc;
  std::string error;
  options.transport_bytes_per_second = 1;
  assert(server.start(options, error));
  {
    kvmux::relay::ClientOptions blocked_options;
    blocked_options.control_port = server.control_port();
    blocked_options.video_port = server.video_port();
    GuiFixture blocked(blocked_options);
    assert(blocked.wait([&] {
      return server.snapshot().last_reason ==
             kvmux::relay::MediaReason::frame_exceeds_rate_budget;
    }));
    blocked.run_for(200ms);
    assert(!blocked.session.snapshot().video_fresh);
    assert(server.snapshot().pacer.rejected_frames > 0);
    assert(std::string(kvmux::relay::media_reason_name(
               server.snapshot().last_reason)) == "frame_exceeds_rate_budget");
  }
  server.stop();
  options.transport_bytes_per_second = 12'000'000;
  assert(server.start(
      options,
      error));  // New generation and fresh IDR, no in-session configure.

  kvmux::relay::ClientOptions client_options;
  client_options.control_port = server.control_port();
  client_options.video_port = server.video_port();
  UdpProxy proxy(client_options);
  client_options = proxy.options();
  client_options.decoder_backend = CodecBackend::ffmpeg_software;
  GuiFixture gui(client_options);
  gui.run_for(250ms);
  assert(proxy.challenges >=
         3);  // Slow configure did not stop the network owner.
  gui.activate();
  assert(gui.client->video_snapshot().codec == VideoCodec::hevc);
  assert(proxy.last_presented > 0 &&
         proxy.last_presented < capture.sequence * 10);
  assert(gui.wait([&] { return server.snapshot().feedback_samples >= 2; }));
  const auto before_loss = server.snapshot();
  const auto recovered = gui.client->video_snapshot().recoveries;
  proxy.drop_media_sequence = proxy.last_media_sequence + 3;
  assert(gui.wait(
      [&] { return gui.client->video_snapshot().recoveries > recovered; }));
  assert(gui.wait([&] {
    return gui.session.snapshot().input_state == InputState::captured;
  }));
  assert(gui.wait([&] {
    const auto sender = server.snapshot();
    return sender.feedback.lost_frames > before_loss.feedback.lost_frames &&
           sender.admission_interval > sender.nominal_interval;
  }));  // Actual receiver -> KCP -> server policy, not a policy-only fixture.
  assert(gui.client->video_snapshot().media.lost_frames > 0);
  const auto slowed = server.snapshot();
  gui.run_for(600ms);
  const auto admitted =
      server.snapshot().source_admissions - slowed.source_admissions;
  assert(admitted > 0 &&
         admitted <= static_cast<std::uint64_t>(
                         600000 / slowed.admission_interval.count()) +
                         2);
  // A forged/stale GUI ID must not move the proof high-water to that value.
  gui.client->video_presented(gui.client->capture_snapshot().generation,
                              99999999);
  gui.run_for(80ms);
  assert(proxy.last_presented < 99999999);
  gui.session.release_control(PasteCancelReason::shutdown);
}

// A status sampled during release can still say "ready" until the clear's
// epoch is published. Wait for that newer ready epoch before starting a paste.
void release_to_settled_preview(GuiFixture& gui) {
  const auto epoch = gui.session.snapshot().control.epoch;
  gui.session.release_control(PasteCancelReason::shutdown);
  assert(gui.wait([&] {
    const auto state = gui.session.snapshot();
    return state.control.epoch != epoch &&
           state.input_state == InputState::preview &&
           state.control.state == ControlConnectionState::ready &&
           state.control.release_confirmed && state.video_fresh &&
           state.capture.state == CaptureState::streaming &&
           state.capture.actual_mode.width != 0 &&
           state.capture.actual_mode.height != 0;
  }));
}

void chunked_ascii_paste_loopback_test(const char* jpeg) {
  // Exercise the GUI path: KvmSession enables temporary intent, waits for the
  // sync barrier, then sends the normalized text through NetworkControlSink.
  RelayFixture relay(jpeg);
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.write_limit = 4096;
  }
  GuiFixture gui(relay.options());
  gui.activate();
  release_to_settled_preview(gui);

  constexpr std::size_t text_bytes = 961;
  const auto keyboard_reports_before = [&] {
    std::lock_guard lock(relay.serial.mutex);
    return static_cast<std::size_t>(std::count_if(
        relay.serial.received.begin(), relay.serial.received.end(),
        [](const auto& frame) { return frame.command == 0x02U; }));
  }();
  assert(gui.session.start_text_paste(std::string(text_bytes, 'a')));

  bool executing = false;
  bool active_before_serial = false;
  assert(gui.wait(
      [&] {
        const auto paste = gui.client->ascii_paste_text_snapshot();
        executing = executing ||
                    paste.state == kvmux::relay::PasteUploadState::executing;
        // Authorization is after upload but before the server starts serial
        // I/O.
        if (paste.state == kvmux::relay::PasteUploadState::preparing ||
            paste.state == kvmux::relay::PasteUploadState::executing) {
          active_before_serial =
              active_before_serial || gui.session.snapshot().text_paste_active;
        }
        return paste.state == kvmux::relay::PasteUploadState::completed;
      },
      20000ms));
  assert(active_before_serial);
  const auto paste = gui.client->ascii_paste_text_snapshot();
  assert(executing);
  assert(paste.total_bytes == text_bytes &&
         paste.accepted_bytes == text_bytes &&
         paste.completed_bytes == text_bytes &&
         paste.reason == kvmux::relay::wire::PasteStatusReason::none);
  // Completion is reported before KvmSession tears down its temporary intent.
  // The pre-release snapshot can still say release_confirmed. Count the final
  // HID report only after that release publishes a newer ready epoch.
  const auto epoch_before_release = gui.session.snapshot().control.epoch;
  assert(gui.wait([&] {
    const auto state = gui.session.snapshot();
    return !state.text_paste_active &&
           state.input_state == InputState::preview &&
           state.control.epoch != epoch_before_release &&
           state.control.state == ControlConnectionState::ready &&
           state.control.release_confirmed;
  }));
  {
    std::lock_guard lock(relay.serial.mutex);
    const auto keyboard_reports_after = static_cast<std::size_t>(std::count_if(
        relay.serial.received.begin(), relay.serial.received.end(),
        [](const auto& frame) { return frame.command == 0x02U; }));
    // 961 bytes cross the normalized 960-byte upload chunk boundary. The
    // temporary remote intent contributes one synchronized empty report and one
    // release report.
    const auto expected = keyboard_reports_before + 2 + text_bytes * 2;
    if (keyboard_reports_after != expected) {
      std::fprintf(stderr,
                   "chunked keyboard count before=%zu after=%zu expected=%zu "
                   "frames=%zu\n",
                   keyboard_reports_before, keyboard_reports_after, expected,
                   relay.serial.received.size());
      for (std::size_t i = 0; i < relay.serial.received.size(); ++i) {
        const auto& frame = relay.serial.received[i];
        std::fprintf(stderr, "frame[%zu] cmd=0x%02x len=%zu data=", i,
                     frame.command, frame.data.size());
        for (const auto byte : frame.data) std::fprintf(stderr, "%02x", byte);
        std::fprintf(stderr, "\n");
      }
      assert(false);
    }
  }
  // The relay-private authorization revision must not collide with the GUI
  // revision stream.
  assert(gui.session.set_mouse_mode(MouseMode::relative));
  gui.activate();
  assert(gui.wait([&] {
    const auto applied = relay.sink.snapshot().applied;
    return applied.known && applied.state.mode == MouseMode::relative;
  }));
  gui.session.release_control(PasteCancelReason::shutdown);
}

void paste_keepalive_survives_blackholed_server_status_test(const char* jpeg) {
  RelayFixture relay(jpeg);
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.write_limit = 4096;
  }
  UdpProxy proxy(relay.options());
  GuiFixture gui(proxy.options());
  gui.activate();
  release_to_settled_preview(gui);
  {
    std::lock_guard lock(relay.serial.mutex);
    // 20 characters x 2 reports x 40 ms stays under the 100 ms stall and runs
    // longer than the 750 ms status blackhole. Arm the delay only after the
    // release clear has completed; that clear is also a keyboard report.
    relay.serial.keyboard_ack_delay = 40ms;
  }
  constexpr std::size_t text_bytes = 20;
  assert(gui.session.start_text_paste(std::string(text_bytes, 'a')));
  assert(gui.wait(
      [&] {
        return gui.client->ascii_paste_text_snapshot().state ==
               kvmux::relay::PasteUploadState::executing;
      },
      5000ms));

  // Drop every server KCP packet after execution begins, while client-to-server
  // KCP remains live. The server must keep the serial job alive past its 500 ms
  // lease using periodic K1 renewals, not reverse PasteStatus acknowledgements.
  proxy.drop_server_kcp = true;
  gui.run_for(750ms);
  assert(relay.sink.ascii_paste_snapshot().state == AsciiPasteState::active);
  assert(gui.client->ascii_paste_text_snapshot().keepalives_sent > 0);

  proxy.drop_server_kcp = false;
  assert(gui.wait(
      [&] {
        return gui.client->ascii_paste_text_snapshot().state ==
               kvmux::relay::PasteUploadState::completed;
      },
      10000ms));
  gui.session.release_control(PasteCancelReason::shutdown);
}

void paste_challenge_gap_cancels_test(const char* jpeg) {
  RelayFixture relay(jpeg);
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.write_limit = 4096;
  }
  UdpProxy proxy(relay.options());
  GuiFixture gui(proxy.options());
  gui.activate();
  release_to_settled_preview(gui);
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.keyboard_ack_delay = 40ms;
  }
  assert(gui.session.start_text_paste(std::string(20, 'a')));
  assert(gui.wait(
      [&] {
        return gui.client->ascii_paste_text_snapshot().state ==
               kvmux::relay::PasteUploadState::executing;
      },
      5000ms));
  proxy.drop_server_challenge = true;
  gui.run_for(400ms);
  const auto progress = gui.session.text_paste_progress();
  assert(progress.error == TextPasteError::canceled);
  assert(progress.cancel_reason == PasteCancelReason::link_lost);
  assert(!gui.session.snapshot().control.release_confirmed);
  gui.session.release_control(PasteCancelReason::shutdown);
}

void concurrent_network_front_start_test(const char* jpeg) {
  RelayFixture relay(jpeg);
  auto client = std::make_shared<kvmux::relay::RelayClient>(relay.options());
  kvmux::relay::NetworkCaptureSource capture(client);
  kvmux::relay::NetworkControlSink control(client);
  std::atomic<bool> go{};
  std::vector<std::thread> starters;
  for (unsigned i = 0; i < 16; ++i)
    starters.emplace_back([&, i] {
      while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
      if (i & 1U)
        control.connect({}, 0, 0);
      else
        capture.start({"relay",
                       0,
                       0,
                       {0, 1},
                       PixelFormat::mjpeg,
                       PixelFormat::mjpeg,
                       "MJPEG"});
    });
  go.store(true, std::memory_order_release);
  for (auto& starter : starters) starter.join();
  // The capture/control fronts share one client lifetime, so their racing
  // starts must coalesce into its first generation.
  assert(client->capture_snapshot().generation == 1);
  client->stop();
}

void first_frame_activation_test(const char* jpeg) {
  RelayFixture relay(jpeg);
  GuiFixture gui(relay.options(), true);
  bool injected = false;
  gui.after_session_tick = [&] {
    if (injected || !gui.session.snapshot().video_fresh) return;
    injected = true;
    assert(gui.session.snapshot().video.processed_frames == 0);
    // Complete decode/presentation after the tick cached a false video gate,
    // but before activate() checks readiness and sends its only click.
    gui.capture->hold = false;
    assert(until(
        [&] { return gui.session.snapshot().video.processed_frames > 0; }));
    auto frame = gui.session.take_latest_frame();
    assert(frame);
    gui.session.video_presented(frame->generation, frame->sequence);
    gui.presented_generation = frame->generation;
    gui.presented_arrival = frame->arrival;
    assert(until([&] {
      gui.client->gui_progress();
      const auto state = gui.session.snapshot();
      return state.control.state == ControlConnectionState::ready &&
             state.control.target_usb_ready &&
             state.control.release_confirmed && state.video_fresh;
    }));
  };
  gui.activate();
  assert(injected);
  gui.session.release_control(PasteCancelReason::shutdown);
}

void input_recovery_test(const char* jpeg) {
  RelayFixture relay(jpeg);
  GuiFixture gui(relay.options());
  gui.activate();
  gui.session.release_control(PasteCancelReason::shutdown);
  assert(gui.wait([&] {
    return gui.session.snapshot().input_state == InputState::preview;
  }));
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.hold_mouse_ack = true;
  }
  gui.session.handle_input({InputButton{InputMouseButton::left, true, 50, 50}});
  gui.session.handle_input(
      {InputButton{InputMouseButton::left, false, 50, 50}});
  assert(gui.wait([&] {
    std::lock_guard lock(relay.serial.mutex);
    return !relay.serial.held_ack.empty();
  }));
  assert(gui.session.snapshot().input_state == InputState::recovering);
  assert(!relay.sink.snapshot().applied.known);
  gui.session.handle_input({InputKey{0x05, true, false}});
  gui.session.focus_lost();
  {
    std::lock_guard lock(relay.serial.mutex);
    relay.serial.hold_mouse_ack = false;
    relay.serial.incoming.insert(relay.serial.incoming.end(),
                                 relay.serial.held_ack.begin(),
                                 relay.serial.held_ack.end());
    relay.serial.held_ack.clear();
  }
  assert(gui.wait([&] {
    return gui.session.snapshot().input_state == InputState::preview;
  }));
  gui.run_for(100ms);
  assert(gui.session.snapshot().input_state == InputState::preview);
  gui.session.handle_input({InputKey{0x05, false, false}});
  gui.activate();
  gui.session.handle_input({InputKey{0x04, true, false}});
  assert(gui.wait([&] {
    std::lock_guard lock(relay.serial.mutex);
    return std::any_of(relay.serial.received.begin(),
                       relay.serial.received.end(), [](const auto& frame) {
                         return frame.command == 2 &&
                                std::find(frame.data.begin(), frame.data.end(),
                                          4) != frame.data.end();
                       });
  }));
  const auto traffic = gui.client->traffic_snapshot();
  assert(traffic.video_received_bytes && traffic.control_received_bytes &&
         traffic.control_sent_bytes);
  gui.session.handle_input({InputKey{0x04, false, false}});
  relay.capture.stalled = true;
  gui.run_for(650ms);
  assert(gui.session.snapshot().input_state == InputState::recovering);
  relay.capture.stalled = false;
  assert(gui.wait([&] {
    return gui.session.snapshot().input_state == InputState::captured;
  }));
  gui.session.handle_input({InputKey{0xe4, true, false}});
  assert(gui.wait([&] {
    return gui.session.snapshot().input_state == InputState::preview;
  }));
  assert(gui.session.send_special(SpecialKeys::host_key));
  gui.run_for(300ms);
  assert(gui.session.snapshot().input_state == InputState::preview);
  {
    std::lock_guard lock(relay.serial.mutex);
    assert(std::any_of(relay.serial.received.begin(),
                       relay.serial.received.end(), [](const auto& report) {
                         return report.command == 2 &&
                                report.data.size() >= 2 &&
                                (report.data[0] & 0x10);
                       }));
  }
  assert(gui.session.set_mouse_mode(MouseMode::relative));
  gui.activate();
  assert(relay.sink.snapshot().applied.known &&
         relay.sink.snapshot().applied.state.mode == MouseMode::relative);
  gui.session.release_control(PasteCancelReason::shutdown);
}

struct TestCase {
  const char* name;
  void (*run)(const char*, const char*);
};

void run_concurrent_network_front_start(const char* jpeg, const char*) {
  concurrent_network_front_start_test(jpeg);
}
void run_first_frame_activation(const char* jpeg, const char*) {
  first_frame_activation_test(jpeg);
}
void run_chunked_ascii_paste_loopback(const char* jpeg, const char*) {
  chunked_ascii_paste_loopback_test(jpeg);
}
void run_paste_keepalive_blackholed_status(const char* jpeg, const char*) {
  paste_keepalive_survives_blackholed_server_status_test(jpeg);
}
void run_paste_challenge_gap_cancels(const char* jpeg, const char*) {
  paste_challenge_gap_cancels_test(jpeg);
}
void run_hevc(const char*, const char* hevc) { hevc_test(hevc); }
void run_input_recovery(const char* jpeg, const char*) {
  input_recovery_test(jpeg);
}

// Opt-in exercise of the installed codecs with real loopback transport.
void automatic_codec_loopback() {
  for (auto codec : {VideoCodec::h264, VideoCodec::hevc}) {
    RawCapture capture;
    FakeSerial serial;
    Ch9329ControlSink sink(serial.io());
    sink.connect("fake", 115200);
    assert(until([&] { return sink.snapshot().release_confirmed; }));
    kvmux::relay::RelayServer server(&capture, &sink);
    kvmux::relay::ServerOptions options;
    options.bind_address = "127.0.0.1";
    options.control_port = options.video_port = 0;
    options.codec = codec;
    std::string error;
    assert(server.start(options, error));
    kvmux::relay::ClientOptions client;
    client.control_port = server.control_port();
    client.video_port = server.video_port();
    GuiFixture gui(client);
    gui.activate();
    assert(gui.wait(
        [&] { return gui.session.snapshot().video.processed_frames >= 10; }));
    const auto video = gui.client->video_snapshot();
    assert(video.codec == codec);
    std::fprintf(stderr, "%s -> %s\n",
                 server.snapshot().encoder_diagnostic.c_str(),
                 video.decoder_diagnostic.c_str());
  }
}
int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--auto-codecs") {
    automatic_codec_loopback();
    return 0;
  }
  assert(argc >= 3);
  const std::array cases{
      TestCase{"concurrent_network_front_start",
               run_concurrent_network_front_start},
      TestCase{"first_frame_activation", run_first_frame_activation},
      TestCase{"chunked_ascii_paste_loopback",
               run_chunked_ascii_paste_loopback},
      TestCase{"paste_keepalive_blackholed_status",
               run_paste_keepalive_blackholed_status},
      TestCase{"paste_challenge_gap_cancels", run_paste_challenge_gap_cancels},
      TestCase{"hevc", run_hevc},
      TestCase{"input_recovery", run_input_recovery},
  };
  std::optional<std::string_view> requested;
  if (argc == 5 && std::string_view(argv[3]) == "--case")
    requested = argv[4];
  else if (argc != 3) {
    std::fprintf(stderr, "usage: %s <jpeg> <hevc> [--case <name>]\n", argv[0]);
    return 2;
  }
  bool matched = false;
  for (const auto& test : cases) {
    if (requested && *requested != test.name) continue;
    matched = true;
    std::fprintf(stderr, "[ RUN      ] relay_client.%s\n", test.name);
    test.run(argv[1], argv[2]);
    std::fprintf(stderr, "[       OK ] relay_client.%s\n", test.name);
  }
  if (!matched) {
    std::fprintf(stderr, "unknown relay_client case: %.*s\n",
                 static_cast<int>(requested->size()), requested->data());
    return 2;
  }
}
