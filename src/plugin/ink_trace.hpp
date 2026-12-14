// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.5: the orbit trace (§ 6 idea 5; study 1's `traceSpan`, D33). Each flight leaves a faint
// stipple along its arc, at the ball's centre. A periodic orbit prints the same arcs over and
// over and becomes one sharp figure; a chaotic one turns into a fog. The engine's exactness
// (no drift) becomes something you can see.
//
// The editor knows each ball's place at its frames and every hit's place and time, nothing
// in between. Between two of these, a ball is in one free flight under gravity, so its arc
// is the parabola through the two points in the time between them: the trace follows the
// true flight, not the chords between frames, and does not cut the corners at the hits.
// A ball's path is not joined across a restart, a jump back in time, a gap of more than
// kTraceMaxGap, or while it is settled.
//
// The grains are kept in a ring of kTraceCap; past it the oldest are lifted as new ones come,
// so old flights fade as new ones print. A grain is not laid where the paper already holds
// kTraceMaxInk (a figure saturates there instead of piling without end). A new program (or a
// new number of balls) starts a new trace: the old one is lifted, kTraceLiftPerFrame grains
// a frame. Turning the trace off lifts it the same way.
//
// JUCE-free; message thread only. update() does not allocate, except the first time a ball
// index is used.

#include "ink_buffer.hpp"
#include "ink_scene.hpp"

#include <cstdint>
#include <vector>

namespace bounce::plugin::ink {

// Study 1's trace (tools/style-studies/bank.html: traceInk 0.2; study.js: grain 0.9 px,
// a grain every 2.2 px of arc, scattered 0.25 px).
inline constexpr double kTraceShare = 0.2;
inline constexpr double kTraceGrain = 0.9; // canvas px
inline constexpr double kTraceStep = 2.2;  // canvas px of arc per grain
inline constexpr double kTraceScatter = 0.25;
// Grains on the paper at most (study 3, the orbit page, kept 160 000 for two balls).
inline constexpr int kTraceCap = 200000;
// No grain is laid over a device pixel already holding this much ink (3 full coats); no
// pixel holds more than this and one grain's ink (kTraceShare of kFull) from the trace.
inline constexpr int kTraceMaxInk = 3 * kFull;
// At most this many grains laid in one frame: past it the grains are spread further apart.
inline constexpr int kTraceGrainsPerFrame = 4000;
// An old trace is lifted this many grains a frame.
inline constexpr int kTraceLiftPerFrame = 20000;
// Frames further apart than this (seconds of the program's time) are not joined.
inline constexpr double kTraceMaxGap = 0.5;

class OrbitTrace {
public:
  OrbitTrace(); // the ring (allocates)

  // The buffer was replaced or cleared: nothing of the trace is on it any more.
  void forget() noexcept;
  // Lifts every grain now (before the view changes: they are in its pixels).
  void drop(InkBuffer& buffer) noexcept;

  // One frame. `balls` are where the balls are at `motion.t`; `strikes` the hits since the
  // last frame (their ball and t), oldest first. With `motion.live` false nothing is laid
  // and the trace stays as it is.
  void update(InkBuffer& buffer, const View& view, const Motion& motion, const BallSpot* balls,
              int count, const Strike* strikes, int n_strikes);

  int grains() const noexcept { return len_; }           // on the paper
  int last_laid() const noexcept { return last_laid_; }  // by the last update()
  int lifting() const noexcept { return to_lift_; }      // of an old trace, still to lift

private:
  struct Point {
    bool on = false; // the ball's path goes on from here
    double t = 0.0;  // program seconds
    double x = 0.0;  // world units
    double y = 0.0;
  };
  struct Span {
    Point a, b;
    double gravity;
  };

  void pop(InkBuffer& buffer) noexcept;
  void lift_old(InkBuffer& buffer) noexcept;
  void reach(int ball, double t, double x, double y, double gravity);
  void lay(InkBuffer& buffer, const View& view);

  std::vector<float> x_, y_; // the ring, canvas px
  int head_ = 0;
  int len_ = 0;
  int to_lift_ = 0; // the oldest grains of the ring that belong to an old trace

  std::vector<Point> last_; // per ball
  std::vector<Span> spans_; // this frame's flights (capacity fixed)
  int n_spans_ = 0;
  bool was_live_ = false;
  bool has_run_ = false;
  std::uint64_t run_ = 0;
  int run_count_ = -1;
  std::uint64_t leg_ = 0;
  double last_t_ = 0.0;
  int last_laid_ = 0;
  Rng rng_{53};
};

} // namespace bounce::plugin::ink
