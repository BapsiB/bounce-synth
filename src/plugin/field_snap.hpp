// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The ball panel's fields dragged (JUCE-free, so the tests reach it).
//
// A field of the ball panel is dragged up or down on its number, and catches the values that
// mean something for that ball, so that a loop, or a ball in time with the others, is found
// with one number and no maths. Typing never snaps. What each field catches:
//   - Speed X, Speed Y, Position X, Position Y: the values that close the ball's path, every
//     other value kept (loop_snap.hpp, whose rules hold here in the field's own pixels);
//   - Ball gravity, a ball whose path is closed and goes straight up and down, or that is
//     dropped from rest: its path is closed at any gravity and only its length changes. The
//     gravities that put the loop in a simple ratio to the main pulse (kPulseRatios);
//   - Ball gravity, any other thrown ball: the gravities at which its path closes;
//     (a ball at rest whose path is open stays open at any gravity: nothing is offered);
//   - Time shift: when the ball has a loop, whole loops and 1/2, 1/3, 2/3, 1/4, 3/4 of one;
//     else whole beats, halves and quarters. Earlier or later.
// The main pulse is the bounce of a ball dropped from the ball line at the centre (the Tempo
// lock's reference fall, there and back: 2 × Fall beats), the time grid's "centre"; one beat
// when no line lies under the ball line there.
// A pixel of drag changes a value by field_rate(). A value nothing catches is rounded as a
// hand would type it (field_value()); a caught one is exact.

#include "loop_snap.hpp"

#include <span>
#include <string>

namespace bounce::plugin {

enum class BallField { Gravity, X, Y, Vx, Vy, Shift };

// What a pixel changes: world units (X, Y), world units a second (Vx, Vy), beats (Shift); of
// Gravity, the part of itself (1 % a pixel).
double field_rate(BallField f);

// The value `px` pixels up from `start`, held to the field's range where it has one (gravity,
// shift). `unit`: one unit as the field shows it, in the value's own (a speed's "note a beat");
// the value is rounded, as shown, to the decimal step just under a pixel's change. At 0 px it
// is `start` itself.
double field_value(BallField f, double start, double px, double unit = 1.0);

// p of the ball's loops last as long as q main pulses.
struct PulseRatio {
  int p = 1;
  int q = 1;
};
inline constexpr PulseRatio kPulseRatios[] = {{1, 1}, {2, 1}, {1, 2}, {3, 2}, {2, 3}, {4, 3},
                                              {3, 4}, {3, 1}, {1, 3}, {4, 1}, {1, 4}};

// The main pulse in physics seconds, under gravity `g`. `beat`: it is one beat, there being no
// bounce at the centre to measure.
double main_pulse_seconds(const LiveSetup& s, double g, double beats_per_second,
                          bool* beat = nullptr);

struct FieldSnap {
  bool found = false;
  double value = 0.0; // what the field takes: the caught value, or the one asked
  std::string words;  // what was caught ("3 : 2 with the main pulse"); empty when nothing
  double distance_px = 0.0;
  bool held = false; // kept from an earlier call
  bool more = false; // the search was cut short: the same call again goes on with it
  int previews = 0;  // paths solved (the loop search's)
};

// One drag of one field: reset() at the press, then snap() at every move. The setup given is
// the one being edited: the ball's other values are read from it.
class FieldSnapper {
public:
  void reset();
  // `asked`: what the hand asks for (field_value()). `g`: the gravity of the balls that have
  // none of their own. `beats_per_second`: beats in a physics second.
  FieldSnap snap(const LiveSetup& s, int ball, BallField f, double asked, double g,
                 double beats_per_second);

private:
  FieldSnap snap_gravity(const LiveSetup& s, int ball, double asked, double g,
                         double beats_per_second);
  FieldSnap snap_shift(double asked, double beats_per_second);

  LoopSnapper loops_;
  // The ball as the drag first met it: its path, and the gravity it was flown at.
  bool known_ = false;
  PathPreview path_;
  double gravity_ = 0.0;
  bool holding_ = false; // a ratio or a fraction caught
  double held_ = 0.0;    // its value
};

} // namespace bounce::plugin
