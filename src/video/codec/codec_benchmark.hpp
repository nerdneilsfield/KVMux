#pragma once
#include <atomic>
#include <stop_token>

#include "video/codec/video_codec.hpp"
namespace kvmux {
inline constexpr int benchmark_frames = 300;
struct StageTiming {
  double first_ms{}, p50_ms{}, p95_ms{};
};
struct BenchmarkResult {
  StageTiming encode, decode, pipeline;
  double fps{};
  std::string encoder, decoder;
};
// Synthetic 4K60 NV12. The caller owns progress until the worker exits.
[[nodiscard]] BenchmarkResult benchmark_codec(VideoCodec codec,
                                              std::atomic<int>& progress,
                                              std::stop_token stop = {});
}  // namespace kvmux
