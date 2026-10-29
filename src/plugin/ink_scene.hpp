// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.2: what the canvas draws in grains of ink, for now: the line and one pebble per ball.
// Each frame lifts and stamps again only what moved; a frame where nothing moved touches no
// pixel. JUCE-free (the editor's InkCanvas owns one, with its InkBuffer).
//
// Placeholders the next tasks replace: the line is a plain stippled stroke (B5.3 makes it a
// sand bank that is raked when edited), the pebbles do not spin (B5.4 adds the spin, the
// dust on impact and the struck spots).
//
// The line's grains are stamped one by one (B5.3 moves them one by one). A pebble is stamped
// once into a patch (ink_buffer.hpp) and moved as a whole, in whole device pixels: 100
// pebbles cost about 1 600 additions each per move instead of 260 grain stamps.

#include "ink_buffer.hpp"

#include "bounce/curve/bezier.hpp"

#include <cstdint>
#include <vector>

namespace bounce::plugin::ink {

// World units to canvas px, as the editor maps them (y up in the world, down on screen).
struct View {
  double x_min = -6.5;
  double x_max = 6.5;
  double y_min = -1.0;
  double y_max = 8.0;
  double width = 0.0;  // canvas px
  double height = 0.0; // canvas px

  double sx(double wx) const noexcept { return (wx - x_min) / (x_max - x_min) * width; }
  double sy(double wy) const noexcept { return height - (wy - y_min) / (y_max - y_min) * height; }
  bool operator==(const View&) const = default;
};

// Where a ball is drawn: its point in world units (the pebble rests on it).
struct BallSpot {
  double x = 0.0;
  double y = 0.0;
  bool settled = false; // drawn paler
};

// Cuicui's seeded generator (drawings.js, mulberry32): the same grains at every open.
class Rng {
public:
  explicit Rng(std::uint32_t seed) noexcept : s_(seed) {}
  double next() noexcept {
    s_ += 0x6D2B79F5u;
    std::uint32_t t = (s_ ^ (s_ >> 15)) * (s_ | 1u);
    t = (t + (t ^ (t >> 7)) * (t | 61u)) ^ t;
    return static_cast<double>(t ^ (t >> 14)) / 4294967296.0;
  }

private:
  std::uint32_t s_;
};

// drawings.js's value noise, and the patchy mix that punches holes in the drawings.
double noise(double x, double y) noexcept;
double patchy(double x, double y) noexcept;

inline constexpr double kPebbleRadius = 8.5;  // canvas px, as study 1
inline constexpr double kSettledShare = 0.45; // ink of a settled ball's pebble

class Scene {
public:
  Scene(); // makes the line's grains (allocates)

  // The buffer was replaced or cleared: nothing of the scene is on it any more.
  void forget() noexcept;

  // Brings the buffer up to date: the line (stamped again only when it or the view
  // changed) and `count` pebbles; pebbles past `count` are lifted. Allocates only the
  // first time a ball index is used (its pebble's grains) or when the line is resampled.
  void update(InkBuffer& buffer, const View& view,
              const bounce::core::curve::CompiledPiecewiseBezier& line, const BallSpot* balls,
              int count);

  int line_grains() const noexcept { return static_cast<int>(line_spec_.size()); }
  int pebble_grains(int ball) const;

private:
  struct LineGrain {
    float u; // share of the line's length, left to right
    float d; // offset across it, canvas px (positive: below)
    float s; // side, canvas px
  };
  struct Pebble {
    std::vector<float> ox, oy, s; // grains about the centre, canvas px
    // The grains stamped once at the buffer's density (full ink, and paler for a settled
    // ball), moved in whole device pixels.
    InkPatch full, pale;
    double patch_density = 0.0;
    bool drawn = false;
    bool settled = false; // which patch is on the buffer
    int ax = 0, ay = 0;   // where (device px)
  };

  void place_line(const View& view, const bounce::core::curve::CompiledPiecewiseBezier& line);
  void stamp_line(InkBuffer& buffer, int sign) const noexcept;
  static void make_pebble(Pebble& p, int ball);

  std::vector<LineGrain> line_spec_;
  std::vector<double> line_x_, line_y_; // where the line's grains are stamped
  bool line_drawn_ = false;
  bounce::core::curve::CompiledPiecewiseBezier line_curve_{};
  View line_view_{};
  // The line sampled in canvas px: points, unit normals (pointing up, out of it), length.
  std::vector<double> px_, py_, nx_, ny_, len_;
  std::vector<Pebble> pebbles_;
};

} // namespace bounce::plugin::ink
