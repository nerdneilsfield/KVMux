#include "video/codec/codec_benchmark.hpp"

#include <iomanip>
#include <iostream>
int main() {
  using namespace kvmux;
  std::cout
      << std::fixed << std::setprecision(2)
      << "Synthetic NV12 3840x2160 60 Hz, 40 Mbit/s, no network or display\n";
  auto report = [](const char* name, StageTiming t) {
    std::cout << name << " first=" << t.first_ms << " p50=" << t.p50_ms
              << " p95=" << t.p95_ms << " ms\n";
  };
  int status = 0;
  for (auto codec : {VideoCodec::h264, VideoCodec::hevc}) {
    std::cout << (codec == VideoCodec::h264 ? "H.264" : "HEVC") << '\n';
    try {
      std::atomic<int> progress{};
      const auto result = benchmark_codec(codec, progress);
      std::cout << result.encoder << " -> " << result.decoder << '\n';
      report("encode", result.encode);
      report("decode", result.decode);
      report("pipeline", result.pipeline);
      std::cout << "frames=" << progress.load() << " fps=" << result.fps
                << '\n';
    } catch (const std::exception& error) {
      std::cerr << error.what() << '\n';
      status = 1;
    }
  }
  return status;
}
