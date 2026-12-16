// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A ball on the line: it rolls (JUCE-free, so the tests reach it).
//
// A single ball can be put on the drawn line (snapped there in the editor, LiveBallSpec::
// on_curve). The physics is the engine's, unchanged: the ball starts lifted by roll_gap(), a
// height it falls in kRollHopSeconds / 2, and from there it skims the line in hops of about
// kRollHopSeconds, too small to see. Skims carry it along the line as rolling would: down a
// slope, back and forth in a bowl, off a crest taken too fast or the line's end, then into
// ordinary flight and bounces. Elastic hops keep its energy, so it swings as high as it
// started, forever.
//
// Notes: a skim plays only when it lands in a note zone other than the one the ball was in
// (LivePlayback), as loud as the ball's speed along the line. In Next hit mode the note lasts
// until the ball's next one (legato), at most the longest length; in the others, the Fixed
// length (a ball on the line is never in the air). A real bounce (a hop of at least
// kSkimHopSeconds) plays as any ball's does.

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/ballistic.hpp"

#include <limits>

namespace bounce::plugin {

// The hop a ball put on the line starts with (physics seconds).
inline constexpr double kRollHopSeconds = 0.002;
// A contact whose hop away from the line lasts less than this is a skim: the ball rolls.
inline constexpr double kSkimHopSeconds = 0.02;

// The height a ball on the line starts above it, under gravity g: one hop of kRollHopSeconds.
inline double roll_gap(double g) {
  return g > 0.0 ? g * kRollHopSeconds * kRollHopSeconds / 8.0 : 0.0;
}

// The start the physics gets for a ball on the line at `init` (a point of the line): lifted
// by roll_gap(g), its throw kept.
inline bounce::core::engine::BallisticInit roll_start(bounce::core::engine::BallisticInit init,
                                                      double g) {
  init.y0 += roll_gap(g);
  return init;
}

// A contact at `impact_speed` along the normal (nx, ny) turned towards the side the ball
// leaves on, under gravity g: true when the hop that follows lasts under kSkimHopSeconds.
// A contact from under the line (ny ≤ 0) is never one.
bool is_skim(double impact_speed, double ny, double g);

// The ball's speed as it skims away from the line: from the velocity's x after the contact,
// its speed along the normal (nx, ny) and that normal (turned towards the ball's side).
double skim_speed(double vx_out, double normal_speed, double nx, double ny);

struct CurvePoint {
  bool found = false;
  int segment = -1;
  double s = 0.0; // the segment's parameter, 0 … 1
  bounce::core::curve::Vec2 at{};
  bounce::core::curve::Vec2 tangent{}; // unit, towards growing s
  double distance = std::numeric_limits<double>::infinity();
};

// The point of the line nearest `p` (none for an empty line).
CurvePoint nearest_curve_point(const bounce::core::curve::CompiledPiecewiseBezier& line,
                               bounce::core::curve::Vec2 p);

// The point of the line at exactly `x` nearest the height `near_y` (none where the line
// does not reach x): for a ball put on the line straight over another's place, or the centre.
CurvePoint curve_point_at_x(const bounce::core::curve::CompiledPiecewiseBezier& line, double x,
                            double near_y);

// A ball can sit on the line there: the line is not upright (a ball beside an upright
// line would only fall past it).
bool can_sit(const CurvePoint& point);

// `v` along the unit `tangent` (its part across the line dropped).
bounce::core::curve::Vec2 along_tangent(bounce::core::curve::Vec2 v,
                                        bounce::core::curve::Vec2 tangent);

} // namespace bounce::plugin
