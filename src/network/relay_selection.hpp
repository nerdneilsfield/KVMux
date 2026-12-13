#pragma once
#include <span>

#include "control/control_sink.hpp"
#include "video/capture/capture_source.hpp"
#include "video/codec/video_codec.hpp"

namespace kvmux::relay {
// Explicit choices are validated, never replaced by an automatic fallback.
std::string select_device(std::span<const DeviceInfo> devices,
                          const std::optional<std::string>& requested = {});
// A raw output format may be unknown until capture negotiates it.
enum class ModeSelection { negotiated, advertised };

[[nodiscard]] bool supports_mode(const CaptureMode& mode, VideoCodec codec,
                                 ModeSelection selection);

std::size_t select_mode(std::span<const CaptureMode> modes,
                        std::optional<std::size_t> requested = {},
                        VideoCodec codec = VideoCodec::mjpeg,
                        ModeSelection selection = ModeSelection::negotiated);
// system_driver ignores ch341-usb: names. direct_usb counts them.
enum class SerialPortPreference { system_driver, direct_usb };

[[nodiscard]] SerialPortPreference host_serial_port_preference();

std::string select_serial(
    std::span<const SerialPortInfo> ports,
    const std::optional<std::string>& requested = {},
    SerialPortPreference preference = host_serial_port_preference());
}  // namespace kvmux::relay
