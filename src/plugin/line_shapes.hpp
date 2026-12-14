// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.5: starting shapes that replace the line (JUCE-free, so the tests reach it).
//
// Each shape is built around the setup's balls as they stand: every ball starts above the
// line (at least kShapeClearance above it, Steps in time's outer steps excepted, which are
// nearer by design), and the line rises at both ends to rims kShapeRimRise above the highest
// ball, so a ball dropped from rest can never leave over a rim (D43). Shapes that could lose
// a ball today are not offered (L-75, until B1.6): no domes (a hump curving downward), no
// walls half a hop away; and, measured over 10 min with 100 balls (L-80), no sloping risers
// (steps rise on upright pieces) and no tall pointed peak (Hump's stands at 0.15 of the drop).
// The pieces are quadratic, their joints shared bit for bit, at most 31 of them.
//
// Across, the shapes are laid on the note zones: the line spans the zones' field ±W (wider
// when the balls reach further), Box's walls and the steps' edges stand on zone edges
// exactly as zone_lower_bound() gives them, so a step is one note (or a few). With "Fit the
// line" (B7.11) W then follows the new line, which reaches exactly the field's edge.
//
// Steps in time (L-74): flat steps whose heights make a ball dropped from rest bounce 1, 2
// … N times while the ball on the centre step bounces once. Under Tempo lock the centre drop
// lasts the Fall (F beats), so the centre ball hits every 2F beats: at F = 2, step i hits
// i + 1 times a bar. Its height above step i is H / (i + 1)², H the centre drop; the period
// of a vertical bounce is 2F·√(h / H) beats, so step i's is 2F / (i + 1): the whole pattern
// comes back every 2F beats at any Fall, tempo or gravity. It also lays the ball line level
// (at its height over the centre) with one ball over each step.

//
// Parabola: its focus lies on the ball line over the centre, so its focal length f is the centre
// ball's drop. A ball that leaves it square on flies an arch whose top is f above its feet and
// comes down square on at the other foot, as far from the centre, and so flies the same arch
// back. Every such arch, narrow or wide, takes sqrt(8 f / g): exactly the centre ball's bounce, 2F
// beats under Tempo lock. To throw one: from the centre, d above the ball line, level, at
// sqrt(2 g d); its feet are 2 sqrt(f d) out (the factory preset Sunflower).

#include "live_playback.hpp"

#include <string_view>

namespace bounce::plugin {

enum class LineShape : int {
  Bowl,        // the default line's parabola, its rims raised
  Parabola,    // a wide one between two walls, its focus on the ball line (see above)
  Ramp,        // a slope down from a wall on the left into a curved wall on the right
  Hump,        // two hollows meeting at a pointed peak at the centre
  Box,         // a flat floor between two upright walls on zone edges
  Steps,       // N even terraces each side of the centre, rising outward on upright risers
  StepsInTime, // N terraces, 1, 2 … N hits per centre hit (see above)
};
inline constexpr int kLineShapeCount = 7;

inline constexpr int kMinShapeSteps = 2;
inline constexpr int kMaxShapeSteps = 8;
inline constexpr int kDefaultShapeSteps = 4;
// World units.
inline constexpr double kShapeClearance = 0.5; // the least drop from a ball to the line
inline constexpr double kShapeRimRise = 2.0;   // rims above the highest ball

std::string_view line_shape_name(LineShape s);
inline bool line_shape_has_steps(LineShape s) {
  return s == LineShape::Steps || s == LineShape::StepsInTime;
}

enum class ShapeResult {
  Done,
  NoRoom, // no line found that keeps every ball above it (not expected; the line is kept)
};

// Replaces the setup's line with the shape; `steps` (kMinShapeSteps … kMaxShapeSteps) for
// Steps and Steps in time, ignored otherwise. Steps in time also sets the ball line and the
// ball count (one ball per step, at rest). The domain and, with Fit, the zones' width
// follow the new line. Everything else (gravity, pitch, notes, tempo, view) is kept. The
// setup is left as it was unless Done.
ShapeResult apply_line_shape(LiveSetup& setup, LineShape shape, int steps);

// Every height of the line at x, from each quadratic piece that crosses it (a piece upright
// at x gives none). For the shapes' checks and the tests.
void line_heights_at(const bounce::core::curve::CompiledPiecewiseBezier& line, double x,
                     std::vector<double>& out);

// Steps in time: how many times step i (0 the centre) hits while the centre ball hits once.
inline int steps_in_time_ratio(int step) { return step + 1; }

} // namespace bounce::plugin
