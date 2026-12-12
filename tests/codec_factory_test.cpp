#include <iostream>
#include <stdexcept>

#include "video/codec/video_codec.hpp"
using namespace kvmux;
namespace {
void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}
}  // namespace
int main() {
  std::string error;
  CodecConfig config;
  config.width = 128;
  config.height = 128;
  auto software = create_video_encoder(CodecBackend::ffmpeg_software, error);
  const bool software_available = software && software->configure(config).ok();
  auto encoder = create_video_encoder(CodecBackend::automatic, error);
  require(bool(encoder), "automatic encoder defers selection until configure");
  auto encoded = encoder->configure(config);
#if !KVMUX_HAS_JETSON_ENCODER
  require(!create_video_encoder(CodecBackend::jetson_gstreamer, error) &&
              !error.empty(),
          "explicit unavailable encoder fails");
#endif
  if (software_available) require(encoded.ok(), encoded.message);
  if (encoded.ok())
    require(encoder->backend() != CodecBackend::automatic,
            "automatic encoder resolves to a backend");
  if (encoder->backend() == CodecBackend::ffmpeg_software &&
      decoder_backends().size() > 2)
    require(encoder->diagnostic().detail.find("fallback") != std::string::npos,
            "encoder fallback reason reported");
  auto decoder = create_video_decoder(CodecBackend::automatic, error);
  require(bool(decoder), "automatic decoder created");
  auto decoded = decoder->configure(config);
  require(decoded.ok(), decoded.message);
#if !KVMUX_HAS_VIDEOTOOLBOX
  require(!create_video_decoder(CodecBackend::videotoolbox, error) &&
              !error.empty(),
          "explicit unavailable decoder fails");
#endif
  if (decoder->backend() == CodecBackend::ffmpeg_software &&
      decoder_backends().size() > 2)
    require(decoder->diagnostic().detail.find("fallback") != std::string::npos,
            "decoder fallback reason reported");
  require(!create_video_encoder(CodecBackend::d3d11va, error),
          "unsupported explicit encoder fails");
  require(!create_video_decoder(CodecBackend::jetson_gstreamer, error),
          "unsupported explicit decoder fails");
  std::cout
      << "automatic selection and strict explicit backend checks passed\n";
}
