#include "app/scroll_stitcher.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

namespace kvmux {
namespace {

constexpr int kNoiseDeadband = 4;
constexpr int kErrorCap = 64;
constexpr double kMinVerticalGradient = 0.0008;
constexpr std::uint32_t kPassiveSettleFrames = 2;
constexpr std::uint32_t kPassiveMinDisplacement = 2;
constexpr double kPassiveUnchangedError = 0.0012;
constexpr double kPassiveMaxError = 0.008;
constexpr std::uint32_t kMaxSampledFineRows = 96;
constexpr std::uint32_t kMaxSampledCoarseRows = 40;
constexpr std::size_t kMaxForwardCoarsePeaks = 8;
constexpr std::size_t kMaxReverseCoarsePeaks = 4;

bool byte_count(std::uint32_t width, std::uint32_t height,
                std::uint64_t& result) {
  result = static_cast<std::uint64_t>(width) * height * 3U;
  return width != 0 && height != 0 &&
         result <= std::numeric_limits<std::size_t>::max();
}

int capped_diff(std::uint8_t a, std::uint8_t b) noexcept {
  const int diff = std::abs(static_cast<int>(a) - static_cast<int>(b));
  return diff <= kNoiseDeadband ? 0
                                : std::min(diff - kNoiseDeadband, kErrorCap);
}

int deadband_diff(std::uint8_t a, std::uint8_t b) noexcept {
  const int diff = std::abs(static_cast<int>(a) - static_cast<int>(b));
  return diff <= kNoiseDeadband ? 0 : diff - kNoiseDeadband;
}

std::uint32_t passive_min_overlap(const ScrollStitcherConfig& config,
                                  std::uint32_t height) noexcept {
  return std::max(config.minimum_overlap,
                  std::min<std::uint32_t>(120U, height / 6U));
}

std::vector<std::uint8_t> to_luma(std::span<const std::uint8_t> rgb,
                                  std::uint32_t width, std::uint32_t height) {
  const std::size_t count = static_cast<std::size_t>(width) * height;
  std::vector<std::uint8_t> luma(count);
  const std::uint8_t* src = rgb.data();
  for (std::size_t i = 0; i < count; ++i, src += 3) {
    luma[i] = static_cast<std::uint8_t>(
        (77U * src[0] + 150U * src[1] + 29U * src[2] + 128U) >> 8U);
  }
  return luma;
}

std::uint32_t strip_count_for_width(std::uint32_t width) noexcept {
  return width >= 80U ? 5U : (width >= 32U ? 3U : 1U);
}

std::uint32_t row_capped_diff(const std::uint8_t* row_a,
                              const std::uint8_t* row_b, std::uint32_t x0,
                              std::uint32_t x1) noexcept {
  std::uint32_t row_sum = 0;
  for (std::uint32_t x = x0; x < x1; ++x) {
    row_sum += static_cast<std::uint32_t>(capped_diff(row_a[x], row_b[x]));
  }
  return row_sum;
}

template <std::uint32_t kMaxSamples>
std::uint32_t fill_sampled_rows(
    std::uint32_t rows, std::array<std::uint32_t, kMaxSamples>& out) noexcept {
  if (rows <= kMaxSamples) {
    for (std::uint32_t i = 0; i < rows; ++i) out[i] = i;
    return rows;
  }
  for (std::uint32_t i = 0; i < kMaxSamples; ++i) {
    const std::uint32_t lo = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(i) * rows) / kMaxSamples);
    const std::uint32_t hi = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(i + 1U) * rows) / kMaxSamples);
    const std::uint32_t span = hi - lo;
    if (span <= 1U) {
      out[i] = lo;
    } else {
      // Quadratic Weyl hash avoids linear aliasing with periodic row patterns.
      const std::uint32_t hash =
          static_cast<std::uint32_t>(i * i * 2654435761U + i * 2246822519U) >>
          16U;
      out[i] = lo + static_cast<std::uint32_t>(
                        (static_cast<std::uint64_t>(hash) * span) >> 16U);
    }
  }
  return kMaxSamples;
}

void build_coarse(std::span<const std::uint8_t> luma, std::uint32_t width,
                  std::uint32_t coarse_w, std::uint32_t height,
                  std::vector<std::uint8_t>& out) {
  out.resize(static_cast<std::size_t>(coarse_w) * height * 2U);
  std::array<std::uint32_t, 65> bx{};
  for (std::uint32_t cx = 0; cx <= coarse_w; ++cx) {
    bx[cx] = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(cx) * width) / coarse_w);
  }
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::uint8_t* row = luma.data() + static_cast<std::size_t>(y) * width;
    std::uint8_t* dst =
        out.data() + static_cast<std::size_t>(y) * coarse_w * 2U;
    for (std::uint32_t cx = 0; cx < coarse_w; ++cx) {
      const std::size_t dst_idx = static_cast<std::size_t>(cx) * 2U;
      const std::uint32_t x0 = bx[cx];
      const std::uint32_t x1 = bx[cx + 1U];
      const std::uint32_t count = x1 - x0;
      if (count <= 1U) {
        dst[dst_idx] = row[x0];
        dst[dst_idx + 1U] = 128U;
        continue;
      }
      const std::uint32_t xm = x0 + count / 2U;
      const std::uint32_t cnt_l = xm - x0;
      const std::uint32_t cnt_r = x1 - xm;
      std::uint32_t sum_l = 0;
      for (std::uint32_t x = x0; x < xm; ++x) sum_l += row[x];
      std::uint32_t sum_r = 0;
      for (std::uint32_t x = xm; x < x1; ++x) sum_r += row[x];
      const auto mean =
          static_cast<std::uint8_t>((sum_l + sum_r + count / 2U) / count);
      const int mean_l = static_cast<int>((sum_l + cnt_l / 2U) / cnt_l);
      const int mean_r = static_cast<int>((sum_r + cnt_r / 2U) / cnt_r);
      const auto signed_grad = static_cast<std::uint8_t>(
          std::clamp(128 + (mean_r - mean_l) / 2, 0, 255));
      dst[dst_idx] = mean;
      dst[dst_idx + 1U] = signed_grad;
    }
  }
}

void build_vgrad_prefix(std::span<const std::uint8_t> luma, std::uint32_t width,
                        std::uint32_t height, std::uint32_t num_strips,
                        std::vector<std::uint64_t>& prefix) {
  prefix.assign(static_cast<std::size_t>(height) * num_strips, 0);
  std::array<std::uint32_t, 5> strip_x0{};
  std::array<std::uint32_t, 5> strip_x1{};
  for (std::uint32_t s = 0; s < num_strips; ++s) {
    strip_x0[s] = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(s) * width) / num_strips);
    strip_x1[s] = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(s + 1U) * width) / num_strips);
  }
  for (std::uint32_t y = 1; y < height; ++y) {
    const std::uint8_t* row = luma.data() + static_cast<std::size_t>(y) * width;
    const std::uint8_t* prev = row - width;
    const std::size_t dst = static_cast<std::size_t>(y) * num_strips;
    const std::size_t src = static_cast<std::size_t>(y - 1U) * num_strips;
    for (std::uint32_t s = 0; s < num_strips; ++s) {
      std::uint32_t row_grad = 0;
      for (std::uint32_t x = strip_x0[s]; x < strip_x1[s]; ++x) {
        row_grad += static_cast<std::uint32_t>(deadband_diff(row[x], prev[x]));
      }
      prefix[dst + s] = prefix[src + s] + row_grad;
    }
  }
}

double diff_zero(std::span<const std::uint8_t> a,
                 std::span<const std::uint8_t> b, std::uint32_t width,
                 std::uint32_t height) {
  std::uint64_t sum = 0;
  for (std::uint32_t r = 0; r < height; ++r) {
    const std::size_t offset = static_cast<std::size_t>(r) * width;
    sum += row_capped_diff(a.data() + offset, b.data() + offset, 0U, width);
  }
  const double denom =
      static_cast<double>(height) * static_cast<double>(width) * 255.0;
  return static_cast<double>(sum) / denom;
}

struct OverlapScore {
  double error{std::numeric_limits<double>::infinity()};
  bool textured{false};
};

OverlapScore score_overlap(std::span<const std::uint8_t> a,
                           std::span<const std::uint64_t> a_prefix,
                           std::span<const std::uint8_t> b,
                           std::span<const std::uint64_t> b_prefix,
                           std::uint32_t width, std::uint32_t height,
                           std::uint32_t num_strips, std::uint32_t displacement,
                           bool reverse, bool full_rows = false) {
  const std::uint32_t rows = height - displacement;
  if (rows < 2U) return {};
  const std::uint32_t a_row0 = reverse ? 0U : displacement;
  const std::uint32_t b_row0 = reverse ? displacement : 0U;
  const std::size_t a_lo = static_cast<std::size_t>(a_row0) * num_strips;
  const std::size_t a_hi =
      static_cast<std::size_t>(a_row0 + rows - 1U) * num_strips;
  const std::size_t b_lo = static_cast<std::size_t>(b_row0) * num_strips;
  const std::size_t b_hi =
      static_cast<std::size_t>(b_row0 + rows - 1U) * num_strips;

  std::array<std::uint32_t, 5> strip_x0{};
  std::array<std::uint32_t, 5> strip_x1{};
  std::array<double, 5> strip_vgrad{};
  double max_vgrad = 0.0;
  for (std::uint32_t s = 0; s < num_strips; ++s) {
    strip_x0[s] = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(s) * width) / num_strips);
    strip_x1[s] = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(s + 1U) * width) / num_strips);
    const std::uint32_t strip_w = strip_x1[s] - strip_x0[s];
    const double grad_denom = static_cast<double>(rows - 1U) * strip_w * 255.0;
    const std::uint64_t grad_a = a_prefix[a_hi + s] - a_prefix[a_lo + s];
    const std::uint64_t grad_b = b_prefix[b_hi + s] - b_prefix[b_lo + s];
    const double vgrad = std::min(static_cast<double>(grad_a) / grad_denom,
                                  static_cast<double>(grad_b) / grad_denom);
    strip_vgrad[s] = vgrad;
    max_vgrad = std::max(max_vgrad, vgrad);
  }

  std::array<std::uint32_t, 5> textured_strips{};
  std::size_t textured_count = 0;
  for (std::uint32_t s = 0; s < num_strips; ++s) {
    if (strip_vgrad[s] >= kMinVerticalGradient &&
        strip_vgrad[s] >= 0.25 * max_vgrad) {
      textured_strips[textured_count++] = s;
    }
  }
  if (textured_count == 0U) return {0.0, false};

  const bool use_all_rows = full_rows || rows <= kMaxSampledFineRows;
  std::array<std::uint32_t, kMaxSampledFineRows> sampled_buf{};
  const std::uint32_t sample_count =
      use_all_rows ? rows
                   : fill_sampled_rows<kMaxSampledFineRows>(rows, sampled_buf);
  std::array<double, 5> textured_err{};
  for (std::size_t ti = 0; ti < textured_count; ++ti) {
    const std::uint32_t s = textured_strips[ti];
    const std::uint32_t x0 = strip_x0[s];
    const std::uint32_t x1 = strip_x1[s];
    const std::uint32_t strip_w = x1 - x0;
    std::uint64_t err_sum = 0;
    const auto accumulate_row = [&](std::uint32_t r) {
      const std::uint8_t* row_a =
          a.data() + static_cast<std::size_t>(a_row0 + r) * width;
      const std::uint8_t* row_b =
          b.data() + static_cast<std::size_t>(b_row0 + r) * width;
      err_sum += row_capped_diff(row_a, row_b, x0, x1);
    };
    if (use_all_rows) {
      for (std::uint32_t r = 0; r < rows; ++r) accumulate_row(r);
    } else {
      for (std::uint32_t i = 0; i < sample_count; ++i) {
        accumulate_row(sampled_buf[i]);
      }
    }
    textured_err[ti] = static_cast<double>(err_sum) /
                       (static_cast<double>(sample_count) * strip_w * 255.0);
  }

  std::sort(textured_err.begin(),
            textured_err.begin() + static_cast<std::ptrdiff_t>(textured_count));
  std::size_t keep = textured_count;
  if (textured_count >= 5U)
    keep = 3U;
  else if (textured_count >= 3U)
    keep = textured_count - 1U;

  double total = 0.0;
  for (std::size_t i = 0; i < keep; ++i) total += textured_err[i];
  return {total / static_cast<double>(keep), true};
}

double coarse_error(std::span<const std::uint8_t> a,
                    std::span<const std::uint8_t> b,
                    std::uint32_t coarse_stride, std::uint32_t cd, bool reverse,
                    std::span<const std::uint32_t> sampled_rows) {
  if (sampled_rows.empty()) return std::numeric_limits<double>::infinity();
  const std::uint32_t a_row0 = reverse ? 0U : cd;
  const std::uint32_t b_row0 = reverse ? cd : 0U;
  std::uint64_t sum = 0;
  for (const std::uint32_t r : sampled_rows) {
    const std::uint8_t* row_a =
        a.data() + static_cast<std::size_t>(a_row0 + r) * coarse_stride;
    const std::uint8_t* row_b =
        b.data() + static_cast<std::size_t>(b_row0 + r) * coarse_stride;
    sum += row_capped_diff(row_a, row_b, 0U, coarse_stride);
  }
  return static_cast<double>(sum) /
         (static_cast<double>(sampled_rows.size()) *
          static_cast<double>(coarse_stride) * 255.0);
}

std::vector<std::uint32_t> select_coarse_peaks(std::span<const double> errors,
                                               std::uint32_t min_cd,
                                               std::uint32_t max_cd,
                                               std::size_t limit) {
  if (min_cd > max_cd) return {};
  std::vector<std::pair<double, std::uint32_t>> minima;
  for (std::uint32_t cd = min_cd; cd <= max_cd; ++cd) {
    const double cur = errors[cd];
    const bool left_ok = (cd == min_cd) || (cur <= errors[cd - 1U]);
    const bool right_ok = (cd == max_cd) || (cur <= errors[cd + 1U]);
    if (left_ok && right_ok) minima.emplace_back(cur, cd);
  }
  std::sort(minima.begin(), minima.end(), [](const auto& lhs, const auto& rhs) {
    return lhs.first != rhs.first ? lhs.first < rhs.first
                                  : lhs.second < rhs.second;
  });
  std::vector<std::uint32_t> selected;
  for (const auto& [err, cd] : minima) {
    (void)err;
    const bool suppressed = std::any_of(
        selected.begin(), selected.end(), [cd](std::uint32_t picked) {
          const std::uint32_t dist = cd > picked ? cd - picked : picked - cd;
          return dist <= 1U;
        });
    if (suppressed) continue;
    selected.push_back(cd);
    if (selected.size() >= limit) break;
  }
  return selected;
}

}  // namespace

ScrollStitcher::ScrollStitcher(ScrollStitcherConfig config) : config_(config) {}

void ScrollStitcher::reset() noexcept {
  width_ = frame_height_ = 0;
  sequence_ = 0;
  previous_.clear();
  output_.clear();
  anchor_luma_.clear();
  anchor_coarse_.clear();
  anchor_vgrad_prefix_.clear();
  last_seen_luma_.clear();
  last_seen_vgrad_prefix_.clear();
  num_strips_ = 1;
  coarse_width_ = 0;
  stable_frames_ = 0;
  pending_rgb_.clear();
  pending_displacement_ = 0;
}

double ScrollStitcher::error(std::span<const std::uint8_t> next,
                             std::uint32_t displacement, bool reverse,
                             double give_up_at) const {
  const auto rows = frame_height_ - displacement;
  const auto stride = static_cast<std::size_t>(width_) * 3;
  const auto previous_row = reverse ? 0U : displacement;
  const auto next_row = reverse ? displacement : 0U;
  const auto count = static_cast<std::size_t>(rows) * stride;
  // The exact integer sum fits in 64 bits for any frame the limits admit, and
  // converts to the same long double the previous accumulator produced.
  const auto normalized = [&](std::uint64_t sum) {
    return static_cast<double>(
        static_cast<long double>(sum) /
        (static_cast<long double>(count) * 255.0L * 255.0L));
  };
  const auto* before =
      previous_.data() + static_cast<std::size_t>(previous_row) * stride;
  const auto* after = next.data() + static_cast<std::size_t>(next_row) * stride;
  std::uint64_t sum = 0;
  for (std::uint32_t row = 0; row < rows; ++row) {
    std::int64_t row_sum = 0;
    for (std::uint32_t pixel = 0; pixel < width_; ++pixel) {
      for (int channel = 0; channel < 3; ++channel, ++before, ++after) {
        const int delta = static_cast<int>(*before) - static_cast<int>(*after);
        row_sum += static_cast<std::int64_t>(delta) * delta;
      }
    }
    sum += static_cast<std::uint64_t>(row_sum);
    // The sum only grows, so this candidate can no longer beat the best one.
    if (normalized(sum) >= give_up_at)
      return std::numeric_limits<double>::infinity();
  }
  return normalized(sum);
}

bool ScrollStitcher::append_output_rows(
    std::span<const std::uint8_t> packed_rgb, std::uint32_t displacement) {
  const auto stride = static_cast<std::size_t>(width_) * 3U;
  const auto new_height =
      static_cast<std::uint64_t>(output_.size() / stride) + displacement;
  const auto new_bytes = new_height * width_ * 3U;
  if (new_height * width_ > config_.maximum_pixels ||
      new_bytes > config_.maximum_bytes ||
      new_bytes > std::numeric_limits<std::size_t>::max())
    return false;

  output_.insert(
      output_.end(),
      packed_rgb.end() - static_cast<std::ptrdiff_t>(displacement * stride),
      packed_rgb.end());
  return true;
}

StitchUpdate ScrollStitcher::commit_rows(
    std::span<const std::uint8_t> packed_rgb, std::uint32_t displacement,
    std::vector<std::uint8_t> next_luma, std::vector<std::uint8_t> next_coarse,
    std::vector<std::uint64_t> next_vgrad_prefix) {
  if (!append_output_rows(packed_rgb, displacement))
    return {StitchResult::size_limit, 0};

  anchor_luma_ = std::move(next_luma);
  anchor_coarse_ = std::move(next_coarse);
  anchor_vgrad_prefix_ = std::move(next_vgrad_prefix);
  stable_frames_ = 0;
  pending_rgb_.clear();
  pending_displacement_ = 0;
  return {StitchResult::appended, displacement};
}

StitchUpdate ScrollStitcher::add_passive(std::span<const std::uint8_t> rgb,
                                         std::uint64_t sequence) {
  const std::uint32_t min_overlap = passive_min_overlap(config_, frame_height_);
  const std::uint32_t min_d = kPassiveMinDisplacement;
  const std::uint32_t max_displacement = frame_height_ - min_overlap;

  auto current_luma = to_luma(rgb, width_, frame_height_);
  std::vector<std::uint64_t> current_vgrad_prefix;
  build_vgrad_prefix(current_luma, width_, frame_height_, num_strips_,
                     current_vgrad_prefix);

  const OverlapScore motion_score = score_overlap(
      last_seen_luma_, last_seen_vgrad_prefix_, current_luma,
      current_vgrad_prefix, width_, frame_height_, num_strips_, 0, false, true);
  const double motion_diff =
      motion_score.textured
          ? motion_score.error
          : diff_zero(last_seen_luma_, current_luma, width_, frame_height_);
  if (motion_diff <= kPassiveUnchangedError)
    ++stable_frames_;
  else
    stable_frames_ = 0;
  last_seen_luma_ = current_luma;
  last_seen_vgrad_prefix_ = current_vgrad_prefix;
  sequence_ = sequence;

  const OverlapScore zero = score_overlap(
      anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
      width_, frame_height_, num_strips_, 0, false, true);
  const double zero_diff = zero.textured ? zero.error
                                         : diff_zero(anchor_luma_, current_luma,
                                                     width_, frame_height_);
  if (zero_diff <= kPassiveUnchangedError) {
    pending_rgb_.clear();
    pending_displacement_ = 0;
    return {StitchResult::unchanged, 0};
  }

  std::vector<std::uint8_t> current_coarse;
  build_coarse(current_luma, width_, coarse_width_, frame_height_,
               current_coarse);

  const std::uint32_t coarse_stride = coarse_width_ * 2U;
  std::vector<double> coarse_fwd_err(
      static_cast<std::size_t>(max_displacement) + 1U,
      std::numeric_limits<double>::infinity());
  std::vector<double> coarse_rev_err(
      static_cast<std::size_t>(max_displacement) + 1U,
      std::numeric_limits<double>::infinity());
  std::array<std::uint32_t, kMaxSampledCoarseRows> coarse_rows_buf{};
  for (std::uint32_t d = min_d; d <= max_displacement; ++d) {
    const std::uint32_t sample_count = fill_sampled_rows<kMaxSampledCoarseRows>(
        frame_height_ - d, coarse_rows_buf);
    const std::span<const std::uint32_t> sampled(coarse_rows_buf.data(),
                                                 sample_count);
    coarse_fwd_err[d] = coarse_error(anchor_coarse_, current_coarse,
                                     coarse_stride, d, false, sampled);
    coarse_rev_err[d] = coarse_error(anchor_coarse_, current_coarse,
                                     coarse_stride, d, true, sampled);
  }
  const auto fwd_peaks = select_coarse_peaks(
      coarse_fwd_err, min_d, max_displacement, kMaxForwardCoarsePeaks);
  const auto rev_peaks = select_coarse_peaks(
      coarse_rev_err, min_d, max_displacement, kMaxReverseCoarsePeaks);

  std::vector<bool> eval_fwd(static_cast<std::size_t>(max_displacement) + 1U,
                             false);
  std::vector<bool> eval_rev(static_cast<std::size_t>(max_displacement) + 1U,
                             false);
  const std::uint32_t low_end = std::min(max_displacement, 4U);
  for (std::uint32_t d = min_d; d <= low_end; ++d) {
    eval_fwd[d] = true;
    eval_rev[d] = true;
  }
  const auto mark_band = [&](std::vector<bool>& mask, std::uint32_t cd) {
    const std::uint32_t lo = cd > 1U ? std::max(min_d, cd - 1U) : min_d;
    const std::uint32_t hi = std::min(max_displacement, cd + 1U);
    for (std::uint32_t d = lo; d <= hi; ++d) mask[d] = true;
  };
  for (const std::uint32_t cd : fwd_peaks) mark_band(eval_fwd, cd);
  for (const std::uint32_t cd : rev_peaks) mark_band(eval_rev, cd);

  struct Candidate {
    std::uint32_t d{};
    double error{};
  };
  std::vector<Candidate> fwd_candidates;
  bool has_best_fwd = false;
  Candidate best_fwd{};
  for (std::uint32_t d = min_d; d <= max_displacement; ++d) {
    if (!eval_fwd[d]) continue;
    const OverlapScore s = score_overlap(
        anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
        width_, frame_height_, num_strips_, d, false);
    if (!s.textured) continue;
    fwd_candidates.push_back({d, s.error});
    if (!has_best_fwd || s.error < best_fwd.error) {
      has_best_fwd = true;
      best_fwd = {d, s.error};
    }
  }

  bool has_second_fwd = false;
  Candidate second_fwd{};
  if (has_best_fwd) {
    for (const auto& c : fwd_candidates) {
      const std::uint32_t dist =
          c.d > best_fwd.d ? c.d - best_fwd.d : best_fwd.d - c.d;
      if (dist <= 4U) continue;
      if (!has_second_fwd || c.error < second_fwd.error) {
        has_second_fwd = true;
        second_fwd = c;
      }
    }
  }

  bool has_best_rev = false;
  Candidate best_rev{};
  for (std::uint32_t d = min_d; d <= max_displacement; ++d) {
    if (!eval_rev[d]) continue;
    const OverlapScore s = score_overlap(
        anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
        width_, frame_height_, num_strips_, d, true);
    if (!s.textured) continue;
    if (!has_best_rev || s.error < best_rev.error) {
      has_best_rev = true;
      best_rev = {d, s.error};
    }
  }

  if (has_best_fwd && best_fwd.error <= kPassiveMaxError &&
      frame_height_ - best_fwd.d > kMaxSampledFineRows) {
    const OverlapScore full = score_overlap(
        anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
        width_, frame_height_, num_strips_, best_fwd.d, false, true);
    if (full.textured)
      best_fwd.error = full.error;
    else
      has_best_fwd = false;
  }
  if (has_best_rev && best_rev.error <= kPassiveMaxError &&
      frame_height_ - best_rev.d > kMaxSampledFineRows) {
    const OverlapScore full = score_overlap(
        anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
        width_, frame_height_, num_strips_, best_rev.d, true, true);
    if (full.textured)
      best_rev.error = full.error;
    else
      has_best_rev = false;
  }

  const bool rev_valid =
      has_best_rev && best_rev.error <= kPassiveMaxError &&
      best_rev.error < 0.45 * zero_diff &&
      (!has_best_fwd || best_rev.error < 0.55 * best_fwd.error);
  if (rev_valid) {
    pending_rgb_.clear();
    pending_displacement_ = 0;
    return {StitchResult::reverse, best_rev.d};
  }

  if (has_best_fwd && has_second_fwd && best_fwd.error <= kPassiveMaxError &&
      best_fwd.error < 0.45 * zero_diff &&
      (!has_best_rev || best_fwd.error < 0.55 * best_rev.error) &&
      best_fwd.error >= 0.55 * second_fwd.error &&
      frame_height_ - second_fwd.d > kMaxSampledFineRows) {
    const OverlapScore full_second = score_overlap(
        anchor_luma_, anchor_vgrad_prefix_, current_luma, current_vgrad_prefix,
        width_, frame_height_, num_strips_, second_fwd.d, false, true);
    if (full_second.textured)
      second_fwd.error = full_second.error;
    else
      has_second_fwd = false;
  }

  const bool fwd_valid =
      has_best_fwd && best_fwd.error <= kPassiveMaxError &&
      best_fwd.error < 0.45 * zero_diff &&
      (!has_second_fwd || best_fwd.error < 0.55 * second_fwd.error) &&
      (!has_best_rev || best_fwd.error < 0.55 * best_rev.error);
  if (!fwd_valid) {
    pending_rgb_.clear();
    pending_displacement_ = 0;
    if (zero.textured && zero.error < 0.015 &&
        (!has_best_fwd || best_fwd.error >= zero.error) &&
        (!has_best_rev || best_rev.error >= zero.error)) {
      return {StitchResult::unchanged, 0};
    }
    return {StitchResult::bad_match, 0};
  }

  const std::uint32_t checkpoint_d =
      std::clamp((frame_height_ * 45U) / 100U, min_d, max_displacement);
  if (stable_frames_ >= kPassiveSettleFrames || best_fwd.d >= checkpoint_d) {
    return commit_rows(rgb, best_fwd.d, std::move(current_luma),
                       std::move(current_coarse),
                       std::move(current_vgrad_prefix));
  }

  pending_rgb_.assign(rgb.begin(), rgb.end());
  pending_displacement_ = best_fwd.d;
  return {StitchResult::settling, best_fwd.d};
}

StitchUpdate ScrollStitcher::flush_pending() {
  if (config_.mode != ScrollCaptureMode::passive ||
      pending_displacement_ == 0 || pending_rgb_.empty() || width_ == 0 ||
      frame_height_ == 0) {
    return {StitchResult::unchanged, 0};
  }
  const std::uint32_t displacement = pending_displacement_;
  std::vector<std::uint8_t> rgb = std::move(pending_rgb_);
  pending_rgb_.clear();
  pending_displacement_ = 0;
  if (!append_output_rows(rgb, displacement))
    return {StitchResult::size_limit, 0};
  return {StitchResult::appended, displacement};
}

StitchUpdate ScrollStitcher::add(std::span<const std::uint8_t> rgb,
                                 std::uint32_t width, std::uint32_t height,
                                 std::uint64_t sequence) {
  std::uint64_t bytes = 0;
  if (!byte_count(width, height, bytes) || rgb.size() != bytes ||
      config_.minimum_overlap == 0 || config_.minimum_overlap >= height)
    return {StitchResult::invalid, 0};
  if (config_.mode == ScrollCaptureMode::passive) {
    const std::uint32_t min_overlap = passive_min_overlap(config_, height);
    if (min_overlap >= height || kPassiveMinDisplacement > height - min_overlap)
      return {StitchResult::invalid, 0};
  }
  if (!output_.empty() && sequence <= sequence_)
    return {StitchResult::stale, 0};
  if (output_.empty()) {
    if (static_cast<std::uint64_t>(width) * height > config_.maximum_pixels ||
        bytes > config_.maximum_bytes)
      return {StitchResult::size_limit, 0};
    width_ = width;
    frame_height_ = height;
    sequence_ = sequence;
    output_.assign(rgb.begin(), rgb.end());
    if (config_.mode == ScrollCaptureMode::passive) {
      anchor_luma_ = to_luma(rgb, width, height);
      num_strips_ = strip_count_for_width(width);
      build_vgrad_prefix(anchor_luma_, width, height, num_strips_,
                         anchor_vgrad_prefix_);
      coarse_width_ = std::min(width, 64U);
      build_coarse(anchor_luma_, width, coarse_width_, height, anchor_coarse_);
      last_seen_luma_ = anchor_luma_;
      last_seen_vgrad_prefix_ = anchor_vgrad_prefix_;
      stable_frames_ = 0;
      pending_rgb_.clear();
      pending_displacement_ = 0;
    } else {
      previous_ = output_;
    }
    return {StitchResult::started, 0};
  }
  if (width != width_ || height != frame_height_)
    return {StitchResult::invalid, 0};

  if (config_.mode == ScrollCaptureMode::passive)
    return add_passive(rgb, sequence);

  double best = error(rgb, 0, false);
  if (best <= config_.maximum_normalized_error) {
    sequence_ = sequence;
    previous_.assign(rgb.begin(), rgb.end());
    return {StitchResult::unchanged, 0};
  }
  double forward_error = std::numeric_limits<double>::infinity();
  double reverse_error = forward_error;
  std::uint32_t forward = 0, reverse = 0;
  const auto maximum_displacement = height - config_.minimum_overlap;
  for (std::uint32_t d = 1; d <= maximum_displacement; ++d) {
    const auto f = error(rgb, d, false, forward_error);
    if (f < forward_error) {
      forward_error = f;
      forward = d;
    }
    const auto r = error(rgb, d, true, reverse_error);
    if (r < reverse_error) {
      reverse_error = r;
      reverse = d;
    }
  }
  if (reverse_error <= config_.maximum_normalized_error &&
      reverse_error < forward_error)
    return {StitchResult::reverse, reverse};
  if (forward_error > config_.maximum_normalized_error)
    return {StitchResult::bad_match, 0};

  const auto new_height =
      static_cast<std::uint64_t>(output_.size() /
                                 (static_cast<std::size_t>(width_) * 3)) +
      forward;
  const auto new_bytes = new_height * width_ * 3U;
  if (new_height * width_ > config_.maximum_pixels ||
      new_bytes > config_.maximum_bytes ||
      new_bytes > std::numeric_limits<std::size_t>::max())
    return {StitchResult::size_limit, 0};
  const auto stride = static_cast<std::size_t>(width_) * 3;
  output_.insert(output_.end(),
                 rgb.end() - static_cast<std::ptrdiff_t>(forward * stride),
                 rgb.end());
  previous_.assign(rgb.begin(), rgb.end());
  sequence_ = sequence;
  return {StitchResult::appended, forward};
}

std::uint32_t ScrollStitcher::height() const noexcept {
  return width_ == 0
             ? 0
             : static_cast<std::uint32_t>(
                   output_.size() / (static_cast<std::size_t>(width_) * 3));
}

}  // namespace kvmux
