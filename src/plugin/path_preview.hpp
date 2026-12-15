// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The path ahead (JUCE-free, so the tests reach it).
//
// A ball's next hits, as the plugin will play them: the same contact search, one ball alone
// (balls never meet, so a ball alone flies as it does among the others). The editor draws the
// path dotted through these hits while a ball is placed or thrown, so that what a throw does
// is seen before Play. A ball's time shift moves its hits in time, not in place: the times
// here count from the ball's own launch.
//
// It also says how near the path is to closing on itself, for the eye (nothing is snapped):
//   - a hit is square when the ball leaves along the line's normal: it then goes back the way
//     it came. So it does after a hit that sends it straight up: it rises to a stop and falls
//     the way it rose. Two such turns, or one for a ball that started at rest, make a loop;
//   - the gap: two hits of the path, the later one near the earlier and leaving nearly the
//     same way. A gap of nothing is a closed path: from then on the ball repeats.

#include "live_playback.hpp"

#include <vector>

namespace bounce::plugin {

inline constexpr int kPreviewHits = 10;
// Physics seconds ahead at most, so that a slow ball cannot hold up the editor.
inline constexpr double kPreviewSeconds = 60.0;
// A hit is square when the sine of the angle between its leaving flight and the normal is
// within this.
inline constexpr double kSquareSine = 1e-6;
// Two hits are the same hit when they lie within this (world units) and leave with speeds
// within this fraction of each other.
inline constexpr double kClosedGap = 1e-7;
// A later hit is "nearly the same way" as an earlier one when their leaving velocities differ
// by less than this fraction of the speed (about 20 degrees).
inline constexpr double kGapTurn = 0.35;

struct PreviewHit {
  double t = 0.0; // physics seconds from the ball's launch
  bounce::core::curve::Vec2 at{};
  bounce::core::curve::Vec2 normal{0.0, 1.0}; // unit, towards the side the ball leaves on
  bounce::core::engine::BallisticInit leave{}; // the flight it leaves on, from `at`
  double impact_speed = 0.0;
  int note = -1;       // the note it plays
  double square = 0.0; // sine of the angle between the leaving flight and the normal
  bool is_square() const noexcept { return square >= -kSquareSine && square <= kSquareSine; }
};

// Why the path stops where it does.
enum class PathEnd {
  Hits,    // the hits asked for were found
  Lost,    // it meets no line again: off an end, over a rim, or through the line
  Rest,    // it comes to rest on the line
  Horizon, // its next hit lies past the seconds allowed
};

// Hit `again` nearly repeats hit `first` (first < again).
struct PathGap {
  int first = -1;
  int again = -1;
  double distance = 0.0; // between the two hits, world units
  double turn = 0.0;     // |difference of the leaving velocities| / speed
  bool closed = false;   // the same hit: the path repeats every (again − first) hits
  bool found() const noexcept { return first >= 0; }
};

struct PathPreview {
  bool valid = false; // a ball and a gravity to fly it with
  bounce::core::engine::BallisticInit start{}; // the first flight
  std::vector<PreviewHit> hits;
  PathEnd end = PathEnd::Lost;
  PathGap gap{};
  bool closed() const noexcept { return gap.closed; }
  // A closed path's loop: how many hits, and how long (physics seconds).
  int loop_hits() const noexcept { return gap.closed ? gap.again - gap.first : 0; }
  double loop_seconds() const noexcept {
    return gap.closed ? hits[static_cast<std::size_t>(gap.again)].t -
                            hits[static_cast<std::size_t>(gap.first)].t
                      : 0.0;
  }
};

struct PreviewOptions {
  int max_hits = kPreviewHits;
  double max_seconds = kPreviewSeconds;
  // An open gap is reported when the two hits lie within this (world units); 0: only a closed
  // path is.
  double near = 0.0;
  // The mapping the notes are named with (nullptr: the setup's).
  const PitchMap* pitch = nullptr;
};

// Ball `ball`'s path under gravity `g` (the ball's own gravity, when it has one, is used
// instead). Off the audio thread (it copies the line).
PathPreview preview_path(const LiveSetup& s, int ball, double g, const PreviewOptions& o = {});

// The gap of `hits`: a closed pair when there is one (the shortest loop, the earliest), else
// the first pair within `near` whose flights leave nearly the same way (the shortest loop,
// the earliest). Not found otherwise.
PathGap find_gap(const std::vector<PreviewHit>& hits, double near);

} // namespace bounce::plugin
