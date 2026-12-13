#include "input/input_router.hpp"

#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "control/ch9329_protocol.hpp"
#include "control/hid_keyboard.hpp"

namespace {

void require(bool value, const char* message) {
  if (!value) {
    throw std::runtime_error(message);
  }
}

class FakeSink final : public kvmux::ControlSink {
 public:
  kvmux::SubmitResult submit(kvmux::ControlEvent event) override {
    events.push_back(std::move(event));
    if (auto_complete)
      snapshot_value.completed_ordinary_sequence = events.back().sequence;
    return result;
  }
  void release_all() noexcept override {
    ++releases;
    snapshot_value.release_confirmed = false;
  }
  kvmux::ControlSnapshot snapshot() const override { return snapshot_value; }
  kvmux::SubmitResult synchronize(kvmux::InputSync value) override {
    syncs.push_back(std::move(value));
    return result;
  }
  kvmux::SubmitResult start_ascii_paste(kvmux::AsciiPasteJob job) override {
    ++paste_starts;
    paste_job = std::move(job);
    paste_value = {kvmux::AsciiPasteState::active, paste_job.gestures.size(),
                   0};
    return result;
  }
  void cancel_ascii_paste() noexcept override {
    ++paste_cancels;
    if (paste_value.active())
      paste_value.state = kvmux::AsciiPasteState::completed;
  }
  kvmux::SubmitResult start_ascii_paste_text(
      std::vector<std::uint8_t> text) override {
    ++paste_text_starts;
    paste_text = std::move(text);
    paste_value = {kvmux::AsciiPasteState::active, paste_text.size(), 0};
    return result;
  }
  kvmux::AsciiPasteSnapshot ascii_paste_snapshot() const override {
    return paste_value;
  }

  kvmux::ControlSnapshot snapshot_value = [] {
    kvmux::ControlSnapshot value;
    value.state = kvmux::ControlConnectionState::ready;
    value.epoch = 7;
    value.target_usb_ready = true;
    value.release_confirmed = true;
    return value;
  }();
  kvmux::SubmitResult result{kvmux::SubmitResult::accepted};
  std::vector<kvmux::ControlEvent> events;
  std::vector<kvmux::InputSync> syncs;
  int releases{};
  int paste_starts{};
  int paste_cancels{};
  int paste_text_starts{};
  std::vector<std::uint8_t> paste_text;
  kvmux::AsciiPasteJob paste_job;
  kvmux::AsciiPasteSnapshot paste_value;
  bool auto_complete{true};
};

void capture(kvmux::InputRouter& router, FakeSink& sink, double x = 50,
             double y = 50) {
  router.handle(
      {kvmux::InputButton{kvmux::InputMouseButton::left, true, x, y}});
  require(router.state() == kvmux::InputState::arming,
          "activation starts arming");
  require(sink.events.empty(), "activation down is swallowed");
  router.handle(
      {kvmux::InputButton{kvmux::InputMouseButton::left, false, x, y}});
  router.tick();
  require(router.captured(), "activation release captures");
  require(sink.events.empty(), "activation up is swallowed");
}

}  // namespace

int main() {
  using namespace kvmux;

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    const auto click = [&] {
      router.handle({InputButton{InputMouseButton::left, true, 50, 50}});
      router.handle({InputButton{InputMouseButton::left, false, 50, 50}});
      router.tick();
      require(router.state() == InputState::preview && sink.events.empty(),
              "unavailable control/video cannot arm or defer activation");
    };
    click();  // Stale video, including a texture retained after capture
              // failure.
    router.set_video_fresh(true);
    sink.snapshot_value.state = ControlConnectionState::disconnected;
    click();
    sink.snapshot_value.state = ControlConnectionState::ready;
    sink.snapshot_value.target_usb_ready = false;
    click();
    sink.snapshot_value.target_usb_ready = true;
    sink.snapshot_value.release_confirmed = false;
    click();
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    require(router.state() == InputState::preview,
            "recovery needs a fresh click");
    capture(router, sink);
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    capture(router, sink);

    router.handle({InputKey{0x04, true, false}});
    router.handle({InputButton{InputMouseButton::left, true, 40, 40}});
    require(!sink.events.empty(), "captured key and button were forwarded");
    router.focus_lost();
    require(router.state() == InputState::releasing && sink.releases == 1 &&
                !router.text_active(),
            "focus loss still releases captured keyboard and mouse");
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    require(router.state() == InputState::preview, "release returns preview");
    sink.events.clear();
    capture(router, sink);
    router.handle({InputKey{0xe4, true, false}});
    require(router.state() == InputState::releasing && sink.events.empty() &&
                sink.releases == 2,
            "Host key releases without leaking");
    router.handle({InputKey{0xe4, false, false}});
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    require(router.state() == InputState::preview,
            "confirmed release returns preview");
    sink.events.clear();
    capture(router, sink);
    router.handle({InputKey{0x05, true, false}});
    router.minimized();
    require(router.state() == InputState::releasing && sink.releases == 3,
            "minimize still releases captured keys");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    router.handle({InputKey{0xe0, true, false}});
    capture(router, sink);
    router.handle({InputKey{0xe0, true, false}});
    router.handle({InputKey{0xe0, false, false}});
    require(sink.events.empty(), "pre-held key is isolated through release");
    router.handle({InputKey{0xe0, true, false}});
    router.handle({InputKey{0xe0, false, false}});
    require(sink.events.size() == 2 &&
                std::get<KeyEdge>(sink.events[0].payload).pressed &&
                !std::get<KeyEdge>(sink.events[1].payload).pressed,
            "new press after isolation keeps quick edges");
  }

  {
    FakeSink sink;
    // Target Caps Lock LED is feedback, not a request to press Caps Lock.
    sink.snapshot_value.keyboard_leds = 0x02;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    router.handle({InputKey{0x39, true, false}});
    capture(router, sink);
    router.handle({InputKey{0x39, true, true}});
    router.handle({InputKey{0x39, false, false}});
    require(sink.events.empty(),
            "pre-held Caps Lock and activation send no keyboard input");
    router.handle({InputKey{0xe1, true, false}});
    router.handle({InputKey{0x04, true, false}});
    HidKeyboardState keyboard;
    for (const auto& event : sink.events) {
      const auto edge = std::get<KeyEdge>(event.payload);
      require(edge.usage != 0x39, "Shift and A do not synthesize Caps Lock");
      require(keyboard.press(edge.usage), "keyboard edge admitted");
    }
    auto report =
        ch9329::keyboard_report(0, keyboard.modifiers(), keyboard.keys());
    require(
        report.data == std::vector<std::uint8_t>{0x02, 0, 0x04, 0, 0, 0, 0, 0},
        "Shift is modifier bit, not Caps Lock usage");
    keyboard.clear();
    report = ch9329::keyboard_report(0, keyboard.modifiers(), keyboard.keys());
    require(
        report.data == std::vector<std::uint8_t>(8, 0),
        "clear report releases modifiers and keys without toggling Caps Lock");
    require(keyboard.press(0x39), "Caps Lock is an ordinary HID usage");
    report = ch9329::keyboard_report(0, keyboard.modifiers(), keyboard.keys());
    require(report.data == std::vector<std::uint8_t>{0, 0, 0x39, 0, 0, 0, 0, 0},
            "Caps Lock occupies a key slot, not the modifier or reserved byte");
    router.handle({InputKey{0x39, true, false}});
    router.handle({InputKey{0x39, false, false}});
    require(sink.events.size() == 4 &&
                std::get<KeyEdge>(sink.events[2].payload).usage == 0x39 &&
                std::get<KeyEdge>(sink.events[2].payload).pressed &&
                !std::get<KeyEdge>(sink.events[3].payload).pressed,
            "only a fresh Caps Lock press forwards its edges");
  }

  {
    const Rect display{0, 0, 1920, 1080};
    const auto full = target_input_rect(display, TargetAspect::full_frame);
    const auto wide = target_input_rect(display, TargetAspect::ratio_16_9);
    const auto desktop = target_input_rect(display, TargetAspect::ratio_16_10);
    const auto classic = target_input_rect(display, TargetAspect::ratio_4_3);
    require(full.x == 0 && full.y == 0 && full.width == 1920 &&
                full.height == 1080 && wide.x == 0 && wide.width == 1920,
            "full frame and matching aspect unchanged");
    require(desktop.x == 96 && desktop.y == 0 && desktop.width == 1728 &&
                desktop.height == 1080,
            "16:10 desktop excludes embedded side bars");
    require(classic.x == 240 && classic.width == 1440 && classic.height == 1080,
            "4:3 desktop centered inside capture");
    const auto alternate = target_input_rect(
        fit_video_rect({20, 40, 800, 800}, 640, 480), TargetAspect::ratio_16_9);
    require(alternate.x == 20 && alternate.y == 215 && alternate.width == 800 &&
                alternate.height == 450,
            "alternate capture and offset layout use actual display fit");
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect(desktop);
    router.set_video_fresh(true);
    router.handle({InputButton{InputMouseButton::left, true, 50, 540}});
    require(router.state() == InputState::preview,
            "embedded bar cannot activate control");
    capture(router, sink, 960, 540);
    router.handle({InputPointerMotion{960, 540}});
    require(router.pointer_snapshot().submitted_absolute ==
                std::pair<std::uint16_t, std::uint16_t>{2048, 2048},
            "target center maps to HID center");
    require(router.pointer_snapshot().video_local ==
                std::pair<double, double>{864, 540},
            "pointer local origin is active desktop");
    router.handle({InputPointerMotion{96, 0}});
    router.handle({InputPointerMotion{1824, 1080}});
    const auto first = std::get<AbsoluteMotion>(sink.events[1].payload);
    const auto last = std::get<AbsoluteMotion>(sink.events[2].payload);
    require(first.x == 0 && first.y == 0 && last.x == 1 && last.y == 1,
            "active desktop edges map to full HID range");
    router.handle({InputButton{InputMouseButton::left, true, 960, 540}});
    router.handle({InputButton{InputMouseButton::left, false, 1900, 540}});
    const auto release = std::get<ButtonEdge>(sink.events.back().payload);
    require(!release.pressed && release.x == 1,
            "drag release in embedded bar clamps to edge");
    router.release(PasteCancelReason::shutdown);
    router.set_video_rect(full);
    require(!router.pointer_snapshot().video_local,
            "aspect change clears old event geometry");
  }

  {
    const auto wide = fit_video_rect({0, 0, 1000, 1000}, 1920, 1080);
    const auto classic = fit_video_rect({0, 0, 1200, 600}, 640, 480);
    const auto ultra = fit_video_rect({0, 0, 1600, 600}, 2560, 1080);
    require(std::abs(wide.width - 1000.0) < 1e-9 &&
                std::abs(wide.y - 218.75) < 1e-9 &&
                std::abs(wide.height - 562.5) < 1e-9,
            "16:9 letterbox");
    require(classic.width == 800 && classic.x == 200, "4:3 pillarbox");
    require(ultra.width > 1400 && ultra.height == 600, "ultrawide fit");

    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect(wide);
    router.set_video_fresh(true);
    router.handle({InputButton{InputMouseButton::left, true, 500, 10}});
    require(router.state() == InputState::preview, "black-bar click rejected");
    capture(router, sink, wide.x, wide.y);
    router.handle({InputPointerMotion{wide.x, wide.y}});
    router.handle(
        {InputPointerMotion{wide.x + wide.width, wide.y + wide.height}});
    const auto first = std::get<AbsoluteMotion>(sink.events[0].payload);
    const auto last = std::get<AbsoluteMotion>(sink.events[1].payload);
    require(first.x == 0 && first.y == 0 && last.x == 1 && last.y == 1,
            "absolute corners cover full range");
    router.handle({InputButton{InputMouseButton::left, true, 500, 500}});
    router.handle({InputButton{InputMouseButton::left, false, 2000, -10}});
    const auto release = std::get<ButtonEdge>(sink.events.back().payload);
    require(!release.pressed && release.x == 1 && release.y == 0,
            "drag release outside is sent and clipped");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 100, 100});
    router.set_video_fresh(true);
    router.set_mouse_mode(MouseMode::relative);
    capture(router, sink);
    router.handle({InputRelativeMotion{0.4, -0.4}});
    router.handle({InputRelativeMotion{300.8, -260.8}});
    int x = 0, y = 0;
    for (const auto& event : sink.events) {
      const auto motion = std::get<RelativeMotion>(event.payload);
      require(motion.dx >= -127 && motion.dx <= 127 && motion.dy >= -127 &&
                  motion.dy <= 127,
              "relative reports split to signed-byte range");
      x += static_cast<int>(motion.dx);
      y += static_cast<int>(motion.dy);
    }
    require(x == 301 && y == -261,
            "fractional and split relative totals conserved");

    router.release(PasteCancelReason::shutdown);
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    router.set_mouse_mode(MouseMode::absolute);
    router.set_mouse_mode(MouseMode::relative);
    sink.events.clear();
    capture(router, sink);
    router.handle({InputRelativeMotion{0.6, 0.6}});
    require(sink.events.empty(), "mode switch discards old fractional motion");
  }

  {
    // One dispatch cannot expand beyond the existing control-queue capacity,
    // including a single event whose gain would overflow an integer cast.
    for (const double dx : {5000.0, std::numeric_limits<double>::infinity()}) {
      FakeSink sink;
      InputRouter router(sink);
      router.set_video_rect({0, 0, 100, 100});
      router.set_video_fresh(true);
      router.set_mouse_mode(MouseMode::relative);
      router.set_relative_gain(4.0);
      capture(router, sink);
      router.handle({InputRelativeMotion{dx, 0}});
      require(sink.events.empty() && sink.releases == 1 &&
                  router.state() == InputState::releasing,
              "oversized gained motion releases without partial reports");
    }
  }

  {
    // SDL and ImGui use logical window coordinates. The GL framebuffer may
    // be 1x, 1.5x or 2x larger; it must not scale only one side of the map.
    // A complete desktop scaled into MJPEG needs no target-resolution knob.
    for (const auto source : {std::pair{1920, 1080}, std::pair{1280, 720},
                              std::pair{640, 480}, std::pair{2560, 1080}}) {
      for (const double dpi : {1.0, 1.5, 2.0}) {
        const Rect area{31.25, 87.5, 1000, 700};
        const auto logical = fit_video_rect(area, source.first, source.second);
        const auto pixels = fit_video_rect(
            {area.x * dpi, area.y * dpi, area.width * dpi, area.height * dpi},
            source.first, source.second);
        for (const bool framebuffer_coordinates : {false, true}) {
          FakeSink sink;
          InputRouter router(sink);
          const Rect rect = framebuffer_coordinates ? pixels : logical;
          router.set_video_rect(rect);
          router.set_video_fresh(true);
          capture(router, sink, rect.x, rect.y);
          // Official WCH section 2.2.4: (100,100) on 1280x768
          // maps to (320,533), using width/height, NOT width-1.
          const double u = 100.0 / 1280.0;
          const double v = 100.0 / 768.0;
          const double x = rect.x + rect.width * u;
          const double y = rect.y + rect.height * v;
          router.handle({InputPointerMotion{x, y}});
          const auto motion =
              std::get<AbsoluteMotion>(sink.events.back().payload);
          require(std::lround(motion.x * 4095) == 320 &&
                      std::lround(motion.y * 4095) == 533,
                  "scaled video, letterbox and HiDPI preserve WCH coordinates");
          router.handle({InputButton{InputMouseButton::left, true, x, y}});
          const auto button = std::get<ButtonEdge>(sink.events.back().payload);
          router.handle({InputWheel{1, x, y}});
          const auto wheel =
              std::get<VerticalWheel>(sink.events.back().payload);
          require(button.x == motion.x && button.y == motion.y &&
                      wheel.x == motion.x && wheel.y == motion.y,
                  "motion, button and wheel share the same absolute mapping");
        }
      }
    }
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({20, 30, 200, 100});
    router.set_video_fresh(true);
    capture(router, sink, 50, 50);
    require(!router.pointer_snapshot().submitted_absolute,
            "activation sends no coordinates");
    router.handle({InputPointerMotion{70, 80}});
    auto pointer = router.pointer_snapshot();
    require(pointer.video_local == std::pair{50.0, 50.0} &&
                pointer.submitted_absolute ==
                    std::pair<std::uint16_t, std::uint16_t>{1024, 2048},
            "diagnostics show video-local units and accepted HID coordinates");
    require(pointer.video_rect && pointer.video_rect->x == 20 &&
                pointer.video_rect->y == 30 &&
                pointer.video_rect->width == 200 &&
                pointer.video_rect->height == 100,
            "diagnostics retain event-time mapping rectangle");
    router.set_video_rect({20, 30, 200, 100});
    require(router.pointer_snapshot().submitted_absolute ==
                pointer.submitted_absolute,
            "unchanged layout preserves pointer diagnostics");
    const auto event_count = sink.events.size();
    for (const auto rect :
         {Rect{21, 30, 200, 100}, Rect{21, 31, 200, 100},
          Rect{21, 31, 201, 100}, Rect{21, 31, 201, 101}, Rect{}}) {
      router.set_video_rect(rect);
      const auto cleared = router.pointer_snapshot();
      require(!cleared.video_rect && !cleared.video_local &&
                  !cleared.submitted_absolute && !cleared.submitted_relative,
              "changed mapping origin or extent clears stale diagnostics");
      require(router.captured(), "layout change does not release capture");
      if (rect.width > 0) router.handle({InputPointerMotion{70, 80}});
    }
    require(sink.events.size() == event_count + 4,
            "layout changes do not send control events");
    router.set_video_rect({20, 30, 200, 100});
    router.handle({InputButton{InputMouseButton::left, true, 120, 55}});
    require(router.pointer_snapshot().submitted_absolute ==
                std::pair<std::uint16_t, std::uint16_t>{2048, 1024},
            "button updates submitted coordinates");
    sink.result = SubmitResult::overloaded;
    router.handle({InputPointerMotion{220, 130}});
    pointer = router.pointer_snapshot();
    require(!pointer.video_local && !pointer.submitted_absolute &&
                !pointer.submitted_relative,
            "rejected submission clears diagnostics instead of reporting "
            "predicted coordinates");
  }
  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    router.set_mouse_mode(MouseMode::relative);
    capture(router, sink);
    router.handle({InputRelativeMotion{0.4, 0.4}});
    require(!router.pointer_snapshot().submitted_relative,
            "fractional unsent delta stays absent");
    router.handle({InputRelativeMotion{2.0, -3.0}});
    require(router.pointer_snapshot().submitted_relative == std::pair{2, -2} &&
                !router.pointer_snapshot().submitted_absolute,
            "relative diagnostics report accepted integral delta, not absolute "
            "coordinates");
    router.set_video_fresh(false);
    require(!router.pointer_snapshot().submitted_relative,
            "stale video clears diagnostics");
    router.set_video_fresh(true);
    router.handle({InputRelativeMotion{1, 1}});
    router.release(PasteCancelReason::shutdown);
    require(!router.pointer_snapshot().submitted_relative,
            "release clears diagnostics");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    const auto start = InputRouter::Clock::now();
    const auto result = router.start_text("A!", start);
    require(result && router.text_active() && sink.paste_starts == 1,
            "local text starts one composite job");
    require(sink.events.empty() && sink.paste_job.gestures.size() == 2,
            "local text sends mapped gestures only to the paste job");
    sink.paste_value.completed_gestures = 1;
    router.tick(start + std::chrono::milliseconds(1));
    auto progress = router.text_paste_snapshot();
    require(progress.active && progress.planned_gestures == 2 &&
                progress.scheduled_gestures == 1,
            "local progress comes from serial paste snapshot");
    sink.paste_value.state = AsciiPasteState::completed;
    sink.paste_value.completed_gestures = 2;
    router.tick(start + std::chrono::milliseconds(2));
    progress = router.text_paste_snapshot();
    require(!router.text_active() && !progress.active &&
                progress.scheduled_gestures == 2,
            "terminal serial snapshot ends local paste without text edges");
    require(static_cast<bool>(
                router.start_text("ab", start + std::chrono::milliseconds(3))),
            "new local paste starts");
    router.handle({InputKey{0x04, true, false}});
    require(
        !router.text_active() && sink.paste_cancels >= 1 && sink.releases > 0,
        "physical key cancels local composite paste before release");
    require(router.text_paste_snapshot().error == TextPasteError::canceled &&
                router.text_paste_snapshot().cancel_reason ==
                    PasteCancelReason::key_press,
            "a press edge records key_press");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    router.handle({InputKey{0x28, true, false}});
    const auto start = InputRouter::Clock::now();
    require(static_cast<bool>(router.start_text("ab", start)),
            "paste starts while Enter is held");
    const auto cancels = sink.paste_cancels;
    const auto events = sink.events.size();
    router.handle({InputKey{0x28, true, true}});
    router.handle({InputKey{0x28, false, false}});
    for (std::uint16_t usage = 0xe0; usage <= 0xe7; ++usage) {
      if (usage == 0xe4) continue;  // Default Host key.
      router.handle({InputKey{usage, true, false}});
      router.handle({InputKey{usage, false, false}});
    }
    require(router.text_active() && sink.paste_cancels == cancels &&
                sink.events.size() == events,
            "modifiers, repeat and release during paste stay local");
    router.handle({InputKey{0x04, true, false}});
    const auto progress = router.text_paste_snapshot();
    require(!progress.active && progress.error == TextPasteError::canceled &&
                progress.cancel_reason == PasteCancelReason::key_press &&
                sink.events.size() == events,
            "a press edge cancels paste and submits no key");
  }

  {
    FakeSink sink;
    InputRouter router(sink, 0xe7);
    router.set_video_fresh(true);
    require(static_cast<bool>(router.start_text("ab")),
            "start with GUI Host key");
    router.handle({InputKey{0xe4, true, false}});
    require(router.text_active(), "non-Host right Control stays local");
    router.handle({InputKey{0xe7, true, false}});
    require(!router.text_active() && sink.paste_cancels > 0,
            "configured Host modifier still cancels paste");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    router.handle({InputKey{0x28, true, false}});
    require(static_cast<bool>(router.start_text("ab")),
            "ASCII paste starts while Enter is held");
    const auto events = sink.events.size();
    const auto releases = sink.releases;
    router.focus_lost();
    router.minimized();
    require(router.text_active() && sink.releases == releases &&
                sink.events.size() == events &&
                router.text_paste_snapshot().window_background,
            "ASCII paste keeps running and does not release Alt");
    router.focus_returned();
    require(!router.text_paste_snapshot().window_background,
            "ASCII paste clears the background mark on focus return");
    router.set_video_fresh(false);
    router.tick();
    require(
        !router.text_active() && router.text_paste_snapshot().cancel_reason ==
                                     PasteCancelReason::video_stale,
        "stale video still cancels ASCII paste");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    require(static_cast<bool>(router.start_text("ab")), "paste starts");
    router.set_video_fresh(false);
    router.tick();
    const auto progress = router.text_paste_snapshot();
    require(!progress.active && progress.error == TextPasteError::canceled &&
                progress.cancel_reason == PasteCancelReason::video_stale &&
                sink.releases > 0,
            "stale video cancels through release");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    require(static_cast<bool>(router.start_text("ab")), "paste starts");
    sink.snapshot_value.release_confirmed = false;
    router.tick();
    const auto progress = router.text_paste_snapshot();
    require(!progress.active && progress.error == TextPasteError::canceled &&
                progress.cancel_reason == PasteCancelReason::link_lost &&
                sink.releases > 0,
            "unconfirmed release cancels as link_lost");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    require(static_cast<bool>(router.start_text("ab")), "paste starts");
    sink.paste_value.state = AsciiPasteState::canceled;
    sink.paste_value.cancel_reason = PasteCancelReason::none;
    router.tick();
    const auto progress = router.text_paste_snapshot();
    require(!progress.active && progress.error == TextPasteError::canceled &&
                progress.cancel_reason == PasteCancelReason::unknown,
            "a canceled paste with no reason is unknown");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    capture(router, sink);
    const auto rejected = router.start_text("ab");
    require(rejected.error == TextPasteError::canceled &&
                rejected.cancel_reason == PasteCancelReason::not_ready,
            "paste start outside preview is not_ready");
    router.release(PasteCancelReason::shutdown);
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    sink.snapshot_value.release_confirmed = false;
    const auto offline = router.start_text("ab");
    require(offline.error == TextPasteError::canceled &&
                offline.cancel_reason == PasteCancelReason::link_lost,
            "paste start without a ready sink is link_lost");
  }

  {
    // A relay must apply the empty-state barrier before it accepts synthetic
    // edges.
    FakeSink sink;
    sink.snapshot_value.recoverable_transport = true;
    InputRouter router(sink);
    router.set_video_fresh(true);
    const auto start = InputRouter::Clock::now();
    require(router.start_text("A", start) && router.injected_active(),
            "text owns the temporary injected-input lease");
    require(sink.syncs.size() == 1 && sink.events.empty(),
            "relay text begins with a synchronization barrier, not an edge");
    router.tick(start + std::chrono::milliseconds(1));
    require(sink.events.empty(),
            "text waits for the applied synchronization ACK");
    const auto& sync = sink.syncs.back();
    sink.snapshot_value.applied = {true, sync.epoch, sync.intent_generation,
                                   sync.revision, sync.state};
    router.tick(start + std::chrono::milliseconds(2));
    require(sink.paste_text_starts == 1 &&
                sink.paste_text == std::vector<std::uint8_t>{'A'},
            "relay text uploads normalized bytes after the synchronization "
            "barrier");
    router.cancel_text(PasteCancelReason::user);
    require(sink.paste_cancels >= 1 && sink.releases > 0,
            "cancel releases the remote paste transaction");
  }

  {
    // The remote transport maps each upload/authorization/commit phase to
    // active. The router must retain its temporary intent for every such
    // nonterminal snapshot, and only release it at a terminal snapshot.
    FakeSink sink;
    sink.snapshot_value.recoverable_transport = true;
    InputRouter router(sink);
    router.set_video_fresh(true);
    const auto start = InputRouter::Clock::now();
    require(static_cast<bool>(router.start_text("A", start)),
            "remote transaction starts");
    const auto& sync = sink.syncs.back();
    sink.snapshot_value.applied = {true, sync.epoch, sync.intent_generation,
                                   sync.revision, sync.state};
    router.tick(start + std::chrono::milliseconds(1));
    require(sink.paste_text_starts == 1,
            "remote transaction passed its barrier");
    for ([[maybe_unused]] const auto phase :
         {"uploading", "complete", "authorizing", "authorized",
          "commit pending", "executing"}) {
      sink.paste_value = {AsciiPasteState::active, 1, 0};
      router.tick(start + std::chrono::milliseconds(2));
      require(router.text_active() && router.injected_active(),
              "every nonterminal remote paste phase retains the input lease");
    }
    sink.paste_value = {AsciiPasteState::completed, 1, 1};
    router.tick(start + std::chrono::milliseconds(3));
    require(!router.text_active() && !router.injected_active(),
            "only a terminal remote paste state releases the input lease");
  }

  {
    FakeSink sink;
    InputRouter router(sink);
    router.set_video_fresh(true);
    sink.snapshot_value.release_confirmed = false;
    require(!router.send_keep_alive() && sink.events.empty(),
            "keep-alive waits for a released, ready sink");
    sink.snapshot_value.release_confirmed = true;
    require(router.send_keep_alive(),
            "idle preview sends one alternating wiggle");
    require(sink.events.size() == 1 &&
                std::get<RelativeMotion>(sink.events[0].payload).dx == 1 &&
                std::get<RelativeMotion>(sink.events[0].payload).dy == 0,
            "first keep-alive wiggle moves one count right");
    sink.events.clear();
    require(router.send_keep_alive(),
            "wiggle direction alternates on the next attempt");
    require(sink.events.size() == 1 &&
                std::get<RelativeMotion>(sink.events[0].payload).dx == -1,
            "second keep-alive wiggle moves one count left");
    sink.events.clear();
    router.set_video_rect({0, 0, 200, 200});
    capture(router, sink);
    require(!router.send_keep_alive() && sink.events.empty(),
            "captured control needs no keep-alive wiggle");
  }

  {
    // A relay admits ordinary reports only behind a confirmed empty-state
    // barrier with an active control lease, so the keep-alive wiggle must
    // borrow the special-key lease and synchronization.
    FakeSink sink;
    sink.snapshot_value.recoverable_transport = true;
    InputRouter router(sink);
    router.set_video_rect({0, 0, 200, 200});
    router.set_video_fresh(true);
    const auto start = InputRouter::Clock::now();
    require(!router.send_keep_alive(start) && sink.syncs.empty(),
            "relay keep-alive skips a session with no known pointer");
    router.handle({InputButton{InputMouseButton::left, true, 100, 100}});
    router.handle({InputButton{InputMouseButton::left, false, 100, 100}});
    router.tick(start + std::chrono::milliseconds(1));
    require(router.state() == InputState::recovering && sink.syncs.size() == 1,
            "relay capture arms through synchronization");
    const auto& arm_sync = sink.syncs.back();
    sink.snapshot_value.applied = {true, arm_sync.epoch,
                                   arm_sync.intent_generation,
                                   arm_sync.revision, arm_sync.state};
    router.tick(start + std::chrono::milliseconds(2));
    require(router.captured(), "acked relay synchronization captures");
    router.handle({InputPointerMotion{100, 100}});
    router.release(PasteCancelReason::shutdown);
    sink.snapshot_value.release_confirmed = true;
    router.tick(start + std::chrono::milliseconds(3));
    require(router.state() == InputState::preview,
            "released relay session returns to preview");
    sink.events.clear();
    require(router.send_keep_alive(start + std::chrono::milliseconds(4)),
            "relay keep-alive takes the control lease");
    require(router.injected_active() && sink.syncs.size() == 2 &&
                sink.events.empty(),
            "relay keep-alive synchronizes before any edge");
    const auto& sync = sink.syncs.back();
    sink.snapshot_value.applied = {true, sync.epoch, sync.intent_generation,
                                   sync.revision, sync.state};
    router.tick(start + std::chrono::milliseconds(5));
    require(sink.events.size() == 1 &&
                std::get<RelativeMotion>(sink.events[0].payload).dx != 0,
            "relay wiggle follows the confirmed barrier");
    const int first_wiggle =
        static_cast<int>(std::get<RelativeMotion>(sink.events[0].payload).dx);
    require(!router.injected_active(),
            "relay keep-alive releases the lease after its wiggle");
    router.release(PasteCancelReason::shutdown);
    sink.snapshot_value.release_confirmed = true;
    router.tick(start + std::chrono::milliseconds(6));
    sink.events.clear();
    require(router.send_keep_alive(start + std::chrono::milliseconds(7)),
            "a second relay keep-alive schedules");
    const auto& second = sink.syncs.back();
    sink.snapshot_value.applied = {true, second.epoch, second.intent_generation,
                                   second.revision, second.state};
    router.tick(start + std::chrono::milliseconds(8));
    require(sink.events.size() == 1 &&
                std::get<RelativeMotion>(sink.events[0].payload).dx ==
                    -first_wiggle,
            "relay wiggle directions alternate");
  }

  {
    const std::string text(65536, 'a');
    const auto mapped = map_us_ascii_text(text);
    require(mapped && mapped.gestures.size() == text.size(),
            "mapper accepts the relay transaction limit");
    require(map_us_ascii_text(text + 'a').error == TextPasteError::too_long,
            "mapper rejects text beyond the relay transaction limit");
  }

  {
    class CaptureSink : public spdlog::sinks::base_sink<std::mutex> {
     public:
      std::vector<std::string> lines;

     protected:
      void sink_it_(const spdlog::details::log_msg& message) override {
        lines.emplace_back(message.payload.begin(), message.payload.end());
      }
      void flush_() override {}
    };
    auto captured = std::make_shared<CaptureSink>();
    auto logger = std::make_shared<spdlog::logger>("hex-paste", captured);
    logger->set_level(spdlog::level::info);
    const auto previous = spdlog::default_logger();
    spdlog::set_default_logger(logger);

    const std::string han = "\xE4\xB8\xAD";
    const std::string mixed = std::string("a") + han;
    FakeSink sink;
    InputRouter router(sink);
    const auto refused = router.start_windows_hex_text(han);
    require(refused.error == TextPasteError::num_lock && sink.paste_starts == 0,
            "NumLock off refuses Windows hex paste before any key");
    sink.snapshot_value.keyboard_leds = 0x01;
    sink.snapshot_value.recoverable_transport = true;
    const auto relay = router.start_windows_hex_text(han);
    require(relay.error == TextPasteError::canceled &&
                relay.cancel_reason == PasteCancelReason::not_ready &&
                sink.paste_starts == 0,
            "relay control does not start a local hex job");
    sink.snapshot_value.recoverable_transport = false;
    const auto ascii = router.start_text(han);
    require(ascii.error == TextPasteError::non_ascii && sink.paste_starts == 0,
            "ASCII paste still rejects non-ASCII");
    const auto started = router.start_windows_hex_text(mixed);
    require(started && sink.paste_starts == 1 &&
                sink.paste_job.gestures.size() == 2 &&
                router.text_paste_snapshot().windows_hex,
            "Windows hex paste submits one gesture per scalar");
    require(sink.paste_job.gestures[0].size() == 2 &&
                sink.paste_job.gestures[0][0].usage == 0x04 &&
                sink.paste_job.gestures[1].size() == 12 &&
                sink.paste_job.gestures[1].front().usage == 0xe2 &&
                sink.paste_job.gestures[1].front().pressed &&
                sink.paste_job.gestures[1][1].usage == 0x57 &&
                sink.paste_job.gestures[1].back().usage == 0xe2 &&
                !sink.paste_job.gestures[1].back().pressed,
            "mixed paste keeps ASCII edges and the hex Alt sequence");
    router.cancel_text(PasteCancelReason::user);
    require(sink.releases == 1 && !router.text_active(),
            "cancel takes the common release path");
    sink.snapshot_value.release_confirmed = true;
    router.tick();
    require(router.state() == InputState::preview, "release returns preview");
    require(static_cast<bool>(router.start_windows_hex_text(han)),
            "second hex paste starts");
    router.handle({InputKey{0xe2, true, false}});
    router.handle({InputKey{0xe2, false, false}});
    require(router.text_active(), "local Alt does not interrupt hex paste");
    router.focus_lost();
    router.minimized();
    require(sink.releases == 1 && router.text_active() &&
                router.text_paste_snapshot().window_background,
            "focus loss and minimize keep the hex paste running");
    router.focus_returned();
    require(
        router.text_active() && !router.text_paste_snapshot().window_background,
        "focus return clears the background mark");
    router.cancel_text(PasteCancelReason::user);
    require(
        sink.releases == 2 && !router.text_active(),
        "user cancel still releases after the window was in the background");

    std::string logs;
    for (const auto& line : captured->lines) logs += line;
    require(logs.find("phase=refused") != std::string::npos &&
                logs.find("result=num_lock") != std::string::npos &&
                logs.find("reason=user") != std::string::npos &&
                logs.find("reason=focus_lost") == std::string::npos &&
                logs.find("code_points=2") != std::string::npos,
            "hex paste log records phase and counts, not a focus-loss cancel");
    require(logs.find(han) == std::string::npos &&
                logs.find("4e2d") == std::string::npos &&
                logs.find("4E2D") == std::string::npos &&
                logs.find("7684") == std::string::npos,
            "hex paste log does not record text or code-point values");
    spdlog::set_default_logger(previous);
  }

  return EXIT_SUCCESS;
}
