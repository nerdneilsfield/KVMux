#pragma once
#include <atomic>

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
// Synthetic 4K60 NV12. The caller owns progress and stop until the worker
// exits.
[[nodiscard]] BenchmarkResult benchmark_codec(
    VideoCodec codec, std::atomic<int>& progress,
    const std::atomic_bool& stop = {});
}  // namespace kvmux
