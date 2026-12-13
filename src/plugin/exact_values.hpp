// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.7: exact values (JUCE-free, so the tests reach it).
//
// A handle of the line (an end, a joint, a piece's middle control) or of the ball line (its
// two ends) given an x and a y typed as text. The text is read as a decimal number in the C
// locale and correctly rounded (the setup's own reader does the same, B1.2), so "2.2" lands
// in the setup as the double nearest 2.2, bit for bit, and survives the host's state. A value
// past the drag's room (paper_room.hpp) is brought to its edge, and the editor says so.
//
// The time grid: heights at which a ball dropped from rest from the ball line bounces n times
// (n = 1 … kTimeGridSteps) while the ball over the centre bounces once: the drop is H / n², H
// the Tempo lock's reference fall (tempo_lock_reference()). A vertical bounce's period is
// 2F·√(h / H) beats under the lock, so a flat step at height n hits n times every 2F beats:
// at Fall 2, n times a bar. B7.5's Steps in time are built on the same heights (L-74); in
// Free the ratios hold as well. A dragged point of the line snaps onto them.

#include "live_playback.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace bounce::plugin {

// Which handle: the line's piece `segment` and its control (0 start, 1 middle, 2 end; a
// joint is the end of one piece and the start of the next), or the ball line's end 0 / 1.
// B7.9: or a single ball (`ball`, its index in the setup's balls): its place, or with
// `throw_v` its throw, the start velocity (vx, vy) in world units a second.
struct HandleRef {
  bool ball_line = false;
  int index = -1;   // the ball line's end (0 = P0, 1 = P1)
  int segment = -1; // the line's piece
  int control = -1; // 0 … 2
  int ball = -1;
  bool throw_v = false;
  int line = 0;
  bool valid_for(const LiveSetup& s) const;
};
bounce::core::curve::Vec2 handle_position(const LiveSetup& s, HandleRef h);

// A typed coordinate: leading and trailing spaces allowed, "−" (U+2212) read as "-", a
// decimal comma read as a point. False for anything else (empty, words, inf, nan, two
// numbers). `out` is the correctly rounded double.
bool parse_coordinate(std::string_view text, double& out);
// The value as the box shows it: the shortest text that reads back to it bit for bit when
// that has at most 4 decimals ("2.2", "−3", "9.25"; "-" as a plain hyphen), else rounded to 4
// decimals ("3.4171"). `exact` (if given): whether the text reads back to the value.
std::string format_coordinate(double v, bool* exact = nullptr);

enum class ValuesResult {
  Done,
  Clamped, // a value lay past the drag's room: put on its edge
  Invalid, // not a number (nothing changed)
  NoSuchHandle,
};
// Puts the handle at (x, y) exactly (each value clamped to `room` first), keeping a joint's
// two copies equal bit for bit; a ball line end regenerates the line's balls. B7.9: a single
// ball's place likewise; its throw clamped to ±kMaxThrowSpeed instead (single_balls.hpp). The caller
// then normalises the setup as after a drag (sync_shared_controls, recompute_domain,
// fit_zones).
ValuesResult set_handle(LiveSetup& s, HandleRef h, double x, double y, double room_x_min,
                        double room_x_max, double room_y_min, double room_y_max);

inline constexpr int kTimeGridSteps = 8;

struct TimeStep {
  int n = 0;      // hits per centre hit
  double y = 0.0; // world units
};
// The ball line's height at x (on the line through its ends, extended past them; a level
// ball line gives its height bit for bit; an upright one its midpoint's).
double ball_line_height_at(const LiveSetup& s, double x);
// The grid at x: n = 1 … kTimeGridSteps, lowest first (n = 1: the centre's drop). Empty when the lock has no reference
// fall (no line below the ball line at the centre).
void time_grid(const LiveSetup& s, double x, std::vector<TimeStep>& out);
// The grid height nearest y within `threshold` (world units). False when none is.
bool nearest_time_step(const std::vector<TimeStep>& grid, double y, double threshold,
                       TimeStep& out);

} // namespace bounce::plugin
