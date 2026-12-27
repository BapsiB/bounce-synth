// SPDX-License-Identifier: GPL-3.0-only
#include "ink_buffer.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin::ink {

namespace {

// D33: white paper (the house style: ink #18211b on white) and dark paper (light ink, for
// dark DAWs). Values from tools/style-studies/ink.js and study.css.
constexpr PaperStyle kWhite{{0xff, 0xff, 0xff}, {0x18, 0x21, 0x1b}, {0x02, 0x05, 0x03}, 2.2, 6.0};
constexpr PaperStyle kDark{{0x15, 0x1a, 0x16}, {0xb9, 0xb3, 0x9f}, {0xff, 0xfc, 0xee}, 1.6, 6.0};

Lut build_lut(const PaperStyle& p) {
  Lut table{};
  for (int d = 0; d < kLutLength; ++d) {
    // As ink.js: the ink's opacity grows to full at one full ink; past it the colour moves
    // towards the pile's. Then laid over the paper (the browser's source-over).
    const int a = std::min(kFull, d);
    const double m =
        std::clamp((static_cast<double>(d) / kFull - p.pile_from) / p.pile_span, 0.0, 1.0);
    auto channel = [&](std::uint8_t ink, std::uint8_t pile, std::uint8_t paper) {
      const double c = std::round(ink + (pile - ink) * m);
      return static_cast<std::uint32_t>(std::lround((c * a + paper * (kFull - a)) / kFull));
    };
    const std::uint32_t r = channel(p.ink.r, p.pile.r, p.paper.r);
    const std::uint32_t g = channel(p.ink.g, p.pile.g, p.paper.g);
    const std::uint32_t b = channel(p.ink.b, p.pile.b, p.paper.b);
    table[static_cast<std::size_t>(d)] = 0xff000000u | (r << 16) | (g << 8) | b;
  }
  return table;
}

} // namespace

const PaperStyle& paper_style(Paper p) { return p == Paper::Dark ? kDark : kWhite; }

const Lut& lut(Paper p) {
  static const Lut white = build_lut(kWhite);
  static const Lut dark = build_lut(kDark);
  return p == Paper::Dark ? dark : white;
}

void InkBuffer::resize(int width, int height, double density) {
  width_ = std::max(0, width);
  height_ = std::max(0, height);
  k_ = std::isfinite(density) && density > 0.0 ? density : 1.0;
  pw_ = static_cast<int>(std::lround(width_ * k_));
  ph_ = static_cast<int>(std::lround(height_ * k_));
  tw_ = (pw_ + kTile - 1) >> kTileBits;
  th_ = (ph_ + kTile - 1) >> kTileBits;
  const auto tiles = static_cast<std::size_t>(tw_) * static_cast<std::size_t>(th_);
  counts_.assign(static_cast<std::size_t>(pw_) * static_cast<std::size_t>(ph_), 0);
  is_dirty_.assign(tiles, 0);
  dirty_.assign(tiles, 0);
  flushed_.assign(tiles, 0);
  n_dirty_ = 0;
  n_flushed_ = 0;
  stamps_ = 0;
  patches_ = 0;
  mark_all();
}

void InkBuffer::mark_all() noexcept {
  for (int t = 0; t < tw_ * th_; ++t) {
    if (is_dirty_[static_cast<std::size_t>(t)] == 0) {
      is_dirty_[static_cast<std::size_t>(t)] = 1;
      dirty_[static_cast<std::size_t>(n_dirty_++)] = t;
    }
  }
}

void InkBuffer::clear() noexcept {
  std::fill(counts_.begin(), counts_.end(), std::uint16_t{0});
  mark_all();
}

void InkBuffer::mark_tiles(int x0, int x1, int y0, int y1) noexcept {
  for (int ty = y0 >> kTileBits; ty <= (y1 >> kTileBits); ++ty) {
    for (int tx = x0 >> kTileBits; tx <= (x1 >> kTileBits); ++tx) {
      const int t = ty * tw_ + tx;
      if (is_dirty_[static_cast<std::size_t>(t)] == 0) {
        is_dirty_[static_cast<std::size_t>(t)] = 1;
        dirty_[static_cast<std::size_t>(n_dirty_++)] = t;
      }
    }
  }
}

// ink.js's stamp(), operation for operation: the grain's box in device px; each pixel it
// covers gets its covered area times full ink times the share, rounded to a whole count.
// The box is first clamped to one pixel beyond the buffer, which changes no pixel inside it
// (those weights only depend on the edges inside) and keeps floor() of a huge or infinite
// edge out of int.
void InkBuffer::stamp(double x, double y, double side, int sign, double share) noexcept {
  const double k = k_;
  const double half = side * 0.5;
  double x0 = (x - half) * k;
  double x1 = (x + half) * k;
  double y0 = (y - half) * k;
  double y1 = (y + half) * k;
  const double pw = pw_;
  const double ph = ph_;
  if (!(x1 > 0.0 && y1 > 0.0 && x0 < pw && y0 < ph)) {
    return; // off the buffer, or not a number
  }
  if (!(x1 >= x0 && y1 >= y0 && share >= 0.0 && share <= 1.0e6)) {
    return; // a negative side or share, or a share that is not a number
  }
  x0 = std::max(x0, -1.0);
  y0 = std::max(y0, -1.0);
  x1 = std::min(x1, pw + 1.0);
  y1 = std::min(y1, ph + 1.0);
  ++stamps_;
  const double f = kFull * share;
  const int a = static_cast<int>(std::floor(x0));
  const int b = static_cast<int>(std::floor(x1));
  const int c = static_cast<int>(std::floor(y0));
  const int d = static_cast<int>(std::floor(y1));
  const double left = (a == b ? x1 - x0 : a + 1 - x0) * f;
  const double right = (x1 - b) * f;
  const int ca = std::max(0, c);
  const int da = std::min(ph_ - 1, d);
  const int ma = std::max(a + 1, 0);
  const int mb = std::min(b, pw_);
  std::uint16_t* ink = counts_.data();
  for (int py = ca; py <= da; ++py) {
    std::uint16_t* row = ink + static_cast<std::size_t>(py) * static_cast<std::size_t>(pw_);
    const double wy = c == d ? y1 - y0 : py == c ? c + 1 - y0 : py == d ? y1 - d : 1.0;
    if (a >= 0) {
      row[a] = static_cast<std::uint16_t>(row[a] + sign * static_cast<int>(left * wy + 0.5));
    }
    if (a == b) {
      continue;
    }
    const int mid = sign * static_cast<int>(wy * f + 0.5);
    for (int px = ma; px < mb; ++px) {
      row[px] = static_cast<std::uint16_t>(row[px] + mid);
    }
    if (b < pw_) {
      row[b] = static_cast<std::uint16_t>(row[b] + sign * static_cast<int>(right * wy + 0.5));
    }
  }
  mark_tiles(std::max(0, a), std::min(pw_ - 1, b), ca, da);
}

InkPatch make_patch(const float* x, const float* y, const float* s, int n, double share,
                    double density) {
  InkPatch patch;
  double reach = 0.0; // logical px from the anchor to the farthest grain edge
  for (int i = 0; i < n; ++i) {
    if (std::isfinite(x[i]) && std::isfinite(y[i]) && std::isfinite(s[i])) {
      reach = std::max({reach, std::abs(static_cast<double>(x[i])) + 0.5 * s[i],
                        std::abs(static_cast<double>(y[i])) + 0.5 * s[i]});
    }
  }
  // A scratch buffer with the anchor on a whole device pixel near its middle.
  const double k = std::isfinite(density) && density > 0.0 ? density : 1.0;
  const int half_px = static_cast<int>(std::ceil(reach * k)) + 2;
  const int side = static_cast<int>(std::ceil(2 * half_px / k)) + 1; // logical px
  InkBuffer scratch;
  scratch.resize(side, side, k);
  const double anchor = half_px / k; // logical px; half_px device px
  for (int i = 0; i < n; ++i) {
    scratch.stamp(anchor + x[i], anchor + y[i], s[i], 1, share);
  }
  patch.w = scratch.device_width();
  patch.h = scratch.device_height();
  patch.ox = -half_px;
  patch.oy = -half_px;
  patch.counts = scratch.counts();
  return patch;
}

void InkBuffer::add_patch(const InkPatch& patch, int ax, int ay, int sign) noexcept {
  const long long left = static_cast<long long>(ax) + patch.ox;
  const long long top = static_cast<long long>(ay) + patch.oy;
  const long long x0 = std::max(0LL, left);
  const long long x1 = std::min(static_cast<long long>(pw_), left + patch.w); // exclusive
  const long long y0 = std::max(0LL, top);
  const long long y1 = std::min(static_cast<long long>(ph_), top + patch.h);
  if (x0 >= x1 || y0 >= y1) {
    return; // wholly off the buffer
  }
  ++patches_;
  const int cols = static_cast<int>(x1 - x0);
  for (long long py = y0; py < y1; ++py) {
    std::uint16_t* dst = counts_.data() + static_cast<std::size_t>(py) * static_cast<std::size_t>(pw_) +
                         static_cast<std::size_t>(x0);
    const std::uint16_t* src =
        patch.counts.data() + static_cast<std::size_t>(py - top) * static_cast<std::size_t>(patch.w) +
        static_cast<std::size_t>(x0 - left);
    if (sign > 0) {
      for (int c = 0; c < cols; ++c) {
        dst[c] = static_cast<std::uint16_t>(dst[c] + src[c]);
      }
    } else {
      for (int c = 0; c < cols; ++c) {
        dst[c] = static_cast<std::uint16_t>(dst[c] - src[c]);
      }
    }
  }
  mark_tiles(static_cast<int>(x0), static_cast<int>(x1 - 1), static_cast<int>(y0),
             static_cast<int>(y1 - 1));
}

void InkBuffer::add_column(int x, double top, const std::uint8_t* src, int n, int sign) noexcept {
  if (x < 0 || x >= pw_ || n <= 0 || !(top < ph_ && top > -n)) return;
  const int base = static_cast<int>(std::floor(top));
  const int frac = static_cast<int>(std::lround((top - base) * 256));
  const int start = std::max(0, -base);
  const int end = std::min(n, ph_ - 1 - base);
  for (int d = start; d <= end; ++d) {
    const int prev = d > 0 ? src[d - 1] : 0;
    const int here = d < n ? src[d] : 0;
    const int alpha = (here * (256 - frac) + prev * frac + 128) >> 8;
    auto& pixel = counts_[static_cast<std::size_t>(base + d) * static_cast<std::size_t>(pw_) +
                          static_cast<std::size_t>(x)];
    pixel = static_cast<std::uint16_t>(pixel + sign * alpha);
  }
  mark_tiles(x, x, base + start, base + end);
}

PixelRect InkBuffer::tile_rect(int tile) const noexcept {
  const int x = (tile % tw_) * kTile;
  const int y = (tile / tw_) * kTile;
  return {x, y, std::min(kTile, pw_ - x), std::min(kTile, ph_ - y)};
}

int InkBuffer::flush(std::uint32_t* dst, int stride, const Lut& table) noexcept {
  constexpr std::uint16_t kLast = kLutLength - 1;
  const std::uint32_t* colours = table.data();
  for (int i = 0; i < n_dirty_; ++i) {
    const int t = dirty_[static_cast<std::size_t>(i)];
    is_dirty_[static_cast<std::size_t>(t)] = 0;
    flushed_[static_cast<std::size_t>(i)] = t;
    const PixelRect r = tile_rect(t);
    for (int row = 0; row < r.h; ++row) {
      const std::uint16_t* src =
          counts_.data() + static_cast<std::size_t>(r.y + row) * static_cast<std::size_t>(pw_) +
          static_cast<std::size_t>(r.x);
      std::uint32_t* out = dst + static_cast<std::size_t>(r.y + row) * static_cast<std::size_t>(stride) +
                           static_cast<std::size_t>(r.x);
      for (int col = 0; col < r.w; ++col) {
        const std::uint16_t v = src[col];
        out[col] = colours[v > kLast ? kLast : v];
      }
    }
  }
  n_flushed_ = n_dirty_;
  n_dirty_ = 0;
  return n_flushed_;
}

} // namespace bounce::plugin::ink
