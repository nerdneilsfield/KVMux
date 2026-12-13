#include "app/ui_panels.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "app/ui_theme.hpp"
#include "input/us_ascii_text.hpp"
#include "input/windows_hex_text.hpp"
#include "network/relay_selection.hpp"
#include "support/build_info.hpp"

namespace kvmux {

std::string link_status_text(const LinkStatus& link) {
  if (link.ready) return "Ready";
  if (!link.error.empty()) return "Failed: " + link.error;
  if (link.state == "Fault" || link.state == "Permission denied" ||
      link.state == "Stalled") {
    return "Failed: " + link.state;
  }
  if (link.state == "Stopped" || link.state == "Disconnected")
    return link.state;
  return "Connecting";
}

namespace {

UiAction action(UiActionKind kind) {
  UiAction out;
  out.kind = kind;
  return out;
}

void show_paste_progress(const TextPasteSnapshot& paste,
                         const ControlSnapshot& control) {
  const char* background = paste.window_background ? " · 窗口不在前台" : "";
  if (!paste.windows_hex) {
    ImGui::Text("Typing ASCII: %zu/%zu scheduled%s", paste.scheduled_gestures,
                paste.planned_gestures, background);
    return;
  }
  const auto estimate = estimate_windows_hex_paste(paste.normalized_characters,
                                                   control.last_ack_rtt);
  if (estimate.microseconds > 0) {
    ImGui::Text("Typing: %zu/%zu  ·  估算 %zu 帧，约 %.1f 秒%s",
                paste.scheduled_gestures, paste.planned_gestures,
                estimate.frames,
                static_cast<double>(estimate.microseconds) / 1.0e6, background);
  } else {
    ImGui::Text("Typing: %zu/%zu  ·  估算 %zu 帧%s", paste.scheduled_gestures,
                paste.planned_gestures, estimate.frames, background);
  }
}

void show_hex_rejections(const WindowsHexPasteCounts& counts) {
  if (counts.rejected() == 0) return;
  ImGui::Text("拒绝了 %zu 个码点，整段未发送。", counts.rejected());
  if (counts.invalid_utf8 != 0)
    ImGui::Text("非法 UTF-8：%zu", counts.invalid_utf8);
  if (counts.surrogate != 0) ImGui::Text("代理项：%zu", counts.surrogate);
  if (counts.above_bmp != 0) ImGui::Text("BMP 以外：%zu", counts.above_bmp);
  if (counts.control != 0) ImGui::Text("控制字符：%zu", counts.control);
  if (counts.bare_carriage_return != 0)
    ImGui::Text("单独的回车：%zu", counts.bare_carriage_return);
}

Rect paint_region_button(ImDrawList* draw, ImVec2 pos, const char* label,
                         bool primary) {
  const ImVec2 text = ImGui::CalcTextSize(label);
  constexpr float pad_x = 8.F;
  constexpr float pad_y = 4.F;
  const ImVec2 end{pos.x + text.x + pad_x * 2.F, pos.y + text.y + pad_y * 2.F};
  draw->AddRectFilled(
      pos, end, theme::packed(primary ? theme::accent_fill : theme::surface),
      4.F);
  draw->AddRect(pos, end,
                theme::packed(primary ? theme::highlight : theme::border), 4.F);
  draw->AddText({pos.x + pad_x, pos.y + pad_y},
                theme::packed(primary ? theme::on_accent : theme::text), label);
  return {pos.x, pos.y, end.x - pos.x, end.y - pos.y};
}

void draw_saved_region(ImDrawList* draw, const Rect& video,
                       const FrameCrop& crop, int source_width,
                       int source_height) {
  if (source_width <= 0 || source_height <= 0 || video.width <= 0.0 ||
      video.height <= 0.0)
    return;
  const double scale_x = video.width / static_cast<double>(source_width);
  const double scale_y = video.height / static_cast<double>(source_height);
  const ImVec2 lo{
      static_cast<float>(video.x + static_cast<double>(crop.x) * scale_x),
      static_cast<float>(video.y + static_cast<double>(crop.y) * scale_y)};
  const ImVec2 hi{
      static_cast<float>(video.x +
                         static_cast<double>(crop.x + crop.width) * scale_x),
      static_cast<float>(video.y +
                         static_cast<double>(crop.y + crop.height) * scale_y)};
  draw->AddRect(lo, hi, theme::packed(theme::highlight), 0.F, 0, 2.F);
}

void draw_region_actions(ImDrawList* draw, MediaUi& media, ImVec2 lo, ImVec2 hi,
                         float left, float top, float right, float bottom) {
  const ImVec2 confirm_text = ImGui::CalcTextSize("确认");
  const ImVec2 cancel_text = ImGui::CalcTextSize("取消");
  constexpr float pad_x = 8.F;
  constexpr float pad_y = 4.F;
  constexpr float gap = 8.F;
  const float confirm_w = confirm_text.x + pad_x * 2.F;
  const float cancel_w = cancel_text.x + pad_x * 2.F;
  const float height = std::max(confirm_text.y, cancel_text.y) + pad_y * 2.F;
  const float row = confirm_w + gap + cancel_w;
  float x = hi.x + gap;
  float y = lo.y;
  if (x + row > right) {
    x = lo.x;
    y = hi.y + gap;
  }
  if (y + height > bottom) y = lo.y - height - gap;
  if (x < left) x = left;
  if (y < top) y = top;
  if (x + row > right) x = std::max(left, right - row);
  media.region_confirm_hit = paint_region_button(draw, {x, y}, "确认", true);
  media.region_cancel_hit =
      paint_region_button(draw, {x + confirm_w + gap, y}, "取消", false);
  media.region_buttons = true;
}

void record_local_region(UiState& ui) {
  const auto pos = ImGui::GetWindowPos();
  const auto size = ImGui::GetWindowSize();
  ui.overlay.local_regions.push_back(
      {pos.x, pos.y, pos.x + size.x, pos.y + size.y});
}

void format_pointer(const InputPointerSnapshot& pointer, char* local,
                    std::size_t local_n, char* submitted,
                    std::size_t submitted_n) {
  if (pointer.video_local)
    std::snprintf(local, local_n, "P:%.0f,%.0f", pointer.video_local->first,
                  pointer.video_local->second);
  else
    std::snprintf(local, local_n, "P:--");
  if (pointer.submitted_absolute)
    std::snprintf(submitted, submitted_n, "H:%u,%u",
                  static_cast<unsigned>(pointer.submitted_absolute->first),
                  static_cast<unsigned>(pointer.submitted_absolute->second));
  else if (pointer.submitted_relative)
    std::snprintf(submitted, submitted_n, "d:%d,%d",
                  pointer.submitted_relative->first,
                  pointer.submitted_relative->second);
  else
    std::snprintf(submitted, submitted_n, "H:--");
}

bool relay_port_ok(int port) { return port > 0 && port <= 65535; }

bool media_menu_item(const char* label, bool enabled, const char* reason) {
  const bool pressed = ImGui::MenuItem(label, nullptr, false, enabled);
  if (!enabled && reason != nullptr &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", reason);
  }
  return pressed;
}

bool action_button(const char* label, bool enabled, const char* reason,
                   bool primary = false) {
  if (primary) theme::push_primary_button();
  ImGui::BeginDisabled(!enabled);
  const bool pressed = ImGui::Button(label);
  ImGui::EndDisabled();
  if (primary) theme::pop_primary_button();
  if (!enabled && reason != nullptr &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", reason);
  }
  return enabled && pressed;
}

void show_port_error(int port, const char* label) {
  if (!relay_port_ok(port)) ImGui::Text("%s must be from 1 to 65535.", label);
}

void baud_combo(int& baud) {
  // Datasheet rates. docs/ch9329-baud.md. A saved custom rate stays visible
  // until the user picks one of these.
  constexpr int kRates[] = {1200,  2400,  4800,  9600,  14400,
                            19200, 38400, 57600, 115200};
  char preview[16];
  std::snprintf(preview, sizeof(preview), "%d", baud);
  if (!ImGui::BeginCombo("##baud", preview)) return;
  for (const int rate : kRates) {
    char item[16];
    std::snprintf(item, sizeof(item), "%d", rate);
    if (ImGui::Selectable(item, baud == rate)) baud = rate;
  }
  ImGui::EndCombo();
}

void note_rebuild_ui(ConnectionForm& form) {
  form.capture_only = form.control_target == ControlTarget::none;
  form.screen2_open = false;
  form.second_device_id.clear();
  form.modes2.clear();
  form.selected_mode2 = -1;
  form.devices.clear();
  form.modes.clear();
  form.selected_device = form.selected_mode = -1;
}

void append_text_paste(UiState& ui, const SessionView& view,
                       UiActions& actions) {
  auto& paste_ui = ui.paste;
  const auto& paste = view.paste;
  if (view.snapshot.text_paste_active) {
    show_paste_progress(paste, view.snapshot.control);
    if (ImGui::Button("Cancel typing")) {
      paste_ui.cancelled = true;
      actions.add(action(UiActionKind::cancel_text_paste));
      paste_ui.buffer.fill('\0');
      paste_ui.removed = 0;
    }
    return;
  }
  ImGui::TextUnformatted("US ASCII only. Target keyboard layout must be US.");
  ImGui::InputTextMultiline("##ascii-text", paste_ui.buffer.data(),
                            paste_ui.buffer.size(),
                            {-1.F, ImGui::GetTextLineHeight() * 6.F});
  if (paste_ui.removed)
    ImGui::Text("Removed unsupported characters: %zu", paste_ui.removed);
  if (paste_ui.error != TextPasteError::none) {
    ImGui::TextWrapped("%s", paste_ui.error == TextPasteError::canceled
                                 ? paste_cancel_message(paste_ui.cancel_reason)
                                 : text_paste_error_label(paste_ui.error));
    if (paste_ui.error == TextPasteError::bare_carriage_return ||
        paste_ui.error == TextPasteError::non_ascii ||
        paste_ui.error == TextPasteError::unsupported) {
      if (ImGui::Button("Remove unsupported")) {
        const auto filtered = filter_us_ascii_text(paste_ui.buffer.data());
        paste_ui.removed = filtered.removed;
        std::snprintf(paste_ui.buffer.data(), paste_ui.buffer.size(), "%s",
                      filtered.text.c_str());
        paste_ui.error = TextPasteError::none;
        paste_ui.cancel_reason = PasteCancelReason::none;
      }
      ImGui::SameLine();
    }
  }
  ImGui::BeginDisabled(ui.connection.capture_only ||
                       view.snapshot.input_state != InputState::preview);
  const auto prepared = map_us_ascii_text(paste_ui.buffer.data());
  ImGui::Text("Prepared: %zu characters", prepared.normalized_characters);
  if (ImGui::Button("Type ASCII")) {
    auto start = action(UiActionKind::start_text_paste);
    start.text = paste_ui.buffer.data();
    actions.add(std::move(start));
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel")) {
    paste_ui.buffer.fill('\0');
    paste_ui.removed = 0;
    paste_ui.error = TextPasteError::none;
    paste_ui.cancel_reason = PasteCancelReason::none;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Type host clipboard")) {
    char* clipboard = SDL_GetClipboardText();
    if (!clipboard) {
      paste_ui.error = TextPasteError::unsupported;
    } else {
      paste_ui.clipboard_loaded_bytes = std::strlen(clipboard);
      const auto mapped = map_us_ascii_text(clipboard);
      paste_ui.clipboard_loaded_characters = mapped.normalized_characters;
      if (ui.debug)
        spdlog::debug(
            "Clipboard text loaded: bytes={} characters={} mapping={}",
            paste_ui.clipboard_loaded_bytes,
            paste_ui.clipboard_loaded_characters,
            debug_text_paste_error(mapped.error));
      if (paste_ui.clipboard_loaded_bytes < paste_ui.buffer.size()) {
        std::snprintf(paste_ui.buffer.data(), paste_ui.buffer.size(), "%s",
                      clipboard);
        paste_ui.removed = 0;
        paste_ui.error = mapped.error;
      } else {
        paste_ui.clipboard_loaded_bytes = 0;
        paste_ui.clipboard_loaded_characters = 0;
        paste_ui.error = TextPasteError::too_long;
      }
      SDL_free(clipboard);
    }
  }
  if (paste_ui.clipboard_loaded_bytes) {
    ImGui::Text("Clipboard loaded: %zu bytes, %zu characters",
                paste_ui.clipboard_loaded_bytes,
                paste_ui.clipboard_loaded_characters);
  }
}

void append_windows_hex_paste(UiState& ui, const SessionView& view,
                              UiActions& actions) {
  auto& paste_ui = ui.paste;
  const auto& paste = view.paste;
  if (view.snapshot.text_paste_active) {
    show_paste_progress(paste, view.snapshot.control);
    if (ImGui::Button("Cancel typing")) {
      paste_ui.cancelled = true;
      actions.add(action(UiActionKind::cancel_text_paste));
      paste_ui.buffer.fill('\0');
      paste_ui.removed = 0;
    }
    return;
  }
  ImGui::InputTextMultiline("##windows-hex-text", paste_ui.buffer.data(),
                            paste_ui.buffer.size(),
                            {-1.F, ImGui::GetTextLineHeight() * 6.F});
  const auto prepared = map_windows_hex_paste(paste_ui.buffer.data());
  show_hex_rejections(prepared.rejected);
  if (paste_ui.error == TextPasteError::num_lock ||
      paste_ui.error == TextPasteError::canceled ||
      paste_ui.error == TextPasteError::too_long ||
      paste_ui.error == TextPasteError::empty) {
    ImGui::TextWrapped("%s", paste_ui.error == TextPasteError::canceled
                                 ? paste_cancel_message(paste_ui.cancel_reason)
                                 : text_paste_error_label(paste_ui.error));
  }
  const bool ready =
      view.snapshot.control.state == ControlConnectionState::ready &&
      view.snapshot.control.target_usb_ready &&
      view.snapshot.control.release_confirmed;
  const bool num_lock = (view.snapshot.control.keyboard_leds & 1U) != 0;
  const bool relay = view.snapshot.control.recoverable_transport;
  if (!ready) {
    ImGui::TextUnformatted("控制未就绪，未发送。");
  } else if (!num_lock) {
    ImGui::TextUnformatted("目标机 NumLock 关闭或尚未读到，未发送。");
  } else if (relay) {
    ImGui::TextUnformatted("这条控制链路不发送 Windows 十六进制粘贴。");
  }
  if (prepared) {
    const auto estimate = estimate_windows_hex_paste(
        prepared.normalized_characters, view.snapshot.control.last_ack_rtt);
    if (estimate.microseconds > 0) {
      ImGui::Text("准备 %zu 个码点，估算 %zu 帧，约 %.1f 秒。",
                  prepared.normalized_characters, estimate.frames,
                  static_cast<double>(estimate.microseconds) / 1.0e6);
    } else {
      ImGui::Text("准备 %zu 个码点，估算 %zu 帧。",
                  prepared.normalized_characters, estimate.frames);
    }
  }
  const bool can_start = static_cast<bool>(prepared) && ready && num_lock &&
                         !relay && !ui.connection.capture_only &&
                         view.snapshot.input_state == InputState::preview;
  const char* start_reason = nullptr;
  if (!can_start) {
    if (ui.connection.capture_only)
      start_reason = "当前没有控制连接";
    else if (!ready)
      start_reason = "控制未就绪，未发送。";
    else if (!num_lock)
      start_reason = "目标机 NumLock 关闭或尚未读到，未发送。";
    else if (relay)
      start_reason = "这条控制链路不发送 Windows 十六进制粘贴。";
    else if (view.snapshot.input_state != InputState::preview)
      start_reason = "先回到预览再粘贴。";
    else
      start_reason = text_paste_error_label(prepared.error);
  }
  if (action_button("Chinese paste (Windows hex)", can_start, start_reason,
                    true)) {
    auto start = action(UiActionKind::start_windows_hex_paste);
    start.text = paste_ui.buffer.data();
    actions.add(std::move(start));
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel")) {
    paste_ui.buffer.fill('\0');
    paste_ui.error = TextPasteError::none;
    paste_ui.cancel_reason = PasteCancelReason::none;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Load host clipboard")) {
    char* clipboard = SDL_GetClipboardText();
    if (!clipboard) {
      paste_ui.error = TextPasteError::unsupported;
    } else {
      const auto bytes = std::strlen(clipboard);
      const auto mapped = map_windows_hex_paste(clipboard);
      if (ui.debug) {
        spdlog::debug(
            "windows hex clipboard loaded: bytes={} code_points={} rejected={}",
            bytes, mapped.normalized_characters, mapped.rejected.rejected());
      }
      if (bytes < paste_ui.buffer.size()) {
        std::snprintf(paste_ui.buffer.data(), paste_ui.buffer.size(), "%s",
                      clipboard);
        paste_ui.error = mapped.error;
        paste_ui.cancel_reason = PasteCancelReason::none;
      } else {
        paste_ui.error = TextPasteError::too_long;
      }
      SDL_free(clipboard);
    }
  }
}

const char* frame_reason(bool frame) {
  return frame ? nullptr : "需要可见的视频画面";
}

const char* region_reason(bool frame, bool region) {
  if (!frame) return "需要可见的视频画面";
  if (!region) return "先选择区域";
  return nullptr;
}

const char* recording_reason(bool frame, bool region_required, bool region,
                             RecordingState state) {
  if (!frame) return "需要可见的视频画面";
  if (region_required && !region) return "先选择区域";
  if (state == RecordingState::failed) return "先重置失败的录像";
  if (state != RecordingState::idle) return "正在录像";
  return nullptr;
}

void notice_failure(MediaUi& media, const std::string& error,
                    const char* fallback) {
  set_media_notice(media, error.empty() ? fallback : error, true);
}

void queue_screenshot(MediaUi& media, bool queued) {
  if (queued) {
    media.snapshot_queued = true;
    set_media_notice(media, "Screenshot queued.", false);
    ImGui::CloseCurrentPopup();
  } else {
    set_media_notice(media, "Could not queue screenshot.", true);
  }
}

void append_media_menu(UiState& ui, const SessionView& view,
                       UiActions& actions) {
  auto& media = ui.media;
  auto& recording = *ui.recording;
  const auto& status = view.recording;
  const bool frame = view.valid_visible_cpu_frame;
  const bool region = media.saved_region.has_value();
  const bool idle = status.state == RecordingState::idle;
  ImGui::TextDisabled("REGION");
  if (media.region_selecting) {
    if (media.region_confirm_requested ||
        media_menu_item(
            "Confirm region", media.region_ready,
            media.region_ready ? nullptr : "先在画面上拖动选择区域")) {
      (void)confirm_region_selection(media, view.renderer_width,
                                     view.renderer_height);
    }
    if (ImGui::MenuItem("Cancel region selection"))
      cancel_region_selection(media, "menu");
  } else if (!media.scroll_active) {
    if (media_menu_item(region ? "Change region" : "Select region", frame,
                        frame_reason(frame))) {
      begin_region_selection(media);
      ImGui::CloseCurrentPopup();
    }
    if (media_menu_item("Clear region", region,
                        region ? nullptr : "先选择区域"))
      clear_saved_region(media);
  } else
    ImGui::TextDisabled("Region locked while scrolling");
  ImGui::Separator();
  ImGui::TextDisabled("SCREENSHOTS");
  if (media_menu_item("Screenshot: Full screen", frame, frame_reason(frame)))
    queue_screenshot(media, recording.snapshot(*view.frame));
  if (media_menu_item("Screenshot: Region", frame && region,
                      region_reason(frame, region))) {
    queue_screenshot(media,
                     recording.snapshot(*view.frame, media.saved_region));
  }
  ImGui::Separator();
  ImGui::TextDisabled("RECORDING");
  if (idle) {
    if (media_menu_item("Recording: Full screen", frame,
                        recording_reason(frame, false, region, status.state))) {
      const auto* picture = view.frame->frame.get();
      const bool started = recording.start(
          *view.frame, FrameCrop{0, 0, static_cast<unsigned>(picture->width),
                                 static_cast<unsigned>(picture->height)});
      if (started)
        set_media_notice(media, "Recording started.", false);
      else
        notice_failure(media, recording.status().error,
                       "A recording is already active.");
      ImGui::CloseCurrentPopup();
    }
    if (media_menu_item("Recording: Region", frame && region,
                        recording_reason(frame, true, region, status.state))) {
      const bool started = recording.start(*view.frame, media.saved_region);
      if (started)
        set_media_notice(media, "Recording started.", false);
      else
        notice_failure(media, recording.status().error,
                       "A recording is already active.");
      ImGui::CloseCurrentPopup();
    }
  } else {
    if (status.state == RecordingState::recording) {
      if (ImGui::MenuItem("Pause recording")) (void)recording.pause();
    } else if (status.state == RecordingState::paused) {
      if (ImGui::MenuItem("Resume recording")) (void)recording.resume();
    }
    const bool stoppable = status.state == RecordingState::recording ||
                           status.state == RecordingState::paused ||
                           status.state == RecordingState::failed;
    const char* stop_reason = nullptr;
    if (!stoppable) {
      stop_reason = status.state == RecordingState::idle ? "没有正在进行的录像"
                                                         : "录像正在切换";
    }
    if (media_menu_item(status.state == RecordingState::failed
                            ? "Reset failed recording"
                            : "Stop recording",
                        stoppable, stop_reason))
      (void)recording.stop();
  }
  ImGui::Separator();
  ImGui::TextDisabled("SCROLLING SCREENSHOT");
  const auto now = std::chrono::steady_clock::now();
  const bool decoded_fresh = decoded_video_fresh(view.snapshot, now);
  const char* scroll_reason = region_reason(frame, region);
  if (media.region_selecting)
    scroll_reason = "Confirm or cancel the region first.";
  if (scroll_reason == nullptr && !decoded_fresh)
    scroll_reason = "等待有效解码画面";
  if (!media.scroll_active &&
      media_menu_item("Start scrolling screenshot", scroll_reason == nullptr,
                      scroll_reason)) {
    const bool wheel_mode = control_ready_for_wheel_scroll(
        view.snapshot, ui.connection.capture_only);
    const ScrollCaptureMode mode = wheel_mode ? ScrollCaptureMode::wheel_guided
                                              : ScrollCaptureMode::passive;
    const FrameCrop scroll_crop = media.saved_region.value_or(FrameCrop{});
    if (recording.start_scroll(*view.frame, scroll_crop, mode)) {
      clear_scroll_ui(media);
      media.scroll_active = true;
      media.scroll_passive = !wheel_mode;
      if (wheel_mode) {
        actions.add(action(UiActionKind::activate_control));
        set_media_notice(media, "Scrolling capture started.", false);
      } else {
        set_media_notice(
            media,
            "Passive scrolling started. Scroll downward inside the selected "
            "content region, then click Finish.",
            false);
      }
      ImGui::CloseCurrentPopup();
    } else {
      const auto scroll = recording.status();
      const std::string busy = std::string("Scrolling capture is ") +
                               scroll_state_name(scroll.scroll_state);
      notice_failure(media,
                     scroll.scroll_state == ScrollCaptureState::idle
                         ? scroll.scroll_error
                         : busy,
                     "Could not start scrolling capture.");
    }
  }
  if (media.scroll_active && ImGui::MenuItem("Finish scrolling screenshot")) {
    if (recording.finish_scroll())
      clear_scroll_ui(media);
    else
      notice_failure(media,
                     std::string("Scrolling capture is ") +
                         scroll_state_name(recording.status().scroll_state),
                     "Scrolling capture is not ready to finish.");
  }
  if (media.scroll_active && ImGui::MenuItem("Cancel scrolling screenshot")) {
    recording.cancel_scroll("menu");
    clear_scroll_ui(media);
    ImGui::CloseCurrentPopup();
  }
}

std::string mode_label(const CaptureMode& mode) {
  if (mode.frame_rate.denominator <= 0) return mode_text(mode);
  const double fps = static_cast<double>(mode.frame_rate.numerator) /
                     mode.frame_rate.denominator;
  char label[96];
  std::snprintf(label, sizeof(label), "%u x %u   ·   %.2f fps   ·   %s",
                mode.width, mode.height, fps, mode.device_format_name.c_str());
  return label;
}

void mode_choices(const std::vector<CaptureMode>& modes, int& selected) {
  for (int i = 0; i < static_cast<int>(modes.size()); ++i) {
    const auto& mode = modes[static_cast<std::size_t>(i)];
    ImGui::PushID(i);
    if (ImGui::Selectable(mode_label(mode).c_str(), i == selected))
      selected = i;
    if (i == selected) ImGui::SetItemDefaultFocus();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s", mode_text(mode).c_str());
    ImGui::PopID();
  }
}

void section(const char* label) {
  ImGui::PushStyleColor(ImGuiCol_Text, theme::rgba(theme::highlight));
  ImGui::SeparatorText(label);
  ImGui::PopStyleColor();
}

void field(const char* label) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("%s", label);
  if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 30.F)
    ImGui::SameLine(ImGui::GetStyle().WindowPadding.x +
                    ImGui::GetFontSize() * 10.F);
  ImGui::SetNextItemWidth(-1.F);
}

void hint(const char* message, theme::Rgb color = theme::text_muted) {
  ImGui::PushStyleColor(ImGuiCol_Text, theme::rgba(color));
  ImGui::TextWrapped("%s", message);
  ImGui::PopStyleColor();
}

void port_field(const char* label, int& port) {
  field(label);
  ImGui::PushID(label);
  ImGui::InputInt("##port", &port, 0, 0);
  ImGui::PopID();
  show_port_error(port, label);
}

void append_share(UiState& ui, const SessionView& view, UiActions& actions) {
  auto& form = ui.connection;
  auto& share = ui.share;
  const bool loopback = std::strncmp(share.bind_address, "127.", 4) == 0;
  section("Share this machine");
  if (!share.error.empty()) hint(share.error.c_str(), theme::error);
  if (share.phase == SharePhase::idle) {
    const bool have_capture =
        form.video_source == VideoSource::local && form.selected_device >= 0 &&
        form.selected_device < static_cast<int>(form.devices.size()) &&
        form.selected_mode >= 0 &&
        form.selected_mode < static_cast<int>(form.modes.size());
    const bool have_serial =
        form.control_target == ControlTarget::local_serial &&
        form.selected_port >= 0 &&
        form.selected_port < static_cast<int>(form.ports.size());
    if (have_capture || have_serial)
      hint(
          have_capture
              ? (have_serial
                     ? "Remote clients can request video, control, or both."
                     : "Video only. Remote keyboard and mouse are unavailable.")
              : "Control only. The client must supply its own video.");
    if (have_capture) {
      const auto& mode =
          form.modes[static_cast<std::size_t>(form.selected_mode)];
      const bool mjpeg = relay::supports_mode(mode, VideoCodec::mjpeg,
                                              relay::ModeSelection::advertised);
      const bool raw = relay::supports_mode(mode, VideoCodec::h264,
                                            relay::ModeSelection::advertised);
      field("Video");
      ImGui::TextWrapped("%s", mode_label(mode).c_str());
      if (!raw && !mjpeg) {
        hint("No compatible encoding. Select another mode in Connect.",
             theme::warn);
        return;
      }
      if (mjpeg)
        share.encoding = 0;
      else if (share.encoding == 0)
        share.encoding = 1;
      field("Encoding");
      if (ImGui::BeginCombo("##encoding", kShareEncodings[share.encoding])) {
        for (int i = 0; i < static_cast<int>(std::size(kShareEncodings)); ++i) {
          if ((i == 0 && !mjpeg) || (i != 0 && !raw)) continue;
          if (ImGui::Selectable(kShareEncodings[i], i == share.encoding))
            share.encoding = i;
        }
        ImGui::EndCombo();
      }
    }
    if (have_serial) {
      field("Control");
      ImGui::TextWrapped(
          "%s", form.ports[static_cast<std::size_t>(form.selected_port)]
                    .name.c_str());
    }
    if (!have_capture && !have_serial) {
      hint("Choose a local capture device or serial port in Connect.");
      if (ImGui::Button("Choose devices")) form.page = ConnectionPage::connect;
      return;
    }
    section("Network");
    field("Bind address");
    ImGui::InputTextWithHint("##bind", "Local IPv4 address", share.bind_address,
                             sizeof(share.bind_address));
    port_field("Control port", share.control_port);
    if (have_capture) port_field("Video port", share.video_port);
    const bool ports_ok = relay_port_ok(share.control_port) &&
                          (!have_capture || relay_port_ok(share.video_port));
    const bool source_pending = form.draft_video != form.video_source ||
                                form.draft_control != form.control_target;
    const char* reason =
        view.captured   ? "Release input before sharing."
        : view.retiring ? "Stopping previous session..."
        : view.relay_video_open || view.relay_control_open
            ? "Disconnect the relay first."
        : source_pending ? "Apply the connection changes first."
        : have_capture && share.control_port == share.video_port
            ? "Use different video and control ports."
        : share.bind_address[0] == '\0' ? "Enter a bind address."
        : !ports_ok                     ? "Enter a port from 1 to 65535."
                                        : nullptr;
    if (reason)
      hint(reason, theme::warn);
    else if (std::strncmp(share.bind_address, "127.", 4) == 0)
      hint(
          "Local only. Enter this computer's LAN address to allow "
          "remote connections.",
          theme::warn);
    else if (std::strcmp(share.bind_address, "0.0.0.0") == 0)
      hint("All network interfaces will accept connections.", theme::warn);
    else
      hint("Remote clients connect to the bind address and control port.");
    if (action_button("Start sharing", reason == nullptr, reason, true))
      actions.add(action(UiActionKind::start_share));
  } else {
    if (share.phase == SharePhase::running) {
      ImGui::TextColored(theme::rgba(loopback ? theme::warn : theme::ok),
                         "%s   %s:%d", loopback ? "Local only" : "Sharing",
                         share.bind_address, share.control_port);
      if (std::strcmp(share.bind_address, "0.0.0.0") == 0)
        hint("All interfaces. Connect using this computer's LAN address.",
             theme::warn);
      if (loopback)
        hint("Stop sharing and change the bind address to allow remote access.",
             theme::warn);
      if (ImGui::Button("Stop sharing"))
        actions.add(action(UiActionKind::stop_share));
      section("Live status");
      ImGui::TextWrapped("%s", share.status.c_str());
    } else if (share.phase == SharePhase::starting) {
      ImGui::TextUnformatted("Starting...");
      if (ImGui::Button("Cancel"))
        actions.add(action(UiActionKind::stop_share));
    } else {
      ImGui::TextUnformatted("Stopping...");
    }
  }
  hint("No authentication or encryption. Use a trusted LAN only.");
}

void connection_sources(UiState& ui, const SessionView& view,
                        UiActions& actions) {
  auto& form = ui.connection;
  auto& config = *ui.config;
  const bool source_pending = form.draft_video != form.video_source ||
                              form.draft_control != form.control_target;
  const VideoSource shown_video = form.draft_video;
  const ControlTarget shown_control = form.draft_control;

  if (view.retiring) ImGui::TextUnformatted("Stopping previous session...");
  ImGui::BeginDisabled(view.retiring);
  section("Sources");
  field("Video source");
  if (ImGui::RadioButton("Local device", shown_video == VideoSource::local))
    form.draft_video = VideoSource::local;
  ImGui::SameLine();
  if (ImGui::RadioButton("Relay##video", shown_video == VideoSource::relay))
    form.draft_video = VideoSource::relay;
  field("Control target");
  if (ImGui::RadioButton("Local serial",
                         shown_control == ControlTarget::local_serial))
    form.draft_control = ControlTarget::local_serial;
  ImGui::SameLine();
  if (ImGui::RadioButton("Relay##control",
                         shown_control == ControlTarget::relay))
    form.draft_control = ControlTarget::relay;
  ImGui::SameLine();
  if (ImGui::RadioButton("None", shown_control == ControlTarget::none))
    form.draft_control = ControlTarget::none;
  ImGui::SetItemTooltip(
      "Video and recording only; no serial "
      "keyboard, mouse or keep-alive.");
  const bool remote = shown_video == VideoSource::relay ||
                      shown_control == ControlTarget::relay;
  if (source_pending && !remote) {
    if (action_button("Apply sources", !view.retiring,
                      "Stopping previous session...", true)) {
      form.video_source = shown_video;
      form.control_target = shown_control;
      note_rebuild_ui(form);
      actions.add(action(UiActionKind::rebuild_local));
    }
    hint("Applying changes disconnects the current session.");
  }
  if (remote) section("Remote relay");
  const bool both = shown_video == VideoSource::relay &&
                    shown_control == ControlTarget::relay;
  if (both)
    ImGui::Checkbox("Use one relay for video and control", &form.same_relay);
  const bool linked = both && form.same_relay;
  if (shown_video == VideoSource::relay) {
    field(linked ? "Relay host" : "Video host");
    ImGui::InputTextWithHint("##video_host", "IPv4 address", form.video_host,
                             sizeof(form.video_host));
    port_field(linked ? "Control port" : "Video control port",
               form.video_control_port);
    port_field("Video port", form.video_port);
    field("Decode");
    if (ImGui::BeginCombo("##decode",
                          decoder_backend_label(config.decoder_backend))) {
      for (const auto backend : decoder_backends()) {
        if (ImGui::Selectable(decoder_backend_label(backend),
                              config.decoder_backend == backend))
          config.decoder_backend = backend;
      }
      ImGui::EndCombo();
    }
  }
  if (shown_control == ControlTarget::relay && !linked) {
    field("Control host");
    ImGui::InputTextWithHint("##control_host", "IPv4 address",
                             form.control_host, sizeof(form.control_host));
    port_field("Control port", form.control_relay_port);
  }
  if (remote) {
    const bool video_ports_ok = shown_video != VideoSource::relay ||
                                (relay_port_ok(form.video_control_port) &&
                                 relay_port_ok(form.video_port));
    const bool control_port_ok = linked ||
                                 shown_control != ControlTarget::relay ||
                                 relay_port_ok(form.control_relay_port);
    const bool missing =
        (shown_video == VideoSource::relay && !form.video_host[0]) ||
        (shown_control == ControlTarget::relay && !linked &&
         !form.control_host[0]);
    const char* reason = view.retiring ? "Stopping previous session..."
                         : missing     ? "Enter the relay host address."
                         : !video_ports_ok || !control_port_ok
                             ? "Enter a port from 1 to 65535."
                         : shown_video == VideoSource::relay &&
                                 form.video_control_port == form.video_port
                             ? "Use different video and control ports."
                             : nullptr;
    const bool relay_open = view.relay_video_open || view.relay_control_open;
    if (reason)
      hint(reason, theme::warn);
    else if (source_pending &&
             (relay_open || view.video.ready || view.control.ready))
      hint("Connecting will replace the current session.");
    if (action_button(relay_open ? "Reconnect" : "Connect relay", !reason,
                      reason, true)) {
      if (linked) {
        std::snprintf(form.control_host, sizeof(form.control_host), "%s",
                      form.video_host);
        form.control_relay_port = form.video_control_port;
      }
      form.video_source = shown_video;
      form.control_target = shown_control;
      actions.add(action(UiActionKind::connect_relay));
    }
    if (relay_open) {
      ImGui::SameLine();
      if (ImGui::Button("Disconnect relay"))
        actions.add(action(UiActionKind::disconnect_relay));
    }
    if (view.video.error == "UDP session expired" ||
        view.control.error == "UDP session expired")
      hint(
          "Check that Share is running on the remote LAN address and both "
          "control ports match.",
          theme::warn);
  }
  ImGui::EndDisabled();
  if (shown_video == VideoSource::local ||
      shown_control == ControlTarget::local_serial) {
    section("Local devices");
    if (ImGui::BeginTable("connections", 2,
                          ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("setting", ImGuiTableColumnFlags_WidthFixed,
                              ImGui::GetFontSize() * 9.F);
      ImGui::TableSetupColumn("choice", ImGuiTableColumnFlags_WidthStretch,
                              1.F);
      if (shown_video == VideoSource::local) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Capture device");
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-1.F);
        if (ImGui::BeginCombo("##capture_device",
                              form.selected_device >= 0 &&
                                      form.selected_device <
                                          static_cast<int>(form.devices.size())
                                  ? form.devices[static_cast<std::size_t>(
                                                     form.selected_device)]
                                        .display_name.c_str()
                                  : "Select device")) {
          for (int i = 0; i < static_cast<int>(form.devices.size()); ++i) {
            if (ImGui::Selectable(form.devices[static_cast<std::size_t>(i)]
                                      .display_name.c_str(),
                                  i == form.selected_device)) {
              form.selected_device = i;
              form.modes.clear();
              form.selected_mode = -1;
              auto enumerate = action(UiActionKind::enumerate_modes);
              enumerate.text =
                  form.devices[static_cast<std::size_t>(i)].stable_id;
              actions.add(std::move(enumerate));
            }
          }
          ImGui::EndCombo();
        }
      }
      if (shown_video == VideoSource::local) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Capture mode");
        ImGui::TableSetColumnIndex(1);
        const std::string mode_preview =
            form.selected_mode >= 0 &&
                    form.selected_mode < static_cast<int>(form.modes.size())
                ? mode_label(
                      form.modes[static_cast<std::size_t>(form.selected_mode)])
                : std::string("Select mode");
        ImGui::SetNextItemWidth(-1.F);
        if (ImGui::BeginCombo("##capture_mode", mode_preview.c_str())) {
          mode_choices(form.modes, form.selected_mode);
          ImGui::EndCombo();
        }
      }
      if (shown_control == ControlTarget::local_serial) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Serial port");
        ImGui::TableSetColumnIndex(1);
        const char* port_preview = "Select port";
        if (form.selected_port >= 0 &&
            form.selected_port < static_cast<int>(form.ports.size()))
          port_preview =
              form.ports[static_cast<std::size_t>(form.selected_port)]
                  .name.c_str();
        ImGui::SetNextItemWidth(-1.F);
        if (ImGui::BeginCombo("##serial_port", port_preview)) {
          for (int i = 0; i < static_cast<int>(form.ports.size()); ++i) {
            const auto& port = form.ports[static_cast<std::size_t>(i)];
            const std::string label =
                port.description.empty()
                    ? port.name
                    : port.name + " (" + port.description + ")";
            if (ImGui::Selectable(label.c_str(), i == form.selected_port))
              form.selected_port = i;
          }
          ImGui::EndCombo();
        }
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Baud rate");
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-1.F);
        baud_combo(config.serial_baud_rate);
      }
      ImGui::EndTable();
    }
    const bool preview_ready =
        !source_pending && !view.retiring && form.selected_device >= 0 &&
        form.selected_device < static_cast<int>(form.devices.size()) &&
        form.selected_mode >= 0 &&
        form.selected_mode < static_cast<int>(form.modes.size());
    const char* preview_reason =
        source_pending  ? "Apply the video source and control target first."
        : view.retiring ? "Stopping previous session..."
                        : "Select a capture device and mode.";
    if (shown_video == VideoSource::local &&
        action_button("Start preview", preview_ready, preview_reason, true)) {
      const auto& device =
          form.devices[static_cast<std::size_t>(form.selected_device)];
      if (form.screen2_open && device.stable_id == form.second_device_id) {
        set_media_notice(ui.media, "That device is in use by screen 2.", true);
      } else {
        form.close_connections_when_ready = true;
        form.primary_device_id = device.stable_id;
        actions.add(action(UiActionKind::start_preview));
      }
    }
    if (shown_control == ControlTarget::local_serial) {
      if (shown_video == VideoSource::local &&
          ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 29.F)
        ImGui::SameLine();
      const bool port_ready =
          !source_pending && form.selected_port >= 0 &&
          form.selected_port < static_cast<int>(form.ports.size());
      const char* serial_reason =
          source_pending ? "Apply the video source and control target first."
                         : "Select a serial port.";
      if (action_button("Connect serial", port_ready, serial_reason, true)) {
        form.close_connections_when_ready = true;
        actions.add(action(UiActionKind::connect_serial));
      }
      if (view.snapshot.control.state != ControlConnectionState::disconnected) {
        ImGui::SameLine();
        if (ImGui::Button("Disconnect serial"))
          actions.add(action(UiActionKind::disconnect_serial));
      }
      ImGui::Checkbox("Connect serial on startup", &config.auto_connect_serial);
    }
    if (shown_video == VideoSource::local &&
        ImGui::CollapsingHeader("Second screen")) {
      hint("Screen 2 uses relative mouse mode.");
      if (!form.screen2_open) {
        if (ImGui::BeginCombo("Screen 2 device",
                              form.selected_device2 >= 0 &&
                                      form.selected_device2 <
                                          static_cast<int>(form.devices.size())
                                  ? form.devices[static_cast<std::size_t>(
                                                     form.selected_device2)]
                                        .display_name.c_str()
                                  : "Select device")) {
          for (int i = 0; i < static_cast<int>(form.devices.size()); ++i) {
            if (form.devices[static_cast<std::size_t>(i)].stable_id ==
                form.primary_device_id)
              continue;
            if (ImGui::Selectable(form.devices[static_cast<std::size_t>(i)]
                                      .display_name.c_str(),
                                  i == form.selected_device2)) {
              form.selected_device2 = i;
              form.modes2.clear();
              form.selected_mode2 = -1;
              auto enumerate = action(UiActionKind::enumerate_screen2_modes);
              enumerate.text =
                  form.devices[static_cast<std::size_t>(i)].stable_id;
              actions.add(std::move(enumerate));
            }
          }
          ImGui::EndCombo();
        }
        if (ImGui::BeginCombo(
                "Screen 2 mode",
                form.selected_mode2 >= 0 &&
                        form.selected_mode2 <
                            static_cast<int>(form.modes2.size())
                    ? mode_label(form.modes2[static_cast<std::size_t>(
                                     form.selected_mode2)])
                          .c_str()
                    : "Select mode")) {
          mode_choices(form.modes2, form.selected_mode2);
          ImGui::EndCombo();
        }
        const bool screen2_ready =
            !source_pending && !view.retiring && form.selected_device2 >= 0 &&
            form.selected_device2 < static_cast<int>(form.devices.size()) &&
            form.selected_mode2 >= 0 &&
            form.selected_mode2 < static_cast<int>(form.modes2.size());
        const char* screen2_reason =
            source_pending  ? "Apply the video source and control target first."
            : view.retiring ? "Stopping previous session..."
                            : "Select a screen 2 device and mode.";
        if (action_button("Open screen 2", screen2_ready, screen2_reason,
                          true)) {
          if (form.devices[static_cast<std::size_t>(form.selected_device2)]
                  .stable_id == form.primary_device_id) {
            set_media_notice(ui.media,
                             "Screen 2 must use a different capture device.",
                             true);
          } else {
            actions.add(action(UiActionKind::open_screen2));
          }
        }
      } else if (ImGui::Button("Close screen 2")) {
        actions.add(action(UiActionKind::close_screen2));
      }
    }
  }
}

void connection_input(UiState& ui, UiActions& actions) {
  auto& config = *ui.config;
  section("Mouse mode");
  if (ImGui::RadioButton("Absolute",
                         config.mouse_mode == MouseMode::absolute)) {
    config.mouse_mode = MouseMode::absolute;
    auto mode = action(UiActionKind::set_mouse_mode);
    mode.mouse = config.mouse_mode;
    actions.add(std::move(mode));
  }
  ImGui::SameLine();
  if (ImGui::RadioButton("Relative",
                         config.mouse_mode == MouseMode::relative)) {
    config.mouse_mode = MouseMode::relative;
    auto mode = action(UiActionKind::set_mouse_mode);
    mode.mouse = config.mouse_mode;
    actions.add(std::move(mode));
  }
  ImGui::BeginDisabled(config.mouse_mode != MouseMode::relative);
  field("Sensitivity");
  float sensitivity = static_cast<float>(config.sensitivity);
  if (ImGui::SliderFloat("##sensitivity", &sensitivity, 0.1F, 4.F, "%.2fx")) {
    config.sensitivity = sensitivity;
    auto gain = action(UiActionKind::set_relative_gain);
    gain.gain = config.sensitivity;
    actions.add(std::move(gain));
  }
  ImGui::EndDisabled();
  section("Release keyboard and mouse");
  ImGui::SetNextItemWidth(-1.F);
  const auto previous_host = config.host_scancode;
#if defined(__APPLE__)
  const char* host_names[] = {"Host: Right Command", "Host: Right Control"};
  int host = config.host_scancode == 228 ? 1 : 0;
  if (ImGui::Combo("##host", &host, host_names, 2))
    config.host_scancode = host == 0 ? 231 : 228;
#else
  const char* host_names[] = {"Host: Right Control", "Host: Right GUI"};
  int host = config.host_scancode == 231 ? 1 : 0;
  if (ImGui::Combo("##host", &host, host_names, 2))
    config.host_scancode = host == 0 ? 228 : 231;
#endif
  if (config.host_scancode != previous_host) {
    auto host_key = action(UiActionKind::set_host_key);
    host_key.usage = config.host_scancode;
    actions.add(std::move(host_key));
  }
  hint("Press the Host key to return control to this computer.");
}

void append_connections(UiState& ui, const SessionView& view,
                        UiActions& actions) {
  auto& form = ui.connection;
  if (!form.open_connections) return;
  const auto* viewport = ImGui::GetMainViewport();
  const float em = ImGui::GetFontSize();
  const float top = ImGui::GetFrameHeight() + 8.F;
  const float width =
      std::min(47.F * em, std::max(1.F, viewport->Size.x - 16.F));
  ImGui::SetNextWindowPos({viewport->Pos.x + 8.F, viewport->Pos.y + top});
  ImGui::SetNextWindowSize({width, 0.F});
  ImGui::SetNextWindowSizeConstraints(
      {width, 0.F},
      {width, std::max(1.F, viewport->Size.y - top - ImGui::GetFrameHeight())});
  ImGui::PushStyleVar(ImGuiStyleVar_SeparatorTextBorderSize, 1.F);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {em, em});
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                      {std::round(.8F * em), std::round(.5F * em)});
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      {std::round(.6F * em), std::round(.6F * em)});
  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,
                      {std::round(.25F * em), std::round(.24F * em)});
  const bool visible = ImGui::Begin(
      "Connections", &form.open_connections,
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
  if (!visible) {
    ImGui::End();
    ImGui::PopStyleVar(5);
    return;
  }
  record_local_region(ui);
  const bool sharing = ui.share.phase != SharePhase::idle;
  if (sharing) form.page = ConnectionPage::share;
  if (form.close_connections_when_ready && !sharing &&
      links_ready(view.video, view.control,
                  form.control_target != ControlTarget::none)) {
    form.open_connections = false;
    form.close_connections_when_ready = false;
  }
  const float part =
      (ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) /
      3;
  auto page = [&](ConnectionPage id, const char* title) {
    const bool selected = form.page == id;
    if (selected) theme::push_primary_button();
    if (ImGui::Button(title,
                      {part, std::round(ImGui::GetFrameHeight() * 1.15F)})) {
      form.page = id;
      form.close_connections_when_ready = false;
      ImGui::SetScrollY(0);
    }
    if (selected) theme::pop_primary_button();
  };
  ImGui::BeginDisabled(sharing);
  page(ConnectionPage::connect, "Connect");
  ImGui::EndDisabled();
  ImGui::SameLine();
  page(ConnectionPage::share, sharing ? "Sharing" : "Share");
  ImGui::SameLine();
  ImGui::BeginDisabled(sharing);
  page(ConnectionPage::input, "Input");
  ImGui::EndDisabled();
  ImGui::Spacing();
  ImGui::BeginDisabled(view.captured);
  if (form.page == ConnectionPage::share)
    append_share(ui, view, actions);
  else if (form.page == ConnectionPage::input)
    connection_input(ui, actions);
  else {
    auto status = [em](const char* name, const LinkStatus& link) {
      const auto color = link.ready            ? theme::ok
                         : !link.error.empty() ? theme::error
                                               : theme::text_muted;
      const auto pos = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddCircleFilled(
          {pos.x + .35F * em, pos.y + .5F * em}, .28F * em,
          theme::packed(color));
      ImGui::Dummy({.7F * em, em});
      ImGui::SameLine();
      ImGui::TextDisabled("%s", name);
      ImGui::SameLine();
      ImGui::TextWrapped("%s", link_status_text(link).c_str());
    };
    status("Video", view.video);
    if (form.control_target != ControlTarget::none) {
      if (view.video.error.empty() && view.control.error.empty() &&
          width > 32 * em)
        ImGui::SameLine(width * .5F);
      status("Control", view.control);
    }
    connection_sources(ui, view, actions);
  }
  ImGui::EndDisabled();
  const auto window_pos = ImGui::GetWindowPos();
  const auto window_size = ImGui::GetWindowSize();
  form.panel_shown = true;
  form.panel_x = window_pos.x - viewport->Pos.x;
  form.panel_y = window_pos.y - viewport->Pos.y;
  form.panel_w = window_size.x;
  form.panel_h = window_size.y;
  ImGui::End();
  ImGui::PopStyleVar(5);
}

const char* host_key_name(std::uint16_t code) {
#if defined(__APPLE__)
  if (code == 231) return "Right Command";
  if (code == 228) return "Right Control";
#else
  if (code == 228) return "Right Control";
  if (code == 231) return "Right GUI";
#endif
  return "Host";
}

void queue_special(UiActions& actions, SpecialKeys keys) {
  auto special = action(UiActionKind::send_special);
  special.special = keys;
  actions.add(std::move(special));
}

void open_settings(UiState& ui, ConnectionPage page) {
  ui.tool = ToolPage::none;
  ui.overlay.diagnostics_open = false;
  ui.connection.page = page;
  ui.connection.open_connections = true;
  ui.connection.close_connections_when_ready = false;
}

void open_tool(UiState& ui, ToolPage page) {
  ui.tool = page;
  ui.overlay.diagnostics_open = false;
  ui.connection.open_connections = false;
  ui.connection.close_connections_when_ready = false;
}

const char* input_reason(const UiState& ui, const SessionView& view) {
  if (ui.share.phase != SharePhase::idle)
    return "Stop sharing to control this machine locally.";
  if (ui.connection.capture_only)
    return "Choose a control target in Connections.";
  if (view.snapshot.text_paste_active)
    return "Wait for typing to finish or cancel it.";
  if (!view.snapshot.video_fresh) return "Waiting for fresh video.";
  if (!control_ready_for_wheel_scroll(view.snapshot, false))
    return "Wait for control and USB to be ready.";
  return nullptr;
}

void append_command_menus(UiState& ui, const SessionView& view,
                          UiActions& actions, bool quick = false) {
  auto& config = *ui.config;
  const bool sharing = ui.share.phase != SharePhase::idle;
  if (quick) {
    ImGui::TextColored(theme::rgba(theme::highlight), "KVMux");
    ImGui::TextDisabled("Host key   %s", host_key_name(config.host_scancode));
    ImGui::Separator();
    if (ImGui::MenuItem(sharing ? "Sharing status" : "Connections..."))
      open_settings(ui,
                    sharing ? ConnectionPage::share : ConnectionPage::connect);
    if (!sharing && ImGui::MenuItem("Share this machine..."))
      open_settings(ui, ConnectionPage::share);
    if (media_menu_item("Screenshot: Full screen", view.valid_visible_cpu_frame,
                        frame_reason(view.valid_visible_cpu_frame)))
      queue_screenshot(ui.media, ui.recording->snapshot(*view.frame));
    ImGui::Separator();
  } else if (ImGui::BeginMenu("连接")) {
    if (ImGui::MenuItem("Connections...", nullptr, false, !sharing))
      open_settings(ui, ConnectionPage::connect);
    if (ImGui::MenuItem(sharing ? "Sharing status" : "Share this machine..."))
      open_settings(ui, ConnectionPage::share);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("显示")) {
    ImGui::MenuItem("VSync", nullptr, &config.vsync);
    if (ImGui::BeginMenu("Color")) {
      const std::pair<const char*, ColorOverride> colors[] = {
          {"Automatic", ColorOverride::automatic},
          {"BT.601 limited", ColorOverride::bt601_limited},
          {"BT.601 full", ColorOverride::bt601_full},
          {"BT.709 limited", ColorOverride::bt709_limited},
          {"BT.709 full", ColorOverride::bt709_full},
      };
      for (const auto& [label, value] : colors) {
        if (ImGui::MenuItem(label, nullptr, config.color_override == value))
          config.color_override = value;
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Target aspect")) {
      const bool preview = view.snapshot.input_state == InputState::preview;
      ImGui::BeginDisabled(!preview);
      const std::pair<const char*, TargetAspect> aspects[] = {
          {"Full frame", TargetAspect::full_frame},
          {"16:9", TargetAspect::ratio_16_9},
          {"16:10", TargetAspect::ratio_16_10},
          {"4:3", TargetAspect::ratio_4_3},
      };
      for (const auto& [label, value] : aspects) {
        if (ImGui::MenuItem(label, nullptr, config.target_aspect == value))
          config.target_aspect = value;
        if (!preview &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
          ImGui::SetTooltip("%s", "先回到预览再改目标比例");
      }
      ImGui::EndDisabled();
      ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ui.overlay.fullscreen ? "Exit fullscreen"
                                              : "Fullscreen")) {
      ui.overlay.fullscreen = !ui.overlay.fullscreen;
      SDL_SetWindowFullscreen(ui.window, ui.overlay.fullscreen);
    }
    ImGui::MenuItem("Status overlay", nullptr, &ui.overlay.show_status);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("输入")) {
    if (ImGui::MenuItem("Keyboard and mouse...", nullptr, false, !sharing))
      open_settings(ui, ConnectionPage::input);
    const bool control = !sharing && !ui.connection.capture_only;
    if (ImGui::MenuItem("Keep target awake", nullptr, &config.keep_alive,
                        control))
      actions.add(action(UiActionKind::set_keep_alive));
    ImGui::Separator();
    ImGui::TextDisabled("SIMULATED TYPING");
    const char* reason = sharing ? "Stop sharing first."
                         : ui.connection.capture_only
                             ? "Choose a control target first."
                             : nullptr;
    if (media_menu_item("Type ASCII...", !reason, reason)) ui.paste.open = true;
    if (!reason && (view.relay_control_open ||
                    ui.connection.control_target == ControlTarget::relay))
      reason = "Windows hex typing requires a local serial connection.";
    if (media_menu_item("Chinese paste (Windows hex)...", !reason, reason))
      ui.paste.hex_open = true;
    ImGui::Separator();
    ImGui::TextDisabled("SEND TO TARGET");
    const auto* blocked = input_reason(ui, view);
    if (media_menu_item("Send Ctrl+Alt+Del", !blocked, blocked))
      queue_special(actions, SpecialKeys::control_alt_delete);
    if (media_menu_item("Send Alt+Tab", !blocked, blocked))
      queue_special(actions, SpecialKeys::alt_tab);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("媒体")) {
    append_media_menu(ui, view, actions);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("工具")) {
    if (ImGui::MenuItem("连接检查   Doctor..."))
      open_tool(ui, ToolPage::doctor);
    if (ImGui::MenuItem("实时诊断   Diagnostics", nullptr,
                        &ui.overlay.diagnostics_open)) {
      ui.tool = ToolPage::none;
      ui.connection.open_connections = false;
    }
    ImGui::Separator();
    if (ImGui::MenuItem(ui.benchmark.worker.valid()
                            ? "性能测试   Benchmark (running)..."
                            : "性能测试   Benchmark..."))
      open_tool(ui, ToolPage::benchmark);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("帮助")) {
    if (ImGui::MenuItem("快速上手   Quick guide..."))
      open_tool(ui, ToolPage::guide);
    if (ImGui::MenuItem("关于   About KVMux..."))
      open_tool(ui, ToolPage::about);
    ImGui::EndMenu();
  }
}

}  // namespace

void sync_media_feedback(UiState& ui, const RecordingStatus& media_status) {
  auto& media = ui.media;
  if (media_status.last_recording_path != media.displayed_recording_path) {
    media.displayed_recording_path = media_status.last_recording_path;
    if (!media.displayed_recording_path.empty())
      set_media_notice(media,
                       "Recording saved: " +
                           media.displayed_recording_path.filename().string(),
                       false);
  }
  if (media_status.error != media.displayed_recording_error) {
    media.displayed_recording_error = media_status.error;
    if (!media_status.error.empty())
      set_media_notice(media, media_status.error, true);
  }
  if (media_status.snapshot_error != media.displayed_snapshot_error) {
    media.displayed_snapshot_error = media_status.snapshot_error;
    if (!media.displayed_snapshot_error.empty()) {
      media.snapshot_queued = false;
      set_media_notice(
          media, "Screenshot error: " + media.displayed_snapshot_error, true);
    }
  }
  if (media_status.last_snapshot_path != media.displayed_snapshot_path) {
    media.displayed_snapshot_path = media_status.last_snapshot_path;
    if (!media.displayed_snapshot_path.empty()) {
      media.snapshot_queued = false;
      if (media_status.snapshot_error.empty())
        set_media_notice(media,
                         "Screenshot saved: " +
                             media.displayed_snapshot_path.filename().string(),
                         false);
    }
  }
  if (media_status.scroll_error != media.displayed_scroll_error) {
    media.displayed_scroll_error = media_status.scroll_error;
    if (!media.displayed_scroll_error.empty()) {
      set_media_notice(
          media, "Scrolling screenshot error: " + media.displayed_scroll_error,
          true);
      clear_scroll_ui(media);
      ui.recording->cancel_scroll("error");
    }
  }
  if (media_status.last_scroll_path != media.displayed_scroll_path) {
    media.displayed_scroll_path = media_status.last_scroll_path;
    if (!media.displayed_scroll_path.empty()) {
      if (media_status.scroll_error.empty())
        set_media_notice(media,
                         "Scrolling screenshot saved: " +
                             media.displayed_scroll_path.filename().string(),
                         false);
      clear_scroll_ui(media);
    }
  }
}

void sync_paste_feedback(UiState& ui, const TextPasteSnapshot& paste) {
  if (paste.active) {
    ui.paste.seen_active = true;
  } else if (ui.paste.seen_active) {
    ui.paste.seen_active = false;
    ui.paste.error = paste.error;
    ui.paste.cancel_reason = paste.cancel_reason;
  }
}

void log_debug_session(UiState& ui, const SessionView& view,
                       const TextPasteSnapshot& paste) {
  const char* paste_status = debug_text_paste_error(paste.error);
  if (view.snapshot.text_paste_active) {
    paste_status = "active";
    ui.paste.was_active = true;
  } else if (ui.paste.was_active) {
    paste_status = ui.paste.cancelled                    ? "cancelled"
                   : paste.error != TextPasteError::none ? "failed"
                                                         : "scheduled";
    ui.paste.was_active = false;
    ui.paste.cancelled = false;
  }
  const char* const snapshot_status =
      !view.recording.snapshot_error.empty()       ? "failed"
      : ui.media.snapshot_queued                   ? "queued"
      : !view.recording.last_snapshot_path.empty() ? "saved"
                                                   : "idle";
  const auto error_text = [](const LinkStatus& link) {
    return link.error.empty() ? std::string("none") : link.error;
  };
  const auto status =
      std::string("capture=") + view.video.state +
      " video-shown=" + link_status_text(view.video) +
      " video-error=" + error_text(view.video) +
      " control=" + view.control.state +
      " control-shown=" + link_status_text(view.control) +
      " control-error=" + error_text(view.control) +
      " input=" + input_state_label(view.snapshot.input_state) +
      " paste=" + paste_status +
      " paste-engine=" + (paste.windows_hex ? "windows-hex" : "ascii") +
      " paste-reason=" + paste_cancel_reason_name(paste.cancel_reason) +
      " paste-bytes=" + std::to_string(paste.source_bytes) +
      " paste-chars=" + std::to_string(paste.normalized_characters) +
      " paste-scheduled=" + std::to_string(paste.scheduled_gestures) + "/" +
      std::to_string(paste.planned_gestures) + " media=snapshot-" +
      snapshot_status +
      " recording=" + debug_recording_state(view.recording.state) +
      " scroll=" + scroll_state_name(view.recording.scroll_state) +
      " scroll-mode=" + scroll_mode_name(view.recording.scroll_mode) +
      " session-error=" +
      (view.snapshot.session_error.empty() ? "none" : "present");
  if (status != ui.last_debug_status) {
    spdlog::debug("Session {}", status);
    ui.last_debug_status = status;
  }
}

void prepare_overlay_frame(UiState& ui, const SessionView& view) {
  const double now = ImGui::GetTime();
  if (view.captured && !ui.overlay.was_captured) ui.overlay.captured_at = now;
  if (view.remote_input && !ui.overlay.local_ui_input_seen) {
    ImGui::GetIO().ClearInputKeys();
    ImGui::GetIO().ClearEventsQueue();
    ui.overlay.chrome_until = 0.0;
  }
  ui.overlay.local_ui_input_seen = false;
  ui.overlay.was_captured = view.captured;
}

UiActions draw_chrome(UiState& ui, const SessionView& view) {
  UiActions actions;
  const auto* viewport = ImGui::GetMainViewport();
  const ImVec2 floating_menu_at = menu_icon_shown_pos(
      ui.overlay, ui.connection, viewport->Size.x, viewport->Size.y);
  ui.connection.panel_shown = false;
  const double now = ImGui::GetTime();
  const auto mouse = ImGui::GetIO().MousePos;
  const bool at_top = mouse.x >= viewport->Pos.x &&
                      mouse.x < viewport->Pos.x + viewport->Size.x &&
                      mouse.y >= viewport->Pos.y &&
                      mouse.y < viewport->Pos.y + 8.F;
  if (!view.remote_input && at_top) ui.overlay.chrome_until = now + 1.0;
  ui.overlay.chrome_visible =
      !view.remote_input &&
      (!ui.overlay.fullscreen || ui.overlay.open_floating_menu ||
       ui.connection.open_connections || ui.tool != ToolPage::none ||
       now < ui.overlay.chrome_until ||
       ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
  const auto overlay_flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
      ImGuiWindowFlags_NoSavedSettings;
  if (ui.overlay.chrome_visible) {
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize({viewport->Size.x, ImGui::GetFrameHeight()});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {0.F, 0.F});
    ImGui::Begin("Chrome", nullptr,
                 overlay_flags | ImGuiWindowFlags_MenuBar |
                     ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    record_local_region(ui);
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
      ui.overlay.chrome_until = now + 1.0;
    if (ImGui::BeginMenuBar()) {
      if (ui.overlay.open_floating_menu) {
        ImGui::OpenPopup("Floating menu");
        ui.overlay.open_floating_menu = false;
      }
      append_command_menus(ui, view, actions);
      ImGui::SetNextWindowPos(
          {viewport->Pos.x + floating_menu_at.x,
           viewport->Pos.y + floating_menu_at.y +
               (floating_menu_at.y > viewport->Size.y * .5F
                    ? 0.F
                    : FloatingMenuIcon::size)},
          ImGuiCond_Appearing,
          {floating_menu_at.x > viewport->Size.x * .5F ? 1.F : 0.F,
           floating_menu_at.y > viewport->Size.y * .5F ? 1.F : 0.F});
      if (ImGui::BeginPopup("Floating menu")) {
        record_local_region(ui);
        append_command_menus(ui, view, actions, true);
        ImGui::EndPopup();
      }
      if (ui.paste.open) {
        ImGui::OpenPopup("Type ASCII");
        ui.paste.open = false;
      }
      if (ui.paste.hex_open) {
        ImGui::OpenPopup("Chinese paste (Windows hex)");
        ui.paste.hex_open = false;
      }
      ImGui::SetNextWindowPos(
          {viewport->Pos.x + 8.F, viewport->Pos.y + ImGui::GetFrameHeight()});
      ImGui::SetNextWindowSize({std::min(600.F, viewport->Size.x - 16.F), 0.F});
      if (ImGui::BeginPopup("Type ASCII")) {
        record_local_region(ui);
        append_text_paste(ui, view, actions);
        ImGui::EndPopup();
      }
      if (ImGui::BeginPopup("Chinese paste (Windows hex)")) {
        record_local_region(ui);
        append_windows_hex_paste(ui, view, actions);
        ImGui::EndPopup();
      }
      append_connections(ui, view, actions);
      ImGui::EndMenuBar();
    }
    ImGui::End();
  }
  if (!ui.connection.panel_shown) {
    ui.connection.panel_w = 0.F;
    ui.connection.panel_h = 0.F;
  }
  return actions;
}

UiActions draw_video(UiState& ui, const SessionView& view) {
  UiActions actions;
  const auto* viewport = ImGui::GetMainViewport();
  const auto overlay_flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
      ImGuiWindowFlags_NoSavedSettings;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.F, 0.F});
  ImGui::SetNextWindowPos(viewport->Pos);
  ImGui::SetNextWindowSize(viewport->Size);
  ImGui::Begin("KVMuxRoot", nullptr,
               overlay_flags | ImGuiWindowFlags_NoInputs |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  const ImVec2 video_size = viewport->Size;
  const ImVec2 start = viewport->Pos;
  ImGui::GetWindowDrawList()->AddRectFilled(
      start, {start.x + video_size.x, start.y + video_size.y},
      theme::packed(theme::video_well));
  if (view.has_texture) {
    const auto fit =
        fit_video_rect({start.x, start.y, video_size.x, video_size.y},
                       view.renderer_width, view.renderer_height);
    ui.media.displayed_video_rect = fit;
    auto rect = action(UiActionKind::set_video_rect);
    rect.video_rect = target_input_rect(fit, ui.config->target_aspect);
    actions.add(std::move(rect));
    ImGui::GetWindowDrawList()->AddImage(
        static_cast<ImTextureID>(view.texture),
        {static_cast<float>(fit.x), static_cast<float>(fit.y)},
        {static_cast<float>(fit.x + fit.width),
         static_cast<float>(fit.y + fit.height)},
        {0, 0}, {1, 1});
  } else {
    ui.media.displayed_video_rect = {};
    actions.add(action(UiActionKind::set_video_rect));
    const char* guide =
        ui.share.phase != SharePhase::idle
            ? "Sharing session   ·   Connections > Sharing status"
        : (view.relay_video_open || view.relay_control_open)
            ? "Waiting for relay video   ·   工具 > Doctor"
        : ui.connection.capture_only
            ? "View only   ·   Choose a source and start preview"
            : "选择视频源 → 开始预览 → 连接控制 → 点击画面开始控制";
    constexpr float logo = 96.F;
    const ImVec2 text_size = ImGui::CalcTextSize(guide);
    const float block =
        (ui.brand_texture != 0 ? logo + 16.F : 0.F) + text_size.y;
    float text_y = start.y + (video_size.y - block) * 0.5F;
    auto* empty = ImGui::GetWindowDrawList();
    if (ui.brand_texture != 0) {
      const float x = start.x + (video_size.x - logo) * 0.5F;
      empty->AddImage(static_cast<ImTextureID>(ui.brand_texture), {x, text_y},
                      {x + logo, text_y + logo});
      text_y += logo + 16.F;
    }
    empty->AddText({start.x + (video_size.x - text_size.x) * 0.5F, text_y},
                   ImGui::GetColorU32(ImGuiCol_Text), guide);
  }
  auto* draw = ImGui::GetWindowDrawList();
  ui.media.region_buttons = false;
  if (ui.media.saved_region && view.has_texture) {
    draw_saved_region(draw, ui.media.displayed_video_rect,
                      *ui.media.saved_region, view.renderer_width,
                      view.renderer_height);
  }
  if (ui.media.region_selecting &&
      (ui.media.region_dragging || ui.media.region_ready)) {
    const ImVec2 lo{std::min(ui.media.region_start.x, ui.media.region_end.x),
                    std::min(ui.media.region_start.y, ui.media.region_end.y)};
    const ImVec2 hi{std::max(ui.media.region_start.x, ui.media.region_end.x),
                    std::max(ui.media.region_start.y, ui.media.region_end.y)};
    draw->AddRectFilled(lo, hi, theme::packed(theme::accent, 45));
    draw->AddRect(lo, hi, theme::packed(theme::highlight), 0.F, 0, 2.F);
    if (ui.media.region_ready) {
      draw_region_actions(draw, ui.media, lo, hi, start.x, start.y,
                          start.x + video_size.x, start.y + video_size.y);
    }
  }
  if (ui.media.region_selecting && view.has_texture) {
    constexpr const char* hint = "拖动选择区域，松开后点“确认”或回车，Esc 取消";
    const auto hint_size = ImGui::CalcTextSize(hint);
    const ImVec2 pos{start.x + (video_size.x - hint_size.x) * 0.5F,
                     start.y + 36.F};
    draw->AddRectFilled({pos.x - 8.F, pos.y - 4.F},
                        {pos.x + hint_size.x + 8.F, pos.y + hint_size.y + 4.F},
                        theme::packed(theme::bg), 4.F);
    draw->AddText(pos, theme::packed(theme::text), hint);
  } else if (view.captured) {
    const double now = ImGui::GetTime();
    const float alpha = static_cast<float>(
        std::clamp(3.0 - (now - ui.overlay.captured_at), 0.0, 1.0));
    const char* hint = ui.config->host_scancode == 231
                           ? "Captured - Right GUI/Command releases control"
                           : "Captured - Right Control releases control";
    const auto size = ImGui::CalcTextSize(hint);
    const ImVec2 pos{start.x + (video_size.x - size.x) * .5F, start.y + 36.F};
    const auto wash = static_cast<std::uint8_t>(225.F * alpha);
    const auto ink = static_cast<std::uint8_t>(255.F * alpha);
    draw->AddRectFilled({pos.x - 8.F, pos.y - 4.F},
                        {pos.x + size.x + 8.F, pos.y + size.y + 4.F},
                        theme::packed(theme::bg, wash), 4.F);
    draw->AddText(pos, theme::packed(theme::text, ink), hint);
  } else if (view.snapshot.input_state == InputState::preview &&
             view.has_texture && !input_reason(ui, view)) {
    char hint[128];
    std::snprintf(hint, sizeof(hint), "点击画面开始控制，Host 键：%s",
                  host_key_name(ui.config->host_scancode));
    const auto size = ImGui::CalcTextSize(hint);
    const ImVec2 pos{start.x + (video_size.x - size.x) * .5F, start.y + 36.F};
    draw->AddRectFilled({pos.x - 8.F, pos.y - 4.F},
                        {pos.x + size.x + 8.F, pos.y + size.y + 4.F},
                        ImGui::GetColorU32(ImGuiCol_WindowBg), 4.F);
    draw->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), hint);
  }
  ImGui::End();
  ImGui::PopStyleVar();
  return actions;
}

UiActions draw_status(UiState& ui, const SessionView& view) {
  UiActions actions;
  const auto* viewport = ImGui::GetMainViewport();
  const auto& d = view.diagnostics;
  const auto recording_state = ui.recording->status().state;
  const char* place = "Local";
  if (ui.connection.video_source == VideoSource::relay &&
      ui.connection.control_target == ControlTarget::relay)
    place = "LAN";
  else if (ui.connection.video_source == VideoSource::relay)
    place = "LAN video";
  else if (ui.connection.control_target == ControlTarget::relay)
    place = "LAN control";
  char left[160];
  if (recording_state == RecordingState::idle) {
    std::snprintf(left, sizeof(left), "%s · %s", place,
                  input_state_label(view.snapshot.input_state));
  } else {
    std::snprintf(left, sizeof(left), "%s · %s · Rec:%s", place,
                  input_state_label(view.snapshot.input_state),
                  recording_state_label(recording_state));
  }
  if (ui.share.phase == SharePhase::running)
    std::snprintf(left, sizeof(left), "Sharing   %s:%d", ui.share.bind_address,
                  ui.share.control_port);
  else if (view.captured && recording_state == RecordingState::idle)
    std::snprintf(left, sizeof(left), "%s · Captured   |   %s to release",
                  place, host_key_name(ui.config->host_scancode));
  char right[96];
  if (ui.share.phase == SharePhase::running)
    std::snprintf(right, sizeof(right), "%s",
                  std::strncmp(ui.share.bind_address, "127.", 4) == 0
                      ? "Local only"
                      : "Listening");
  else if (viewport->Size.x < 520.F)
    std::snprintf(right, sizeof(right), "%.1f fps", d.unique_present_fps);
  else
    std::snprintf(right, sizeof(right),
                  "%s   ·   Decode %.1f   ·   Display %.1f fps",
                  view.resolution.c_str(), d.decode_fps, d.unique_present_fps);
  const bool pasting = view.snapshot.text_paste_active;
  const bool scrolling = ui.media.scroll_active && ui.media.scroll_passive;
  if (!ui.overlay.show_status) return actions;
  const auto overlay_flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
      ImGuiWindowFlags_NoSavedSettings;
  const float text_height = ImGui::GetTextLineHeight();
  float status_height = text_height + 8.F;
  if (pasting) status_height += ImGui::GetFrameHeightWithSpacing();
  if (scrolling) status_height += ImGui::GetFrameHeightWithSpacing();
  ImGui::SetNextWindowPos(
      {viewport->Pos.x, viewport->Pos.y + viewport->Size.y - status_height});
  ImGui::SetNextWindowSize({viewport->Size.x, status_height});
  ImGui::SetNextWindowBgAlpha(.88F);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {6.F, 4.F});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {0.F, 0.F});
  ImGui::Begin("Status", nullptr,
               overlay_flags | ImGuiWindowFlags_NoFocusOnAppearing |
                   ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse |
                   (view.remote_input ? ImGuiWindowFlags_NoInputs : 0));
  ImGui::PopStyleVar();
  if (!view.remote_input) record_local_region(ui);
  const auto origin = ImGui::GetCursorScreenPos();
  const float line_height = ImGui::GetTextLineHeight();
  const ImU32 state_color =
      ui.share.phase == SharePhase::running ? theme::packed(theme::highlight)
      : links_ready(view.video, view.control,
                    ui.connection.control_target != ControlTarget::none)
          ? theme::packed(theme::ok)
          : theme::packed(theme::warn);
  auto* draw = ImGui::GetWindowDrawList();
  draw->AddCircleFilled({origin.x + 4.F, origin.y + line_height * .5F}, 3.F,
                        state_color);
  const float right_width = ImGui::CalcTextSize(right).x;
  const float left_room =
      std::max(1.F, ImGui::GetContentRegionAvail().x - right_width - 22.F);
  const float left_width = ImGui::CalcTextSize(left).x;
  const float font_size = ImGui::GetFontSize() *
                          std::min(1.F, left_room / std::max(1.F, left_width));
  draw->AddText(ImGui::GetFont(), font_size,
                {origin.x + 14.F, origin.y + (line_height - font_size) * .5F},
                ImGui::GetColorU32(ImGuiCol_Text), left);
  draw->AddText(
      {origin.x + ImGui::GetContentRegionAvail().x - right_width, origin.y},
      ImGui::GetColorU32(ImGuiCol_Text), right);
  ImGui::Dummy({ImGui::GetContentRegionAvail().x, line_height});
  if (pasting) {
    show_paste_progress(view.paste, view.snapshot.control);
    ImGui::SameLine();
    if (ImGui::Button("Cancel typing")) {
      ui.paste.cancelled = true;
      ui.paste.buffer.fill('\0');
      ui.paste.removed = 0;
      actions.add(action(UiActionKind::cancel_text_paste));
    }
  }
  if (scrolling) {
    const auto& rec = view.recording;
    const unsigned width =
        rec.scroll_width > 0
            ? rec.scroll_width
            : (ui.media.saved_region ? ui.media.saved_region->width : 0U);
    const unsigned height =
        rec.scroll_height > 0
            ? rec.scroll_height
            : (ui.media.saved_region ? ui.media.saved_region->height : 0U);
    const char* const tracking_label = [&] {
      switch (rec.scroll_tracking) {
        case ScrollTrackingState::waiting:
          return "waiting for scroll";
        case ScrollTrackingState::settling:
          return "settling...";
        case ScrollTrackingState::appended:
          return "tracking";
        case ScrollTrackingState::reverse:
          return "scrolled up (ignored)";
        case ScrollTrackingState::overlap_lost:
          return "overlap lost - scroll back slowly";
      }
      return "waiting for scroll";
    }();
    ImGui::Text("Scroll (passive): %ux%u px · %s", width, height,
                tracking_label);
    if (!view.remote_input) {
      ImGui::SameLine();
      if (ImGui::Button("Finish")) {
        if (ui.recording->finish_scroll()) {
          clear_scroll_ui(ui.media);
        } else {
          notice_failure(
              ui.media,
              std::string("Scrolling capture is ") +
                  scroll_state_name(ui.recording->status().scroll_state),
              "Scrolling capture is not ready to finish.");
        }
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel")) {
        ui.recording->cancel_scroll("button");
        clear_scroll_ui(ui.media);
      }
    }
  }
  ImGui::End();
  ImGui::PopStyleVar();
  return actions;
}

void append_banner_line(std::string& text, const std::string& line) {
  if (line.empty()) return;
  if (!text.empty()) text.push_back('\n');
  text += line;
}

void draw_one_banner(UiState& ui, const char* title, const std::string& text,
                     std::string& dismissed, bool remote, float& y,
                     bool error_bar) {
  if (text.empty() || text == dismissed) return;
  const auto* viewport = ImGui::GetMainViewport();
  const float width = std::max(1.F, viewport->Size.x - 16.F);
  ImGui::SetNextWindowPos({viewport->Pos.x + 8.F, y});
  ImGui::SetNextWindowSize({width, 0.F});
  const auto flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
                     ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoFocusOnAppearing |
                     (remote ? ImGuiWindowFlags_NoInputs : 0);
  ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::rgba(theme::surface));
  if (!ImGui::Begin(title, nullptr, flags)) {
    ImGui::End();
    ImGui::PopStyleColor();
    return;
  }
  if (!remote) record_local_region(ui);
  const float close_width =
      ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2.F;
  ImGui::PushTextWrapPos(ImGui::GetCursorPos().x +
                         ImGui::GetContentRegionAvail().x - close_width - 8.F);
  ImGui::TextUnformatted(text.c_str());
  ImGui::PopTextWrapPos();
  ImGui::SameLine();
  if (ImGui::Button("Close")) dismissed = text;
  if (error_bar) {
    const auto pos = ImGui::GetWindowPos();
    const auto size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(
        pos, {pos.x + 4.F, pos.y + size.y}, theme::packed(theme::error));
  }
  y += ImGui::GetWindowSize().y + 8.F;
  ImGui::End();
  ImGui::PopStyleColor();
}

void draw_banners(UiState& ui, const SessionView& view) {
  std::string errors;
  if (!view.snapshot.session_error.empty()) {
    append_banner_line(errors, "Session error: " + view.snapshot.session_error);
  }
  if (!view.video.error.empty()) {
    append_banner_line(errors, "Capture error: " + view.video.error);
  }
  if (!view.control.error.empty()) {
    append_banner_line(errors, "Control error: " + view.control.error);
  }
  if (link_has_hint(view.video)) append_banner_line(errors, view.video.hint);
  if (link_has_hint(view.control))
    append_banner_line(errors, view.control.hint);
  if (ui.media.media_is_error)
    append_banner_line(errors, ui.media.media_message);
  const auto* viewport = ImGui::GetMainViewport();
  const float chrome =
      ui.overlay.chrome_visible ? ImGui::GetFrameHeight() : 0.F;
  float y = viewport->Pos.y + chrome + 8.F;
  const bool remote = view.remote_input;
  draw_one_banner(ui, "Error banner", errors, ui.overlay.dismissed_errors,
                  remote, y, true);
  auto& media = ui.media;
  if (media.media_is_error || media.media_message.empty()) return;
  if (std::chrono::steady_clock::now() >= media.notice_until) {
    media.media_message.clear();
    return;
  }
  const float width = std::max(1.F, viewport->Size.x - 32.F);
  const auto* text = media.media_message.c_str();
  const auto size = ImGui::CalcTextSize(text, nullptr, false, width);
  const float x = viewport->Pos.x + (viewport->Size.x - size.x) * 0.5F;
  auto* draw = ImGui::GetForegroundDrawList();
  draw->AddRectFilled({x - 12.F, y}, {x + size.x + 12.F, y + size.y + 16.F},
                      theme::packed(theme::surface), 6.F);
  draw->AddText(nullptr, 0.F, {x, y + 8.F}, theme::packed(theme::text), text,
                nullptr, width);
}

namespace {
void benchmark_panel(BenchmarkUi& bench) {
  section("Local codec benchmark");
  ImGui::TextUnformatted(
      "3840 x 2160   ·   60 fps   ·   40 Mbit/s   ·   300 frames");
  hint(
      "Synthetic video only. Capture, network and display time are excluded. "
      "Running this test can slow a live session.");
  ImGui::Spacing();
  const bool running = bench.worker.valid();
  ImGui::BeginDisabled(running);
  for (auto codec : {VideoCodec::h264, VideoCodec::hevc}) {
    if (codec == VideoCodec::hevc) ImGui::SameLine();
    if (ImGui::RadioButton(codec == VideoCodec::h264 ? "H.264" : "H.265",
                           codec == bench.codec) &&
        bench.codec != codec) {
      bench.codec = codec;
      bench.result.reset();
      bench.error.clear();
    }
  }
  ImGui::EndDisabled();
  if (running) {
    char progress[64];
    int frames = bench.progress.load(std::memory_order_relaxed);
    std::snprintf(progress, sizeof(progress), "%d / %d frames", frames,
                  benchmark_frames);
    ImGui::ProgressBar(static_cast<float>(frames) / benchmark_frames,
                       {-1.F, 0.F}, progress);
    if (bench.stop.stop_requested())
      hint("Cancelling...");
    else if (ImGui::Button("Cancel test"))
      bench.stop.request_stop();
    ImGui::SameLine();
    ImGui::TextWrapped("Closing this panel keeps the test running.");
  } else if (action_button(bench.result ? "Run again" : "Run benchmark", true,
                           nullptr, true)) {
    bench.stop = std::stop_source{};
    bench.progress = 0;
    bench.result.reset();
    bench.error.clear();
    bench.worker = std::async(std::launch::async, benchmark_codec, bench.codec,
                              std::ref(bench.progress), bench.stop.get_token());
  }
  if (!bench.error.empty()) hint(bench.error.c_str(), theme::warn);
  if (!bench.result) return;
  const auto& r = *bench.result;
  section("Results");
  ImGui::TextColored(theme::rgba(theme::highlight),
                     "%.2f fps    ·    %.2f ms median", r.fps,
                     r.pipeline.p50_ms);
  if (ImGui::BeginTable(
          "latency", 4,
          ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
    for (const char* column : {"Stage", "First (ms)", "P50 (ms)", "P95 (ms)"})
      ImGui::TableSetupColumn(column);
    ImGui::TableHeadersRow();
    auto row = [](const char* title, StageTiming t) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(title);
      for (double value : {t.first_ms, t.p50_ms, t.p95_ms}) {
        ImGui::TableNextColumn();
        ImGui::Text("%.2f", value);
      }
    };
    row("Encode", r.encode);
    row("Decode", r.decode);
    row("Pipeline", r.pipeline);
    ImGui::EndTable();
  }
  hint(
      "P50 is the median. P95 covers 95% of frames. Both exclude the first "
      "frame.");
  if (ImGui::CollapsingHeader("Encoder and decoder details")) {
    ImGui::TextWrapped("%s", r.encoder.c_str());
    ImGui::TextWrapped("%s", r.decoder.c_str());
  }
}

void doctor_panel(UiState& ui, const SessionView& view) {
  section("Live session check");
  hint("Reads current status without opening devices or sending input.");
  auto check = [](const char* label, bool ready, const std::string& detail) {
    ImGui::Spacing();
    ImGui::TextColored(theme::rgba(ready ? theme::ok : theme::warn), "%s   %s",
                       label, ready ? "Ready" : "Check");
    ImGui::TextWrapped("%s", detail.c_str());
  };
  const bool sharing = ui.share.phase != SharePhase::idle;
  if (sharing) {
    const bool local = std::strncmp(ui.share.bind_address, "127.", 4) == 0;
    if (ui.share.phase != SharePhase::running)
      hint(ui.share.phase == SharePhase::starting ? "Starting Share..."
                                                  : "Stopping Share...");
    else {
      check("Listener", !local,
            std::string(ui.share.bind_address) + ":" +
                std::to_string(ui.share.control_port));
      if (local)
        hint(
            "Only this computer can connect. Stop sharing and bind to this "
            "computer's LAN address.");
      else if (std::strcmp(ui.share.bind_address, "0.0.0.0") == 0)
        hint(
            "Use this computer's LAN address on the client. All interfaces are "
            "listening.");
      if (ui.share.media_reason == relay::MediaReason::source_stale)
        hint(
            "Video exceeded the sender's freshness limit. Check the encoder, "
            "then try H.264 or a smaller capture mode.",
            theme::warn);
      else if (ui.share.media_reason ==
               relay::MediaReason::frame_exceeds_rate_budget)
        hint(
            "The frame exceeds the transport budget. Try a size profile or "
            "lower resolution.",
            theme::warn);
      section("Share status");
      ImGui::TextWrapped("%s", ui.share.status.c_str());
    }
  } else {
    if (!ui.share.error.empty()) check("Last share", false, ui.share.error);
    const auto& form = ui.connection;
    check("Video", view.video.ready,
          view.video.ready ? view.resolution : link_status_text(view.video));
    if (!view.video.ready)
      hint(form.video_source == VideoSource::relay
               ? "Confirm the sender is sharing on its LAN address. Check the "
                 "host, both UDP ports and the sender's Media status."
               : "Select a capture device and mode, then start preview.");
    if (form.control_target == ControlTarget::none)
      hint("View only. Keyboard and mouse are disabled.");
    else {
      const auto& c = view.snapshot.control;
      const bool ready =
          view.control.ready && c.target_usb_ready && c.release_confirmed;
      check("Control", ready,
            !view.control.ready   ? link_status_text(view.control)
            : !c.target_usb_ready ? "Check the target USB connection."
            : !c.release_confirmed
                ? "Waiting for input release confirmation."
                : "Target USB connected. Input release confirmed.");
      if (!view.control.ready)
        hint(form.control_target == ControlTarget::relay
                 ? "Check the control host and port. A stalled session needs "
                   "fresh video."
                 : "Check the serial port, CH9329 baud rate and USB "
                   "connection.");
    }
    if (view.relay_video && !view.relay_video->decoder_diagnostic.empty()) {
      section("Decoder");
      hint(view.relay_video->decoder_diagnostic.c_str());
    }
  }
  ImGui::Spacing();
  if (ImGui::Button(sharing ? "Sharing status" : "Connections..."))
    open_settings(ui,
                  sharing ? ConnectionPage::share : ConnectionPage::connect);
  ImGui::SameLine();
  if (ImGui::Button("View diagnostics")) {
    ui.overlay.diagnostics_open = true;
    ui.tool = ToolPage::none;
  }
}

void draw_tool(UiState& ui, const SessionView& view) {
  auto& bench = ui.benchmark;
  if (bench.worker.valid() && bench.worker.wait_for(std::chrono::seconds(0)) ==
                                  std::future_status::ready) {
    try {
      auto result = bench.worker.get();
      if (!bench.stop.stop_requested()) bench.result = std::move(result);
    } catch (const std::exception& error) {
      bench.error = error.what();
    }
    if (bench.stop.stop_requested()) bench.error = "Test cancelled.";
    if (ui.tool != ToolPage::benchmark)
      set_media_notice(ui.media,
                       bench.result
                           ? "Benchmark complete. See 工具 > Benchmark."
                           : bench.error,
                       !bench.result);
  }
  if (ui.tool == ToolPage::none || view.remote_input) return;
  const char* title = ui.tool == ToolPage::doctor      ? "Doctor"
                      : ui.tool == ToolPage::benchmark ? "Benchmark"
                      : ui.tool == ToolPage::guide     ? "Quick guide"
                                                       : "About KVMux";
  const auto* viewport = ImGui::GetMainViewport();
  const float em = ImGui::GetFontSize();
  const float width =
      std::min(42.F * em, std::max(1.F, viewport->Size.x - 16.F));
  const bool growing =
      ui.tool == ToolPage::benchmark || ui.tool == ToolPage::doctor;
  ImGui::SetNextWindowPos(
      {viewport->Pos.x + viewport->Size.x * .5F,
       viewport->Pos.y +
           (growing ? ImGui::GetFrameHeight() + 8.F : viewport->Size.y * .5F)},
      ImGuiCond_Appearing, {.5F, growing ? 0.F : .5F});
  ImGui::SetNextWindowSize({width, 0.F});
  ImGui::SetNextWindowSizeConstraints(
      {width, 0.F},
      {width,
       std::max(1.F, viewport->Size.y - 2 * ImGui::GetFrameHeight() - 16.F)});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {em, em});
  ImGui::PushStyleVar(ImGuiStyleVar_SeparatorTextBorderSize, 1.F);
  bool open = true;
  if (ImGui::Begin(title, &open,
                   ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoCollapse |
                       ImGuiWindowFlags_NoSavedSettings)) {
    record_local_region(ui);
    switch (ui.tool) {
      case ToolPage::benchmark:
        benchmark_panel(bench);
        break;
      case ToolPage::doctor:
        doctor_panel(ui, view);
        break;
      case ToolPage::guide: {
        section("Connect");
        hint(
            "Choose local devices or a relay in Connections. For one remote "
            "computer, use one relay for video and control.");
        section("Control");
        ImGui::TextWrapped(
            "Click live video to take control. Press %s to release the "
            "keyboard and mouse.",
            host_key_name(ui.config->host_scancode));
        hint(
            "Click the floating logo to release control and open quick "
            "actions. Drag to reposition it. In relative mode, press the Host "
            "key first.");
        section("Capture");
        hint(
            "Select a region in Media, drag across the video and press Enter "
            "to confirm or Esc to cancel. Screenshots go to Downloads.");
        if (ImGui::Button("Check connection")) open_tool(ui, ToolPage::doctor);
        break;
      }
      case ToolPage::about: {
        if (ui.brand_texture) {
          ImGui::Image(static_cast<ImTextureID>(ui.brand_texture),
                       {4 * em, 4 * em});
          ImGui::SameLine();
        }
        ImGui::BeginGroup();
        const auto name = application_name();
        const auto version = application_version();
        ImGui::TextColored(theme::rgba(theme::highlight), "%.*s   %.*s",
                           static_cast<int>(name.size()), name.data(),
                           static_cast<int>(version.size()), version.data());
        ImGui::TextDisabled(
            "%s   ·   SDL %d.%d.%d   ·   Dear ImGui %s", SDL_GetPlatform(),
            SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MICRO(SDL_GetVersion()), ImGui::GetVersion());
        ImGui::EndGroup();
        section("KVM over USB and LAN");
        hint(
            "View a capture card and control another computer through CH9329. "
            "Use LAN sharing only on a trusted network.");
        ImGui::Spacing();
        ImGui::TextLinkOpenURL("Project on GitHub",
                               "https://github.com/nerdneilsfield/KVMux");
        ImGui::SameLine();
        ImGui::TextLinkOpenURL(
            "Release notes",
            "https://github.com/nerdneilsfield/KVMux/releases");
        ImGui::Separator();
        hint(
            "Copyright 2026 DengQi. KVMux source is MIT licensed. Bundled "
            "dependencies have separate licenses.");
        break;
      }
      case ToolPage::none:
        break;
    }
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  if (!open) ui.tool = ToolPage::none;
}

}  // namespace
UiActions draw_diagnostics(UiState& ui, const SessionView& view) {
  draw_tool(ui, view);
  UiActions actions;
  if (!(ui.overlay.diagnostics_open && !view.remote_input)) return actions;
  const auto* viewport = ImGui::GetMainViewport();
  const auto& d = view.diagnostics;
  const ImVec2 max_size{std::max(1.F, viewport->WorkSize.x - 16.F),
                        std::max(1.F, viewport->WorkSize.y - 16.F)};
  ImGui::SetNextWindowSize(
      {std::min(620.F, max_size.x), std::min(360.F, max_size.y)},
      ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints({0.F, 0.F}, max_size);
  ImGui::Begin("Diagnostics", &ui.overlay.diagnostics_open);
  record_local_region(ui);
  ImGui::Text("Decoded video resolution: %s", view.resolution.c_str());
  if (view.relay_video) {
    const auto& video = *view.relay_video;
    ImGui::TextUnformatted("Relay transport: UDP v3 / KCP control");
    ImGui::Text("Relay codec: %s", video.codec == VideoCodec::hevc   ? "H.265"
                                   : video.codec == VideoCodec::h264 ? "H.264"
                                                                     : "MJPEG");
    ImGui::Text("Decoder backend: %s",
                video.decoder_backend
                    ? decoder_backend_label(*video.decoder_backend)
                    : "-- (not active)");
    ImGui::Text("Hardware decoding: %s", !video.hardware_verified ? "unverified"
                                         : video.hardware_active
                                             ? "active"
                                             : "not active");
    if (!video.decoder_diagnostic.empty())
      ImGui::TextWrapped("Decoder detail: %s",
                         video.decoder_diagnostic.c_str());
    ImGui::Text("Decoder recoveries: %llu",
                static_cast<unsigned long long>(video.recoveries));
    const auto& media = video.media;
    ImGui::Text(
        "Media completed: %llu  lost: %llu  XOR fragments/frames: "
        "%llu/%llu",
        static_cast<unsigned long long>(media.received_frames),
        static_cast<unsigned long long>(media.lost_frames),
        static_cast<unsigned long long>(media.recovered_fragments),
        static_cast<unsigned long long>(media.recovered_frames));
    ImGui::Text("Media age/capacity/gap: %llu/%llu/%llu  waiting IDR: %s",
                static_cast<unsigned long long>(media.age_losses),
                static_cast<unsigned long long>(media.capacity_losses),
                static_cast<unsigned long long>(media.gap_losses),
                media.waiting_idr ? "yes" : "no");
    ImGui::Text("Media recovery reason: %s",
                relay::media_reason_name(video.last_recovery_reason));
    if (!video.error.empty())
      ImGui::TextWrapped("Decoder error: %s", video.error.c_str());
  }
  int logical_width{}, logical_height{}, pixel_width{}, pixel_height{};
  SDL_GetWindowSize(ui.window, &logical_width, &logical_height);
  SDL_GetWindowSizeInPixels(ui.window, &pixel_width, &pixel_height);
  ImGui::Text("Window logical: %dx%d  Framebuffer: %dx%d", logical_width,
              logical_height, pixel_width, pixel_height);
  char pointer[96];
  char submitted[64];
  format_pointer(view.pointer, pointer, sizeof(pointer), submitted,
                 sizeof(submitted));
  char video_rate[32] = "V:--";
  char control_rate[32] = "C:--";
  if (view.video_bytes_per_second)
    std::snprintf(video_rate, sizeof(video_rate), "V:%.2fM/s",
                  *view.video_bytes_per_second / (1024.0 * 1024.0));
  if (view.control_bytes_per_second)
    std::snprintf(control_rate, sizeof(control_rate), "C:%.2fK/s",
                  *view.control_bytes_per_second / 1024.0);
  ImGui::Text("Pointer: %s", pointer);
  ImGui::Text("Rates: %s %s", video_rate, control_rate);
  if (view.pointer.video_rect && view.pointer.video_local) {
    const auto& rect = *view.pointer.video_rect;
    const auto [x, y] = *view.pointer.video_local;
    ImGui::Text("Event active rect: x=%.2f y=%.2f w=%.2f h=%.2f", rect.x,
                rect.y, rect.width, rect.height);
    ImGui::Text("Event window: %.2f,%.2f  Desktop local: %.2f,%.2f", x + rect.x,
                y + rect.y, x, y);
  } else {
    ImGui::TextUnformatted("Event geometry: -- (move pointer while captured)");
  }
  ImGui::Text("Submitted (queue accepted, not ACK): %s", submitted);
  ImGui::TextWrapped("Capture mode: %s", d.capture_mode.c_str());
  ImGui::Text("Decode %.1f fps  Present %.1f fps", d.decode_fps,
              d.unique_present_fps);
  ImGui::Text("Sample/frame overwrites: %llu / %llu",
              static_cast<unsigned long long>(d.sample_mailbox_overwrites),
              static_cast<unsigned long long>(d.frame_mailbox_overwrites));
  const auto latency_row = [](const char* label, const LatencySnapshot& l) {
    ImGui::Text("%s: %.2f ms (p95 %.2f, n=%zu)", label, l.latest_ms, l.p95_ms,
                l.samples);
  };
  ImGui::SeparatorText("Pointer path (UI thread -> serial ACK)");
  ImGui::Text("Mouse motion: %.0f ev/s  total %llu  folded %llu",
              d.mouse_events_per_second,
              static_cast<unsigned long long>(d.mouse_motion_events),
              static_cast<unsigned long long>(d.mouse_motion_folded));
  latency_row("SDL stamp -> UI poll", d.sdl_event_wait);
  latency_row("UI receipt -> input handler done (incl. lock wait)",
              d.input_processing);
  if (ui.connection.control_target == ControlTarget::relay) {
    ImGui::TextUnformatted(
        "Serial dequeue / queue age / ACK RTT / queue-merged / rejected / "
        "timeouts: N/A (measured on the relay server's serial worker)");
    ImGui::Text("Ordinary pending: %s",
                view.snapshot.control.ordinary_input_pending ? "yes" : "no");
  } else if (ui.connection.control_target == ControlTarget::local_serial) {
    latency_row("UI receipt -> serial dequeue", d.sdl_to_control_dequeue);
    latency_row("Queue age (submit -> dequeue)", d.input_queue_age);
    latency_row("Ordinary ACK RTT (begin -> ACK, not target response)",
                d.ack_rtt);
    ImGui::Text(
        "Queue-merged motion: %llu  ordinary pending: %s  rejected: %llu  "
        "ACK timeouts: %llu",
        static_cast<unsigned long long>(
            view.snapshot.control.merged_motion_events),
        view.snapshot.control.ordinary_input_pending ? "yes" : "no",
        static_cast<unsigned long long>(view.snapshot.control.rejected_events),
        static_cast<unsigned long long>(d.timeouts));
  }
  ImGui::SeparatorText("Video");
  latency_row("Capture -> GPU submit", d.sample_to_gpu_submit);
  latency_row("SwapWindow blocking (excl. limiter)", d.present_blocking);
  ImGui::Text("Pixel path: %s", d.pixel_path.c_str());
  ImGui::TextWrapped("%s", d.recent_error.c_str());
  ImGui::End();
  return actions;
}

void draw_menu_icon(UiState& ui, const SessionView& view) {
  const auto* viewport = ImGui::GetMainViewport();
  auto& icon = ui.overlay.menu_icon;
  icon.clamp(viewport->Size.x, viewport->Size.y);
  if (view.relative_capture ||
      ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    return;
  const ImVec2 shown = menu_icon_shown_pos(ui.overlay, ui.connection,
                                           viewport->Size.x, viewport->Size.y);
  const ImVec2 pos{viewport->Pos.x + shown.x, viewport->Pos.y + shown.y};
  auto* draw = ImGui::GetForegroundDrawList();
  const ImVec2 end{pos.x + FloatingMenuIcon::size,
                   pos.y + FloatingMenuIcon::size};
  const ImVec2 mouse = ImGui::GetMousePos();
  const bool hovered = mouse.x >= pos.x && mouse.x < end.x &&
                       mouse.y >= pos.y && mouse.y < end.y;
  if (hovered && !icon.buttons && !view.remote_input)
    ImGui::SetTooltip("Quick actions · Drag to move");
  draw->AddRectFilled(pos, end,
                      ImGui::GetColorU32(icon.buttons ? ImGuiCol_ButtonActive
                                         : hovered    ? ImGuiCol_ButtonHovered
                                                      : ImGuiCol_WindowBg),
                      8.F);
  draw->AddRect(pos, end,
                ImGui::GetColorU32(hovered || icon.buttons ? ImGuiCol_NavCursor
                                                           : ImGuiCol_Border),
                8.F);
  if (ui.brand_texture) {
    draw->AddImage(static_cast<ImTextureID>(ui.brand_texture),
                   {pos.x + 3.F, pos.y + 3.F}, {end.x - 3.F, end.y - 3.F});
  } else {
    for (float y : {10.F, 16.F, 22.F})
      draw->AddLine({pos.x + 8.F, pos.y + y}, {pos.x + 24.F, pos.y + y},
                    ImGui::GetColorU32(ImGuiCol_Text), 2.F);
  }
}

}  // namespace kvmux
