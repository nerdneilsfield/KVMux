#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace kvmux {

enum class ScrollCaptureMode { wheel_guided, passive };

enum class StitchResult {
  started,
  appended,
  settling,
  unchanged,
  bad_match,
  reverse,
  stale,
  size_limit,
  invalid
};

struct StitchUpdate {
  StitchResult result{StitchResult::invalid};
  std::uint32_t displacement{};
};

struct ScrollStitcherConfig {
  std::uint32_t minimum_overlap{16};
  double maximum_normalized_error{0.01};
  std::uint64_t maximum_pixels{100'000'000};
  std::uint64_t maximum_bytes{300'000'000};
  ScrollCaptureMode mode{ScrollCaptureMode::wheel_guided};
  std::uint32_t passive_settle_frames{2};
  std::uint32_t passive_min_displacement{2};
  double passive_unchanged_error{0.0012};
  double passive_max_error{0.008};
};

class ScrollStitcher {
 public:
  explicit ScrollStitcher(ScrollStitcherConfig config = {});
  StitchUpdate add(std::span<const std::uint8_t> packed_rgb,
                   std::uint32_t width, std::uint32_t height,
                   std::uint64_t sequence);
  StitchUpdate flush_pending();
  void reset() noexcept;

  [[nodiscard]] ScrollCaptureMode mode() const noexcept { return config_.mode; }
  [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
  [[nodiscard]] std::uint32_t height() const noexcept;
  [[nodiscard]] std::span<const std::uint8_t> pixels() const noexcept {
    return output_;
  }

 private:
  // Returns infinity once the error reaches give_up_at.
  double error(
      std::span<const std::uint8_t> next, std::uint32_t displacement,
      bool reverse,
      double give_up_at = std::numeric_limits<double>::infinity()) const;
  StitchUpdate add_passive(std::span<const std::uint8_t> packed_rgb,
                           std::uint64_t sequence);
  StitchUpdate commit_rows(std::span<const std::uint8_t> packed_rgb,
                           std::uint32_t displacement,
                           std::vector<std::uint8_t> next_luma,
                           std::vector<std::uint8_t> next_coarse);

  ScrollStitcherConfig config_;
  std::uint32_t width_{};
  std::uint32_t frame_height_{};
  std::uint64_t sequence_{};
  std::vector<std::uint8_t> previous_;
  std::vector<std::uint8_t> output_;
  std::vector<std::uint8_t> anchor_luma_;
  std::vector<std::uint8_t> anchor_coarse_;
  std::vector<std::uint8_t> last_seen_luma_;
  std::uint32_t coarse_width_{};
  std::uint32_t coarse_height_{};
  std::uint32_t coarse_vstep_{1};
  std::uint32_t stable_frames_{};
  std::vector<std::uint8_t> pending_rgb_;
  std::uint32_t pending_displacement_{};
};

}  // namespace kvmux
