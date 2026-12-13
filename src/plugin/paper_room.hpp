// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.6: room beyond the paper (JUCE-free, so the tests reach it).
//
// The paper shows the world from y = −0.8 to 8, centred on
// x = 0. A line may reach past it (the factory presets put rims at 9.5 and handles down to
// −3). The paper keeps its scale (D56: the user chose pinning over a view fitted round the
// line): a point off the paper is drawn on its edge, with a mark pointing the way it lies, and
// is grabbed there.

#include <vector>

#include "bounce/curve/bezier.hpp"

namespace bounce::plugin {

// The default world's heights (world units).
inline constexpr double kPaperWorldBottom = -0.8;
inline constexpr double kPaperWorldTop = 8.0;

// A world rectangle, in world units.
struct PaperWorld {
  double x_min = 0.0;
  double x_max = 0.0;
  double y_min = 0.0;
  double y_max = 0.0;
  bool operator==(const PaperWorld&) const = default;
};

// The editor scales as a whole. Project the default bowl (±6) onto 80% of the
// canvas without changing the physical slopes, launch velocities or pitch mapping.
inline constexpr PaperWorld kDefaultPaperWorld{-7.5, 7.5, kPaperWorldBottom, kPaperWorldTop};

// Where a dragged point may go: the default world and half its height beyond each edge (a
// point dragged past the window does not run off for good).
PaperWorld drag_room(const PaperWorld& paper_default);

// A point in canvas px, and where it is drawn: on the paper as it is, or pinned on the edge
// of `area` (the canvas inset by the ring's room). `out_x`: −1 left of it, +1 right, 0 within;
// `out_y`: −1 below it, +1 above, 0 within.
struct PinnedPoint {
  double x = 0.0;
  double y = 0.0;
  int out_x = 0;
  int out_y = 0;
  bool pinned() const noexcept { return out_x != 0 || out_y != 0; }
};
PinnedPoint pin_to_area(double sx, double sy, double left, double top, double right,
                        double bottom);

// Every point a hand may grab on a line and its ball line: the pieces' controls (ends,
// joints, middles) and the ball line's two ends.
std::vector<bounce::core::curve::Vec2>
grab_points(const bounce::core::curve::CompiledPiecewiseBezier& line,
            bounce::core::curve::Vec2 ball_line_p0, bounce::core::curve::Vec2 ball_line_p1);

} // namespace bounce::plugin
