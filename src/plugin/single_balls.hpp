// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.9: single balls and throws (JUCE-free, so the tests reach it).
//
// A setup's balls are the ball lines' (at rest, each at its own spot on its line or, with
// none, in its arranged slot: evenly) and the single balls, placed by hand and perhaps thrown
// (live_playback.hpp: LiveSetup::balls, line's first). The Balls parameter counts every ball
// (D60). A ball dragged off a ball line becomes single where it is dropped (D61); dropped
// back on a ball line it is the line's again, at the spot where it was dropped. Neither moves
// the line's other balls: they keep their spots (BallMotion::line_t). A spot that falls on
// the ball's arranged slot is forgotten again, so a line whose balls are all back in their
// slots spreads evenly when its count changes, as before. A spot is a fraction of the way
// from P0 to P1: the line's balls follow its ends. A single ball's throw is its start
// velocity, drawn as an arrow from its centre to where it would be kThrowArrowSeconds later
// without gravity (D62). Each edit below keeps every other ball's place bit for bit, except
// the arranged balls of a line whose count changes (placed afresh, regenerate_line_balls());
// ids follow the order (line's 0 …, then the single balls).

#include "live_playback.hpp"

namespace bounce::plugin {

// The arrow's length is the throw's speed times this (seconds; physics seconds under the
// Tempo lock, as the speed is).
inline constexpr double kThrowArrowSeconds = 0.25;
// A typed throw's speed along each axis is kept within this (world units a second).
inline constexpr double kMaxThrowSpeed = 1000.0;

enum class BallEditResult {
  Done,
  NotSingle,   // the ball is not a single ball (or no such ball)
  NotOnLine,   // the ball is not one of the line's (or no such ball)
  Full,        // no room for another ball or line
  LastBall,    // removing it would leave no ball: Balls is at least 1
  SparesWait,  // single balls are out of play (Balls lowered): the line holds none until they are back
  Unchanged,   // already so
  LastLine,    // the only ball line: it stays (it sets the tempo)
};

inline bool is_single(const LiveSetup& s, int ball) {
  return ball >= 0 && ball < static_cast<int>(s.balls.size()) &&
         s.balls[static_cast<std::size_t>(ball)].single;
}
inline bool is_line_ball(const LiveSetup& s, int ball) {
  return ball >= 0 && ball < static_cast<int>(s.balls.size()) &&
         !s.balls[static_cast<std::size_t>(ball)].single;
}

// Line ball `ball` taken off its ball line to `at`, at rest: it becomes the newest single ball
// (its index is written to `out_ball`); the line's others stay where they are, one fewer.
// Balls stays the same.
BallEditResult take_off_line(LiveSetup& s, int ball, bounce::core::curve::Vec2 at, int& out_ball);
// Single ball `ball` back on ball line `line`, at spot `t` (0 … 1, clamped): the line holds
// one more, the others where they are; the ball takes its rank among them by spot. Its place
// and throw are forgotten. Balls stays the same. SparesWait while single balls are out of
// play (the line then holds none; raising Balls brings them back first).
BallEditResult return_to_line(LiveSetup& s, int ball, int line, double t);
// Line ball `ball`'s spot on its line, 0 … 1 (its own, else its arranged slot's); negative for
// no line ball.
double line_spot(const LiveSetup& s, int ball);
// A ball put back on line `line` at spot `t`: its rank among the line's balls, and the spot
// of its arranged slot there (the place it snaps to: where it was, when it came off the line
// and the others stayed).
int return_slot(const LiveSetup& s, int line, double t);
// The ball line holding line ball `ball`, and the index of a line's first ball; -1 for none.
int line_of_ball(const LiveSetup& s, int ball);
int first_ball_of_line(const LiveSetup& s, int line);
double return_arranged_spot(const LiveSetup& s, int line, double t);
// A new line starts with one ball. A count edit removes an extra line
// at zero on release. During a drag, keep it available for further changes.
BallEditResult add_ball_line(LiveSetup& s, bounce::core::curve::Vec2 a, bounce::core::curve::Vec2 b);
BallEditResult change_line_balls(LiveSetup& s, int line, int delta, bool remove_empty = true);
// Ball line `line` removed with every ball on it; the single balls stay where they are, and
// so do the other lines' balls. Removing the first line (the tempo's reference) makes the
// next one first. LastLine when it is the only line; LastBall when no ball would be left;
// Unchanged when there is no such line.
BallEditResult remove_ball_line(LiveSetup& s, int line);
void reset_balls(LiveSetup& s);
// A new single ball at rest at `at` (the newest: its index is written to `out_ball`); every
// other ball kept bit for bit. Balls one more. Full at kMaxLiveBalls; SparesWait while single
// balls are out of play.
BallEditResult add_single(LiveSetup& s, bounce::core::curve::Vec2 at, int& out_ball);
// Single ball `ball` removed: Balls one fewer. LastBall when it is the only ball.
BallEditResult remove_single(LiveSetup& s, int ball);
// Single ball `ball` moved to `at` (its throw kept; off the drawn line, if it was on it), or
// thrown at `v` (its place kept; a ball on the drawn line is thrown along it: `v` turned
// along the line there).
BallEditResult move_single(LiveSetup& s, int ball, bounce::core::curve::Vec2 at);
BallEditResult throw_single(LiveSetup& s, int ball, bounce::core::curve::Vec2 v);
// Single ball `ball` put on the drawn line (curve_roll.hpp: it rolls), at the line's point
// nearest `at`, its throw turned along the line there. NotOnLine where the line is upright
// or there is none (nothing changes).
BallEditResult put_on_curve(LiveSetup& s, int ball, bounce::core::curve::Vec2 at);
// Single ball `ball` taken off the drawn line where it is (it flies and bounces again).
BallEditResult free_from_curve(LiveSetup& s, int ball);
// The throw's arrow tip (world units): the ball's place plus its velocity × kThrowArrowSeconds.
bounce::core::curve::Vec2 throw_tip(const LiveBallSpec& b);
// The throw an arrow tip gives: (tip − place) / kThrowArrowSeconds.
bounce::core::curve::Vec2 throw_from_tip(const LiveBallSpec& b, bounce::core::curve::Vec2 tip);

// The ball's first flight under gravity `g`, as the plugin plays it (the live path's contact
// search): up to its first contact with the line (`hit`, at `t` seconds), or, when it meets
// none, `hit` false. Off the audio thread (it copies the setup).
using bounce::live::FirstFlight;
FirstFlight first_flight(const LiveSetup& s, int ball, double g);

} // namespace bounce::plugin
