// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The loop snap (JUCE-free, so the tests reach it).
//
// While a ball's throw or place is dragged, the value under the hand is drawn to the nearest
// one where the ball's path closes into a loop, so that an arch that repeats for ever is made
// by hand, with no maths. A path turns back, and the ball goes back the way it came, at a
// square hit, and after an upright one, which sends the ball straight up: it rises to a stop
// and falls the way it rose. What closes a path is read off its hits (path_preview.hpp):
//   - it turns back twice, the ball going to and fro between the two turns;
//   - it comes round: a later hit is an earlier one again, leaving the same way. (A path that
//     turns back twice comes round as well; two square hits are only seen sooner.)
// The launch of a ball at rest is itself a turn (it stops there, and falls again), so one more
// closes its path. A square hit k (the first is hit 0) makes a loop of 2 k + 1 hits: 1 on a
// level spot, where it bounces in place, then 3, 5, 7. An upright hit k makes one of 2 k + 2:
// 4 (in a round hollow: down one side, over in one arch, straight up the other side, and the
// same way back), then 6, 8. One condition on two values: the places that loop are lines on
// the paper, never points, and the hand slides along them (below). A ball thrown straight up
// or down flies as one at rest higher up, and its loops are found the same way.
// How it is found: at the hand's value each such condition is measured (how far from square,
// how far from the same hit), and how it changes with the dragged values (two more paths, each
// a nudge away): that says where the condition would hold. Only a place within reach is then
// worked out for good, by a few more paths (Gauss-Newton), down to rounding, so that the path
// previews as closed. A far-off hand costs three paths a move; a loop once found is kept for
// the rest of the drag.
// The rules:
//   - catch: a loop within `catch_px` of the hand takes it; the fewest hits a loop wins;
//   - room: a longer loop is offered only where no shorter one lies within `room_px` of it;
//   - never more than `max_loop_hits` hits a loop; and no more than `max_free_hits` (a thrown
//     ball) or `max_free_rest_hits` (a ball at rest) while both values are free: the longer
//     loops lie so close together there that the hand would be caught nearly everywhere (they
//     are reached with one value held by an exact snap);
//   - checked before offered: the engine plays the value for several loops; a ball that is
//     lost on the way, or whose loop drifts, is not offered. Nor is a loop that would lose a
//     ball the least bit off it (a bounce balanced on a hilltop, or less plainly so: what the
//     least error grows by, loop after loop, is measured from four paths started beside it);
//   - held: once caught, a loop keeps the hand until it is `hold_px` away.
// On most lines the values that close a path are points. On some (the Parabola: its balls
// never mix their ways) they are whole lines of values, every one a loop of the same number
// of hits: the hand caught by such a line slides along it, at the value nearest to it, and is
// let go `hold_px` from the line. Where a point and a line offer loops of as many hits, the
// point wins (Sunflower's arch is the one level throw on a line of two-hit loops).
// The exact snaps of the editor come first (a level or upright throw, a place at a peer's
// height): the search then moves the one value left free. A ball that loses speed at each hit
// (restitution under 1) is offered nothing; nor is a ball at rest over a level floor, where
// every place loops already.

#include "path_preview.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace bounce::plugin {

inline constexpr int kMaxLoopHits = 8;

// What the hand moves: a throw (a = vx, b = vy) or a place (a = x, b = y), both values or the
// one an exact snap leaves free; or a thrown ball's gravity (the ball panel, field_snap.hpp).
enum class LoopDrag {
  Throw,  // the throw's head: vx and vy
  ThrowX, // vx alone: vy is held (a level throw)
  ThrowY, // vy alone: vx is held (an upright throw)
  Place,  // the ball's place: x and y
  PlaceX, // x alone: y is held
  PlaceY, // y alone: x is held
  Gravity, // the ball's own gravity, its place and throw kept: a = ln of it (so a pixel is the
           // same share of it everywhere), b = 0. A thrown ball's only: a ball at rest flies the
           // same path at any gravity.
};

struct LoopAsk {
  LoopDrag drag = LoopDrag::Throw;
  // What the hand asks for; a held value as it is held.
  double a = 0.0;
  double b = 0.0;
  // The view's pixels per unit of each value (a throw's speed: the arrow's pixels per unit a
  // second).
  double px_per_a = 1.0;
  double px_per_b = 1.0;
};

struct LoopSnapOptions {
  double catch_px = 6.0;
  double room_px = 12.0;
  double hold_px = 9.0;
  int max_loop_hits = kMaxLoopHits; // 1 … kMaxLoopHits
  // The most hits a loop while both values are free (Throw, Place): of a thrown ball, and of
  // a ball at rest.
  int max_free_hits = 4;
  int max_free_rest_hits = 5;
  // The check plays this many loops (fewer of a long loop: kLoopCheckHits hits at most).
  int check_loops = 32;
  // Once a call has solved this many paths it follows no further lead (it follows one at
  // least): the rest wait for the next call (`more`), so that no mouse move waits long.
  int max_previews = 20;
};

struct LoopSnap {
  bool found = false;
  double a = 0.0; // the snapped values (a held value as asked)
  double b = 0.0;
  int loop_hits = 0;
  double loop_seconds = 0.0; // physics seconds
  double distance_px = 0.0;  // from what the hand asked
  bool held = false;         // kept from an earlier call: the hand has not left it yet
  bool on_line = false;      // one of a line of loops: it slides with the hand
  // Leads were left for the next call (max_previews): the same call again goes on with them.
  bool more = false;
  // What this call cost and met: paths solved, values worked out, values that closed the path
  // but did not pass the check (the ball lost, the loop drifting).
  int previews = 0;
  int solves = 0;
  int refused = 0;
};

// The hits the check plays at most.
inline constexpr int kLoopCheckHits = 64;
// A loop holds when, through the check, every hit lies within this (world units) of the same
// hit of the first loop, and leaves within this fraction of its speed: after the check the
// path still previews as closed (kClosedGap). A loop that the least error pushes the ball out
// of fast (a bounce on a hilltop) grows past it within the check; rounding alone does not.
// One that pushes it out slowly passes that, and is told by the growth itself: a start moved
// a little must not come back moved by more, loop after loop.
inline constexpr double kLoopDrift = 1e-7;

// Whether ball `ball` as it stands plays a loop that holds: `loops` loops of at most
// `max_loop_hits` hits (kLoopCheckHits hits at most), every one the same, and a loop that
// keeps a ball started the least bit beside it. Writes the loop's hits and seconds when given.
bool loop_holds(const LiveSetup& s, int ball, double g, int loops = 32,
                int max_loop_hits = kMaxLoopHits, int* loop_hits = nullptr,
                double* loop_seconds = nullptr);

namespace loop_detail {
// How a condition changes with the two dragged values, a pixel of each.
struct Slope {
  std::array<double, 4> a{};
  std::array<double, 4> b{};
};
// A loop found: where, and what it is.
struct Known {
  double a = 0.0, b = 0.0;
  int loop_hits = 0;
  double loop_seconds = 0.0;
  std::uint32_t conds = 0; // the conditions that hold there
  // One of a line of loops: the condition it was found by (`cond`) holds all along a line
  // through it. Its slope, where it was last measured, and where the played check last passed.
  bool on_line = false;
  int cond = 0;
  Slope slope{};
  double slope_a = 0.0, slope_b = 0.0;
  double checked_a = 0.0, checked_b = 0.0;
};
struct Spot {
  double a = 0.0, b = 0.0;
  std::uint32_t conds = 0;
};
} // namespace loop_detail

// A drag's loop snaps: what was found is remembered from one mouse move to the next (a move
// near a known loop costs no path at all while it is held), and so is what is held.
class LoopSnapper {
public:
  // A new drag: nothing known, nothing held.
  void reset();
  // The snap for what the hand asks of ball `ball` (gravity `g`, as preview_path takes it).
  // The ball's other values are read from `s`; what is remembered is forgotten when they, the
  // line or the gravity changed.
  LoopSnap snap(const LiveSetup& s, int ball, double g, const LoopAsk& ask,
                const LoopSnapOptions& o = {});
  // The loops found so far in this drag.
  int known() const noexcept { return static_cast<int>(known_.size()); }

private:
  std::vector<double> key_;
  std::vector<loop_detail::Known> known_;
  std::vector<loop_detail::Spot> refused_; // closed, but the check failed
  std::vector<loop_detail::Spot> tried_;   // the hand, where a lead was followed
  int held_ = -1;
};

// The whole search at once (it does not stop at max_previews), nothing remembered after it
// (and so nothing held).
LoopSnap find_loop_snap(const LiveSetup& s, int ball, double g, const LoopAsk& ask,
                        const LoopSnapOptions& o = {});

} // namespace bounce::plugin
