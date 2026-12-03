#include "app/scroll_stitcher.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
std::vector<std::uint8_t> image(std::uint32_t width, std::uint32_t first,
                                std::uint32_t rows) {
  std::vector<std::uint8_t> result;
  for (std::uint32_t y = first; y < first + rows; ++y)
    for (std::uint32_t x = 0; x < width; ++x) {
      result.push_back(static_cast<std::uint8_t>((y * 17 + x * 29) & 255));
      result.push_back(static_cast<std::uint8_t>((y * 41 + x * 7) & 255));
      result.push_back(static_cast<std::uint8_t>((y * 11 + x * 53) & 255));
    }
  return result;
}

std::vector<std::uint8_t> textured_page(std::uint32_t width,
                                        std::uint32_t first,
                                        std::uint32_t rows) {
  std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * rows * 3U,
                                   245);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t y = first + ly;
    const std::uint32_t line = y / 14U;
    const std::uint32_t in_line = y % 14U;
    const std::uint32_t hash = (line * 2654435761U) ^ (line >> 3U);
    const std::uint32_t margin_l = 8U + (hash % 16U);
    const std::uint32_t margin_r = width - 18U - ((hash >> 4U) % 24U);
    for (std::uint32_t x = 0; x < width; ++x) {
      std::uint8_t r = 244, g = 246, b = 248;
      if (in_line >= 3U && in_line <= 10U && x >= margin_l && x < margin_r) {
        const std::uint32_t cell = x / 6U;
        const std::uint32_t cell_hash =
            ((line + 17U) * 73856093U) ^ (cell * 19349663U);
        const bool ink =
            ((cell_hash >> (in_line & 7U)) & 3U) != 0U && (x % 6U) < 4U;
        if (ink) {
          r = static_cast<std::uint8_t>(24U + (cell_hash & 31U));
          g = static_cast<std::uint8_t>(30U + ((cell_hash >> 5U) & 31U));
          b = static_cast<std::uint8_t>(40U + ((cell_hash >> 10U) & 63U));
        }
      }
      if (in_line == 0U && (line % 5U) == 0U && x >= 8U && x + 16U < width) {
        r = 185;
        g = 195;
        b = 205;
      }
      const std::size_t idx = (static_cast<std::size_t>(ly) * width + x) * 3U;
      result[idx] = r;
      result[idx + 1U] = g;
      result[idx + 2U] = b;
    }
  }
  return result;
}

void add_noise(std::vector<std::uint8_t>& rgb, std::uint32_t seed) {
  for (std::size_t i = 0; i < rgb.size(); ++i) {
    const std::uint32_t h =
        (static_cast<std::uint32_t>(i) * 1664525U + seed * 1013904223U) >> 24U;
    const int delta = static_cast<int>(h % 7U) - 3;
    const int v = std::clamp(static_cast<int>(rgb[i]) + delta, 0, 255);
    rgb[i] = static_cast<std::uint8_t>(v);
  }
}

void draw_fixed_scrollbar_and_cursor(std::vector<std::uint8_t>& rgb,
                                     std::uint32_t width, std::uint32_t height,
                                     bool cursor_on) {
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = width - 12U; x < width; ++x) {
      const bool thumb =
          y >= 18U && y < 52U && x >= width - 10U && x < width - 2U;
      const std::size_t idx = (static_cast<std::size_t>(y) * width + x) * 3U;
      rgb[idx] = thumb ? 110 : 228;
      rgb[idx + 1U] = thumb ? 116 : 230;
      rgb[idx + 2U] = thumb ? 124 : 234;
    }
  }
  if (cursor_on) {
    for (std::uint32_t y = 30U; y < 44U && y < height; ++y) {
      for (std::uint32_t x = 40U; x < 46U && x < width; ++x) {
        const std::size_t idx = (static_cast<std::size_t>(y) * width + x) * 3U;
        rgb[idx] = 20;
        rgb[idx + 1U] = 20;
        rgb[idx + 2U] = 20;
      }
    }
  }
}

std::vector<std::uint8_t> periodic_page(std::uint32_t width,
                                        std::uint32_t first,
                                        std::uint32_t rows) {
  std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * rows * 3U,
                                   240);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t py = (first + ly) % 16U;
    for (std::uint32_t x = 0; x < width; ++x) {
      const bool bar = py >= 4U && py < 10U && ((x / 8U) % 2U == 0U);
      const std::uint8_t v = bar ? 40 : 240;
      const std::size_t idx = (static_cast<std::size_t>(ly) * width + x) * 3U;
      result[idx] = v;
      result[idx + 1U] = v;
      result[idx + 2U] = v;
    }
  }
  return result;
}

std::vector<std::uint8_t> repeating_textured_page(std::uint32_t width,
                                                  std::uint32_t first,
                                                  std::uint32_t rows,
                                                  std::uint32_t period) {
  auto full = textured_page(width, 0, period);
  const std::size_t row_bytes = static_cast<std::size_t>(width) * 3U;
  std::vector<std::uint8_t> result(static_cast<std::size_t>(rows) * row_bytes);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t src_y = (first + ly) % period;
    std::copy_n(full.data() + static_cast<std::size_t>(src_y) * row_bytes,
                row_bytes,
                result.data() + static_cast<std::size_t>(ly) * row_bytes);
  }
  return result;
}

std::vector<std::uint8_t> antisymmetric_pairs_page(std::uint32_t width,
                                                   std::uint32_t first,
                                                   std::uint32_t rows) {
  std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * rows * 3U,
                                   128);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t gy = first + ly;
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::uint32_t bx = x / 2U;
      const std::uint32_t h =
          ((gy * 2654435761U) ^ (bx * 2246822519U) ^ (gy >> 2U)) >> 16U;
      const std::uint8_t v = static_cast<std::uint8_t>(20U + (h % 216U));
      const std::uint8_t px =
          (x % 2U == 0U) ? v : static_cast<std::uint8_t>(255U - v);
      const std::size_t idx = (static_cast<std::size_t>(ly) * width + x) * 3U;
      result[idx] = px;
      result[idx + 1U] = px;
      result[idx + 2U] = px;
    }
  }
  return result;
}

std::vector<std::uint8_t> thin_lines_page(std::uint32_t width,
                                          std::uint32_t first,
                                          std::uint32_t rows) {
  std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * rows * 3U,
                                245);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t y = first + ly;
    if ((y % 16U) == 6U || (y % 16U) == 7U) {
      const std::uint32_t blk = y / 16U;
      const std::uint32_t h = (blk * 2654435761U) ^ (blk >> 3U);
      const std::uint32_t len = std::min<std::uint32_t>(width / 3U, 120U);
      const std::uint32_t x0 = 16U + (h % (width - len - 32U));
      for (std::uint32_t x = x0; x < x0 + len; ++x) {
        const std::size_t idx = (static_cast<std::size_t>(ly) * width + x) * 3U;
        rgb[idx] = 20;
        rgb[idx + 1U] = 20;
        rgb[idx + 2U] = 20;
      }
    }
  }
  return rgb;
}

std::vector<std::uint8_t> signed_pairs_page(std::uint32_t width,
                                            std::uint32_t first,
                                            std::uint32_t rows) {
  std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * rows * 3U);
  for (std::uint32_t ly = 0; ly < rows; ++ly) {
    const std::uint32_t gy = first + ly;
    for (std::uint32_t x = 0; x < width; ++x) {
      const std::uint32_t bx = x / 2U;
      std::uint32_t h = (gy * 2654435761U) ^ (bx * 2246822519U);
      h ^= h >> 13U;
      h *= 1274126177U;
      h ^= h >> 16U;
      const bool flip = (h & 1U) != 0U;
      const std::uint8_t px =
          ((x & 1U) == 0U) ? (flip ? 223 : 32) : (flip ? 32 : 223);
      const std::size_t idx = (static_cast<std::size_t>(ly) * width + x) * 3U;
      rgb[idx] = px;
      rgb[idx + 1U] = px;
      rgb[idx + 2U] = px;
    }
  }
  return rgb;
}

bool check(bool value, const char* text) {
  if (!value) std::cerr << text << '\n';
  return value;
}
}  // namespace

int main() {
  using namespace kvmux;
  bool ok = true;
  ScrollStitcher stitch({.minimum_overlap = 3,
                         .maximum_normalized_error = 0.0,
                         .maximum_pixels = 1000,
                         .maximum_bytes = 3000});
  auto a = image(5, 0, 8), b = image(5, 3, 8), reverse = image(5, 1, 8),
       bad = image(5, 30, 8);
  ok &= check(stitch.add(a, 5, 8, 1).result == StitchResult::started, "start");
  ok &= check(stitch.add(a, 5, 8, 2).result == StitchResult::unchanged,
              "unchanged");
  auto update = stitch.add(b, 5, 8, 3);
  ok &=
      check(update.result == StitchResult::appended && update.displacement == 3,
            "append displacement");
  ok &= check(
      stitch.width() == 5 && stitch.height() == 11 &&
          std::vector<std::uint8_t>(stitch.pixels().begin(),
                                    stitch.pixels().end()) == image(5, 0, 11),
      "ordered pixels");
  ok &= check(stitch.add(reverse, 5, 8, 4).result == StitchResult::reverse,
              "reverse");
  ok &= check(stitch.height() == 11, "reverse preserves output");
  ok &= check(stitch.add(b, 5, 8, 3).result == StitchResult::stale, "stale");
  ok &= check(stitch.add(bad, 5, 8, 5).result == StitchResult::bad_match,
              "bad match");
  ok &=
      check(stitch.add(image(4, 0, 8), 4, 8, 6).result == StitchResult::invalid,
            "width stability");

  ScrollStitcher bounded({.minimum_overlap = 3,
                          .maximum_normalized_error = 0.0,
                          .maximum_pixels = 50,
                          .maximum_bytes = 1000});
  ok &= check(bounded.add(a, 5, 8, 1).result == StitchResult::started,
              "bounded start");
  ok &= check(bounded.add(b, 5, 8, 2).result == StitchResult::size_limit,
              "pixel cap");
  ok &= check(bounded.height() == 8, "cap preserves output");

  constexpr std::uint32_t kWidth = 160;
  constexpr std::uint32_t kHeight = 120;
  ScrollStitcherConfig passive_cfg;
  passive_cfg.mode = ScrollCaptureMode::passive;

  // 1. Discrete downward shift: settling -> settled append -> unchanged.
  {
    ScrollStitcher passive(passive_cfg);
    auto f0 = textured_page(kWidth, 0, kHeight);
    auto f1 = textured_page(kWidth, 18, kHeight);
    ok &= check(
        passive.add(f0, kWidth, kHeight, 1).result == StitchResult::started,
        "passive discrete start");
    auto u1 = passive.add(f1, kWidth, kHeight, 2);
    ok &= check(u1.result == StitchResult::settling && u1.displacement == 18,
                "passive discrete settling 1");
    auto u2 = passive.add(f1, kWidth, kHeight, 3);
    ok &= check(u2.result == StitchResult::settling && u2.displacement == 18,
                "passive discrete settling 2");
    auto u3 = passive.add(f1, kWidth, kHeight, 4);
    ok &= check(u3.result == StitchResult::appended && u3.displacement == 18,
                "passive discrete appended");
    ok &= check(passive.height() == kHeight + 18U, "passive discrete height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    textured_page(kWidth, 0, kHeight + 18U),
                "passive discrete pixels");
    ok &= check(
        passive.add(f1, kWidth, kHeight, 5).result == StitchResult::unchanged,
        "passive discrete unchanged after commit");
  }

  // 2. Continuous smooth scroll (+10 px/frame for 15 frames > height 120) +
  // flush_pending.
  {
    ScrollStitcher passive(passive_cfg);
    ok &=
        check(passive.add(textured_page(kWidth, 0, kHeight), kWidth, kHeight, 1)
                      .result == StitchResult::started,
              "passive smooth start");
    std::uint32_t appended_count = 0;
    for (std::uint32_t step = 1; step <= 15U; ++step) {
      auto u = passive.add(textured_page(kWidth, step * 10U, kHeight), kWidth,
                           kHeight, step + 1U);
      ok &= check(u.result == StitchResult::settling ||
                      u.result == StitchResult::appended,
                  "passive smooth tracking");
      if (u.result == StitchResult::appended) ++appended_count;
    }
    ok &= check(appended_count >= 2U, "passive smooth checkpoints committed");
    auto flushed = passive.flush_pending();
    ok &= check(
        flushed.result == StitchResult::appended && flushed.displacement == 30U,
        "passive smooth flush");
    ok &= check(passive.height() == kHeight + 150U, "passive smooth height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    textured_page(kWidth, 0, kHeight + 150U),
                "passive smooth pixels");
  }

  // 3. Noise (+-3 luma) + fixed 12 px scrollbar + blinking cursor.
  {
    ScrollStitcher passive(passive_cfg);
    auto base = textured_page(kWidth, 0, kHeight);
    draw_fixed_scrollbar_and_cursor(base, kWidth, kHeight, false);
    add_noise(base, 1);
    ok &= check(
        passive.add(base, kWidth, kHeight, 1).result == StitchResult::started,
        "passive noisy start");
    for (std::uint32_t seq = 2; seq <= 4; ++seq) {
      auto idle_frame = textured_page(kWidth, 0, kHeight);
      draw_fixed_scrollbar_and_cursor(idle_frame, kWidth, kHeight,
                                      (seq % 2U) == 0U);
      add_noise(idle_frame, seq);
      ok &= check(passive.add(idle_frame, kWidth, kHeight, seq).result ==
                      StitchResult::unchanged,
                  "passive noisy blinking cursor unchanged");
    }
    ok &= check(passive.height() == kHeight, "passive noisy unchanged height");
    for (std::uint32_t seq = 5; seq <= 7; ++seq) {
      auto moved = textured_page(kWidth, 24U, kHeight);
      draw_fixed_scrollbar_and_cursor(moved, kWidth, kHeight, (seq % 2U) == 0U);
      add_noise(moved, seq);
      auto u = passive.add(moved, kWidth, kHeight, seq);
      if (seq < 7U) {
        ok &= check(u.result == StitchResult::settling && u.displacement == 24U,
                    "passive noisy settling");
      } else {
        ok &= check(u.result == StitchResult::appended && u.displacement == 24U,
                    "passive noisy appended");
      }
    }
    ok &= check(passive.height() == kHeight + 24U, "passive noisy height");
  }

  // 4. Localized in-place non-scroll change (hover highlight box).
  {
    ScrollStitcher passive(passive_cfg);
    auto base = textured_page(kWidth, 0, kHeight);
    ok &= check(
        passive.add(base, kWidth, kHeight, 1).result == StitchResult::started,
        "passive hover start");
    auto hover = base;
    for (std::uint32_t y = 40U; y < 50U; ++y) {
      for (std::uint32_t x = 10U; x < 130U; ++x) {
        const std::size_t idx = (static_cast<std::size_t>(y) * kWidth + x) * 3U;
        hover[idx] = static_cast<std::uint8_t>(std::max(0, hover[idx] - 25));
        hover[idx + 1U] =
            static_cast<std::uint8_t>(std::max(0, hover[idx + 1U] - 18));
      }
    }
    ok &= check(passive.add(hover, kWidth, kHeight, 2).result ==
                    StitchResult::unchanged,
                "passive localized hover unchanged");
    ok &= check(passive.height() == kHeight, "passive hover height");
  }

  // 5. Uniform blank with +-3 noise and strictly periodic repeating rows.
  {
    ScrollStitcher blank_stitch(passive_cfg);
    std::vector<std::uint8_t> b0(
        static_cast<std::size_t>(kWidth) * kHeight * 3U, 245);
    add_noise(b0, 10);
    ok &= check(blank_stitch.add(b0, kWidth, kHeight, 1).result ==
                    StitchResult::started,
                "passive blank start");
    std::vector<std::uint8_t> b1(
        static_cast<std::size_t>(kWidth) * kHeight * 3U, 245);
    add_noise(b1, 11);
    ok &= check(blank_stitch.add(b1, kWidth, kHeight, 2).result ==
                    StitchResult::unchanged,
                "passive blank noise unchanged");
    ok &= check(blank_stitch.height() == kHeight, "passive blank height");

    ScrollStitcher periodic_stitch(passive_cfg);
    auto p0 = periodic_page(kWidth, 0, kHeight);
    auto p1 = periodic_page(kWidth, 4, kHeight);
    ok &= check(periodic_stitch.add(p0, kWidth, kHeight, 1).result ==
                    StitchResult::started,
                "passive periodic start");
    for (std::uint32_t seq = 2; seq <= 4; ++seq) {
      auto u = periodic_stitch.add(p1, kWidth, kHeight, seq);
      ok &= check(u.result == StitchResult::bad_match ||
                      u.result == StitchResult::unchanged,
                  "passive periodic rejects false append");
    }
    ok &= check(periodic_stitch.height() == kHeight, "passive periodic height");
  }

  // 6. Reverse scroll and fast 0-overlap jump preserve anchor and auto-recover.
  {
    ScrollStitcher passive(passive_cfg);
    ok &= check(
        passive.add(textured_page(kWidth, 40U, kHeight), kWidth, kHeight, 1)
                .result == StitchResult::started,
        "passive recovery start");
    auto s24 = textured_page(kWidth, 64U, kHeight);
    ok &= check(
        passive.add(s24, kWidth, kHeight, 2).result == StitchResult::settling,
        "passive recovery s1");
    ok &= check(
        passive.add(s24, kWidth, kHeight, 3).result == StitchResult::settling,
        "passive recovery s2");
    ok &= check(
        passive.add(s24, kWidth, kHeight, 4).result == StitchResult::appended,
        "passive recovery initial append");
    ok &= check(passive.height() == kHeight + 24U, "passive recovery h1");

    auto rev =
        passive.add(textured_page(kWidth, 50U, kHeight), kWidth, kHeight, 5);
    ok &= check(rev.result == StitchResult::reverse && rev.displacement == 14U,
                "passive recovery reverse");
    ok &= check(passive.height() == kHeight + 24U,
                "passive recovery reverse preserves height");

    auto lost =
        passive.add(textured_page(kWidth, 300U, kHeight), kWidth, kHeight, 6);
    ok &= check(lost.result == StitchResult::bad_match,
                "passive recovery overlap lost");
    ok &= check(passive.height() == kHeight + 24U,
                "passive recovery bad_match preserves height");

    auto back = textured_page(kWidth, 84U, kHeight);
    ok &= check(
        passive.add(back, kWidth, kHeight, 7).result == StitchResult::settling,
        "passive recovery back settling 1");
    ok &= check(
        passive.add(back, kWidth, kHeight, 8).result == StitchResult::settling,
        "passive recovery back settling 2");
    auto rec = passive.add(back, kWidth, kHeight, 9);
    ok &= check(rec.result == StitchResult::appended && rec.displacement == 20U,
                "passive recovery back appended");
    ok &= check(passive.height() == kHeight + 44U,
                "passive recovery final height");
  }

  // 7. Size limit enforcement in passive mode.
  {
    ScrollStitcherConfig capped_cfg = passive_cfg;
    capped_cfg.maximum_pixels = static_cast<std::uint64_t>(kWidth) * 130U;
    ScrollStitcher capped(capped_cfg);
    ok &=
        check(capped.add(textured_page(kWidth, 0, kHeight), kWidth, kHeight, 1)
                      .result == StitchResult::started,
              "passive cap start");
    auto moved = textured_page(kWidth, 60U, kHeight);
    ok &= check(capped.add(moved, kWidth, kHeight, 2).result ==
                    StitchResult::size_limit,
                "passive cap triggers size_limit");
    ok &= check(capped.height() == kHeight, "passive cap preserves height");

    auto settled_over = textured_page(kWidth, 18U, kHeight);
    ok &= check(capped.add(settled_over, kWidth, kHeight, 3).result ==
                    StitchResult::settling,
                "passive cap settling before flush");
    ok &= check(capped.flush_pending().result == StitchResult::size_limit,
                "passive cap flush triggers size_limit");
    ok &=
        check(capped.height() == kHeight, "passive cap flush preserves height");
  }

  // 8. Periodically repeating content scrolled upward must not falsely append.
  {
    ScrollStitcher passive(passive_cfg);
    constexpr std::uint32_t kPeriod = 140U;
    ok &= check(
        passive.add(repeating_textured_page(kWidth, 60U, kHeight, kPeriod),
                    kWidth, kHeight, 1)
                .result == StitchResult::started,
        "passive repeat-up start");
    auto up = passive.add(repeating_textured_page(kWidth, 0U, kHeight, kPeriod),
                          kWidth, kHeight, 2);
    ok &= check(up.result == StitchResult::bad_match,
                "passive repeat-up rejects ambiguous direction");
    ok &= check(passive.height() == kHeight,
                "passive repeat-up preserves height");
  }

  // 9. Anti-symmetric (v, 255-v) pairs preserve coarse contrast signal.
  {
    constexpr std::uint32_t kAntiWidth = 128U;
    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(antisymmetric_pairs_page(kAntiWidth, 0U, kHeight),
                            kAntiWidth, kHeight, 1)
                        .result == StitchResult::started,
                "passive antisymmetric start");
    auto shifted = antisymmetric_pairs_page(kAntiWidth, 60U, kHeight);
    auto u = passive.add(shifted, kAntiWidth, kHeight, 2);
    ok &= check(u.result == StitchResult::appended && u.displacement == 60U,
                "passive antisymmetric appended 60");
    ok &= check(passive.height() == kHeight + 60U,
                "passive antisymmetric height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    antisymmetric_pairs_page(kAntiWidth, 0U, kHeight + 60U),
                "passive antisymmetric pixels");
  }

  // 10. Sparse periodic thin lines do not alias at d=0 or coarse/fine steps.
  for (const std::uint32_t thin_w : {640U, 1920U}) {
    constexpr std::uint32_t kThinHeight = 1010U;
    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(thin_lines_page(thin_w, 0U, kThinHeight), thin_w,
                            kThinHeight, 1)
                        .result == StitchResult::started,
                "passive thin-lines start");
    auto shifted4 = thin_lines_page(thin_w, 4U, kThinHeight);
    auto u1 = passive.add(shifted4, thin_w, kThinHeight, 2);
    auto u2 = passive.add(shifted4, thin_w, kThinHeight, 3);
    auto u3 = passive.add(shifted4, thin_w, kThinHeight, 4);
    ok &= check(u1.result == StitchResult::settling && u1.displacement == 4U,
                "passive thin-lines +4 s1");
    ok &= check(u2.result == StitchResult::settling && u2.displacement == 4U,
                "passive thin-lines +4 s2");
    ok &= check(u3.result == StitchResult::appended && u3.displacement == 4U,
                "passive thin-lines +4 appended");
    ok &= check(passive.height() == kThinHeight + 4U,
                "passive thin-lines +4 height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    thin_lines_page(thin_w, 0U, kThinHeight + 4U),
                "passive thin-lines +4 pixels");
  }
  {
    constexpr std::uint32_t kThinWidth = 1920U;
    constexpr std::uint32_t kThinHeight = 1010U;
    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(thin_lines_page(kThinWidth, 0U, kThinHeight),
                            kThinWidth, kThinHeight, 1)
                        .result == StitchResult::started,
                "passive thin-lines +60 start");
    auto u = passive.add(thin_lines_page(kThinWidth, 60U, kThinHeight),
                         kThinWidth, kThinHeight, 2);
    ok &= check(u.result == StitchResult::settling && u.displacement == 60U,
                "passive thin-lines +60 settling");
  }

  // 11. Full vertical coarse resolution + 8 forward peaks recover odd shifts.
  {
    constexpr std::uint32_t kTexWidth = 320U;
    constexpr std::uint32_t kTexHeight = 240U;
    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(textured_page(kTexWidth, 5U, kTexHeight), kTexWidth,
                            kTexHeight, 1)
                        .result == StitchResult::started,
                "passive textured +19 start");
    auto moved = textured_page(kTexWidth, 24U, kTexHeight);
    auto u1 = passive.add(moved, kTexWidth, kTexHeight, 2);
    auto u2 = passive.add(moved, kTexWidth, kTexHeight, 3);
    auto u3 = passive.add(moved, kTexWidth, kTexHeight, 4);
    ok &= check(u1.result == StitchResult::settling && u1.displacement == 19U,
                "passive textured +19 s1");
    ok &= check(u2.result == StitchResult::settling && u2.displacement == 19U,
                "passive textured +19 s2");
    ok &= check(u3.result == StitchResult::appended && u3.displacement == 19U,
                "passive textured +19 appended");
    ok &= check(passive.height() == kTexHeight + 19U,
                "passive textured +19 height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    textured_page(kTexWidth, 5U, kTexHeight + 19U),
                "passive textured +19 pixels");
  }

  // 12. Fixed-contrast polarity flips (32,223) vs (223,32) preserve coarse
  // signal.
  {
    constexpr std::uint32_t kSignedWidth = 128U;
    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(signed_pairs_page(kSignedWidth, 0U, kHeight),
                            kSignedWidth, kHeight, 1)
                        .result == StitchResult::started,
                "passive signed-pairs start");
    auto u = passive.add(signed_pairs_page(kSignedWidth, 60U, kHeight),
                         kSignedWidth, kHeight, 2);
    ok &= check(u.result == StitchResult::appended && u.displacement == 60U,
                "passive signed-pairs appended 60");
    ok &=
        check(passive.height() == kHeight + 60U, "passive signed-pairs height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) ==
                    signed_pairs_page(kSignedWidth, 0U, kHeight + 60U),
                "passive signed-pairs pixels");
  }

  // 13. Full-row candidate refinement promotes true displacement past a false
  // sampled tie.
  {
    constexpr std::uint32_t kRefineWidth = 320U;
    constexpr std::uint32_t kRefineHeight = 960U;
    constexpr std::uint32_t kTrueShift = 24U;
    constexpr std::uint32_t kFalseShift = 4U;
    constexpr std::uint32_t kRows4 = kRefineHeight - kFalseShift;
    std::vector<bool> used_in_d4(kRefineHeight + kTrueShift, false);
    for (std::uint32_t i = 0; i < 96U; ++i) {
      const std::uint32_t lo = static_cast<std::uint32_t>(
          (static_cast<std::uint64_t>(i) * kRows4) / 96U);
      const std::uint32_t hi = static_cast<std::uint32_t>(
          (static_cast<std::uint64_t>(i + 1U) * kRows4) / 96U);
      const std::uint32_t span = hi - lo;
      std::uint32_t r = lo;
      if (span > 1U) {
        const std::uint32_t hash =
            static_cast<std::uint32_t>(i * i * 2654435761U + i * 2246822519U) >>
            16U;
        r = lo + static_cast<std::uint32_t>(
                     (static_cast<std::uint64_t>(hash) * span) >> 16U);
      }
      used_in_d4[kFalseShift + r] = true;
      used_in_d4[kTrueShift + r] = true;
    }
    const std::uint32_t total_rows = kRefineHeight + kTrueShift;
    std::vector<std::uint8_t> full(
        static_cast<std::size_t>(kRefineWidth) * total_rows * 3U, 240);
    for (std::uint32_t y = 0; y < total_rows; ++y) {
      const bool marked =
          y >= kTrueShift && y < 480U && !used_in_d4[y] && !used_in_d4[y - 20U];
      const std::uint32_t py = y % 20U;
      for (std::uint32_t x = 0; x < kRefineWidth; ++x) {
        std::uint8_t v = 240;
        if (py >= 4U && py < 12U && (((x / 10U) + py) % 2U == 0U)) v = 40;
        if (marked) v = static_cast<std::uint8_t>(255U - v);
        const std::size_t idx =
            (static_cast<std::size_t>(y) * kRefineWidth + x) * 3U;
        full[idx] = v;
        full[idx + 1U] = v;
        full[idx + 2U] = v;
      }
    }
    const std::size_t frame_bytes =
        static_cast<std::size_t>(kRefineWidth) * kRefineHeight * 3U;
    const auto f0 = std::span<const std::uint8_t>(full.data(), frame_bytes);
    const auto f24 = std::span<const std::uint8_t>(
        full.data() + static_cast<std::size_t>(kTrueShift) * kRefineWidth * 3U,
        frame_bytes);

    ScrollStitcher passive(passive_cfg);
    ok &= check(passive.add(f0, kRefineWidth, kRefineHeight, 1).result ==
                    StitchResult::started,
                "passive refine-tie start");
    auto u1 = passive.add(f24, kRefineWidth, kRefineHeight, 2);
    auto u2 = passive.add(f24, kRefineWidth, kRefineHeight, 3);
    auto u3 = passive.add(f24, kRefineWidth, kRefineHeight, 4);
    ok &= check(
        u1.result == StitchResult::settling && u1.displacement == kTrueShift,
        "passive refine-tie s1");
    ok &= check(
        u2.result == StitchResult::settling && u2.displacement == kTrueShift,
        "passive refine-tie s2");
    ok &= check(
        u3.result == StitchResult::appended && u3.displacement == kTrueShift,
        "passive refine-tie appended");
    ok &= check(passive.height() == total_rows, "passive refine-tie height");
    ok &= check(std::vector<std::uint8_t>(passive.pixels().begin(),
                                          passive.pixels().end()) == full,
                "passive refine-tie pixels");
  }

  return ok ? 0 : 1;
}
