// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.6: the struck zone lit on the line (§ 6 idea 6; study 1's `Glow`, D33). The pitch
// zones (D32, pitch_map.hpp) are mirrored about x = 0. A hit thickens and darkens every
// stretch of the bank whose |x| lies in the hit's zone, on both sides of the centre at once,
// then fades: kGlowLayers layers of grains along the bank's surface (a little above it, more
// below), each lifted a little after the one before, all gone within about half a second.
// The zone is the audio thread's own (zone_of_x), so what lights is what sounds. No bands
// and no grass (D33).
//
// The grains are laid out along the whole line once for a shape, a view and a set of zones
// (seeded: the same line lights the same grains), and sorted by zone and layer. A change of
// any of them lifts what is lit, lays the grains out again and lights the same layers again;
// while nothing is lit that waits for the next hit.
//
// JUCE-free; message thread only. Laying the grains out allocates (a longer line than any
// before); lighting and fading do not.

#include "ink_buffer.hpp"
#include "ink_scene.hpp"

#include "bounce/curve/bezier.hpp"

#include <cstdint>
#include <vector>

namespace bounce::plugin::ink {

// How the line is cut into notes: zone_of_x(x, half_width, count). `count` 0: no zones (the
// Classic source, where the note follows the ball): nothing lights.
struct Zones {
  int count = 0;
  double half_width = 6.0; // world units
  bool operator==(const Zones&) const = default;
};

// Study 1's glow (tools/style-studies/study.js, Glow): three layers; per layer 5 grains per
// px of line, 0.7 to 1.3 px, from 2.6 px above the surface to 4.4 px below it (more below).
inline constexpr int kGlowLayers = 3;
inline constexpr double kGlowPerPx = 5.0;
inline constexpr double kGlowAbove = 2.6;  // canvas px
inline constexpr double kGlowDepth = 7.0;  // canvas px, from kGlowAbove above to the deepest
// A hit holds its first layer kGlowHold (+ kGlowHoldHard at full strength) seconds; each
// further layer kGlowStep longer. At full strength the last goes after 0.48 s.
inline constexpr double kGlowHold = 0.12;
inline constexpr double kGlowHoldHard = 0.10;
inline constexpr double kGlowStep = 0.13;
// Zones lit at most (a scale's zones over 4 octaves: 12 × 4 + 1 = 49); past it nothing lights.
inline constexpr int kGlowMaxZones = 64;

class ZoneGlow {
public:
  ZoneGlow();

  // The buffer was replaced or cleared: nothing of the glow is on it any more.
  void forget() noexcept;
  // Lifts what is lit now (before the view changes: it is in its pixels).
  void drop(InkBuffer& buffer) noexcept;

  // One frame at `now` (seconds, monotonic): the zones of `strikes` light (or stay lit
  // longer), layers whose time is up are lifted.
  void update(InkBuffer& buffer, const View& view,
              const bounce::core::curve::CompiledPiecewiseBezier& line, const Zones& zones,
              const Strike* strikes, int n_strikes, double now);

  int lit() const noexcept { return lit_grains_; } // grains on the paper
  int laid_out() const noexcept { return static_cast<int>(gx_.size()); }
  // The grains of zone z's layer (for tests): [first, last) into the laid-out grains.
  int zone_grains(int z) const noexcept;

private:
  struct Layer {
    bool drawn = false;
    double until = 0.0;
  };

  void lay_out(const View& view, const bounce::core::curve::CompiledPiecewiseBezier& line,
               const Zones& zones);
  void draw(InkBuffer& buffer, int key, int sign) noexcept; // key = zone * kGlowLayers + layer

  // The grains sorted by (zone, layer): key k's are [start_[k], start_[k + 1]).
  std::vector<float> gx_, gy_, gs_;
  std::vector<int> start_;
  std::vector<Layer> layers_; // kGlowMaxZones * kGlowLayers
  // Scratch for laying out (kept, so a shape no longer than before allocates nothing).
  std::vector<double> px_, py_, wx_, len_;
  std::vector<float> tx_, ty_, ts_;
  std::vector<int> key_, at_;
  int lit_grains_ = 0;
  int n_drawn_ = 0; // layers drawn
  bool laid_ = false;
  bool stale_ = true; // the shape, view or zones changed since the grains were laid out
  bounce::core::curve::CompiledPiecewiseBezier curve_{};
  View view_{};
  Zones zones_{};
};

} // namespace bounce::plugin::ink
