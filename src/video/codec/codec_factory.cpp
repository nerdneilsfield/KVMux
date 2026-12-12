#include "video/codec/ffmpeg_decoder.hpp"
#include "video/codec/ffmpeg_encoder.hpp"
#include "video/codec/video_codec.hpp"
#if KVMUX_HAS_JETSON_ENCODER
#include "video/codec/jetson_encoder.hpp"
#endif

namespace kvmux {
std::span<const CodecBackend> decoder_backends() {
  static constexpr CodecBackend backends[]{
      CodecBackend::automatic,
#if KVMUX_HAS_VIDEOTOOLBOX
      CodecBackend::videotoolbox,
#elif KVMUX_WINDOWS_CODECS
      CodecBackend::d3d11va,
#elif KVMUX_LINUX_CODECS
#if KVMUX_LINUX_ARM64
      CodecBackend::nvv4l2,
#endif
      CodecBackend::cuda,
      CodecBackend::vaapi,
#endif
      CodecBackend::ffmpeg_software,
  };
  return backends;
}
namespace {
constexpr CodecBackend encoders[]{
#if KVMUX_HAS_VIDEOTOOLBOX
    CodecBackend::videotoolbox,
#elif KVMUX_WINDOWS_CODECS
    CodecBackend::media_foundation,
#elif KVMUX_LINUX_CODECS
#if KVMUX_HAS_JETSON_ENCODER
    CodecBackend::jetson_gstreamer,
#endif
    CodecBackend::nvenc,
    CodecBackend::vaapi,
#endif
    CodecBackend::ffmpeg_software,
};
// Selection can change at configure or before the first accepted input.
// Never replace a live reference chain; the caller owns recovery and
// generation.
template <class Interface, class Input, class Output>
class AutomaticCodec : public Interface {
 public:
  using Factory = std::unique_ptr<Interface> (*)(CodecBackend, std::string&);
  AutomaticCodec(Factory factory, std::span<const CodecBackend> candidates)
      : factory_(factory), candidates_(candidates) {}
  CodecResult configure(const CodecConfig& config) override {
    shutdown();
    config_ = config;
    first_submit_ = true;
    reason_.clear();
    std::string error;
    for (auto backend : candidates_) {
      if (backend == CodecBackend::automatic) continue;
      if (backend == CodecBackend::ffmpeg_software && !reason_.empty())
        reason_ = "Automatic CPU fallback: " + reason_;
      selected_ = factory_(backend, error);
      if (selected_) {
        auto result = selected_->configure(config);
        if (result.ok()) return result;
        if (result.status == CodecStatus::invalid_input) {
          selected_.reset();
          return result;
        }
        error = result.message;
        selected_->shutdown();
        selected_.reset();
      }
      if (!reason_.empty()) reason_ += "; ";
      reason_ += error;
    }
    return {CodecStatus::unsupported, reason_};
  }
  CodecResult submit(const Input& input) override {
    if (!selected_) return unavailable();
    auto result = selected_->submit(input);
    // Some hardware sessions open only when the first IDR/raw frame arrives.
    // No earlier input was accepted, so retrying this one on CPU is safe.
    if (first_submit_ &&
        selected_->backend() != CodecBackend::ffmpeg_software &&
        (result.status == CodecStatus::failed ||
         result.status == CodecStatus::unsupported)) {
      reason_ = "Automatic CPU fallback on first input: " + result.message;
      selected_->shutdown();
      std::string error;
      selected_ = factory_(CodecBackend::ffmpeg_software, error);
      if (!selected_) {
        reason_ += "; software unavailable: " + error;
        return {CodecStatus::unsupported, reason_};
      }
      result = selected_->configure(config_);
      if (!result.ok()) {
        reason_ += "; software configuration failed: " + result.message;
        selected_->shutdown();
        selected_.reset();
        return {result.status, reason_};
      }
      result = selected_->submit(input);
    }
    if (result.ok()) first_submit_ = false;
    return result;
  }
  CodecResult poll(Output& output) override {
    return selected_ ? selected_->poll(output) : unavailable();
  }
  CodecResult finish() override {
    return selected_ ? selected_->finish() : unavailable();
  }
  CodecResult reset() override {
    if (!selected_) return unavailable();
    auto result = selected_->reset();
    if (result.ok()) first_submit_ = true;
    return result;
  }
  void shutdown() noexcept override {
    if (selected_) selected_->shutdown();
    selected_.reset();
  }
  CodecBackend backend() const noexcept override {
    return selected_ ? selected_->backend() : CodecBackend::automatic;
  }
  CodecDiagnostic diagnostic() const override {
    auto result = selected_ ? selected_->diagnostic() : CodecDiagnostic{};
    if (!reason_.empty()) result.detail = reason_ + "; " + result.detail;
    return result;
  }

 protected:
  CodecResult unavailable() const {
    return {CodecStatus::failed, "Automatic codec is not configured"};
  }
  std::unique_ptr<Interface> selected_;

 private:
  Factory factory_;
  std::span<const CodecBackend> candidates_;
  CodecConfig config_;
  bool first_submit_{true};
  std::string reason_;
};
class AutomaticEncoder final
    : public AutomaticCodec<VideoEncoder, EncoderInput, EncodedAccessUnit> {
 public:
  AutomaticEncoder() : AutomaticCodec(create_video_encoder, encoders) {}
  CodecResult request_keyframe() override {
    return selected_ ? selected_->request_keyframe() : unavailable();
  }
};
using AutomaticDecoder =
    AutomaticCodec<VideoDecoder, EncodedAccessUnit, VideoFrame>;
}  // namespace

std::unique_ptr<VideoEncoder> create_video_encoder(CodecBackend backend,
                                                   std::string& error) {
  error.clear();
  if (backend == CodecBackend::automatic)
    return std::make_unique<AutomaticEncoder>();
  if (backend != CodecBackend::jetson_gstreamer &&
      std::ranges::find(encoders, backend) != std::end(encoders))
    return create_ffmpeg_encoder(backend, error);
  if (backend == CodecBackend::jetson_gstreamer) {
#if KVMUX_HAS_JETSON_ENCODER
    return create_jetson_encoder(error);
#else
    error =
        "Jetson encoder unavailable: build with KVMUX_JETSON_ENCODER=ON on "
        "Linux with GStreamer core/app/video development packages";
    return {};
#endif
  }
  error = "Unsupported encoder backend";
  return {};
}

std::unique_ptr<VideoDecoder> create_video_decoder(CodecBackend backend,
                                                   std::string& error) {
  error.clear();
  if (backend == CodecBackend::automatic)
    return std::make_unique<AutomaticDecoder>(create_video_decoder,
                                              decoder_backends());
  const auto available = decoder_backends();
  if (std::ranges::find(available, backend) != available.end())
    return create_ffmpeg_decoder(backend, error);
  error = "Unsupported decoder backend";
  return {};
}
}  // namespace kvmux
