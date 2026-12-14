// SPDX-License-Identifier: GPL-3.0-only
// The path ahead: the hits previewed are the hits played, on every factory preset; a closed
// path is said closed (Sunflower's arches, a drop on a flat floor), a lost ball lost; the gap
// shrinks as a throw nears the one that closes.
#include "path_preview.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace bounce::plugin;
using test::same_bits;

namespace {

LiveSetup factory(const char* name) {
  for (const auto& e : factory_presets()) {
    if (e.name == name) {
      LiveSetup s;
      SetupLoadReport r;
      REQUIRE(load_preset(e, s, r));
      return s;
    }
  }
  FAIL("no factory preset named " << name);
  return {};
}

// The gravity the plugin plays a setup with (the Tempo lock's, when it is on).
double play_gravity(const LiveSetup& s) {
  if (s.tempo.lock) {
    if (const auto ref = tempo_lock_reference(s); ref.ok()) {
      return lock_gravity(ref.height, s.tempo.fall_beats);
    }
  }
  return s.gravity;
}

// The ball alone, played by the plugin's playback from t = 0 (its time shift put aside): its
// first `count` events within `seconds`.
std::vector<bounce::core::events::CollisionEvent> played(const LiveSetup& s, int ball, double g,
                                                          int count, double seconds) {
  LiveSetup one = s;
  one.gravity = g;
  one.balls = {s.balls[static_cast<std::size_t>(ball)]};
  one.balls[0].motion.shift_beats = 0.0;
  one.line_count = 0;
  one.extra_lines.clear();
  one.spare_singles.clear();
  LivePlayback pb;
  pb.reset(one);
  std::vector<bounce::core::events::CollisionEvent> all;
  double t = 0.0;
  while (t < seconds && static_cast<int>(all.size()) < count) {
    t = std::min(seconds, t + 0.05);
    pb.clear_diag_events();
    pb.advance_to(t);
    const auto evs = pb.diag_events();
    all.insert(all.end(), evs.begin(), evs.end());
  }
  if (static_cast<int>(all.size()) > count) {
    all.resize(static_cast<std::size_t>(count));
  }
  return all;
}

} // namespace

TEST_CASE("path preview: the hits shown are the first hits played, on every factory preset") {
  int balls = 0;
  long hits = 0;
  for (const auto& e : factory_presets()) {
    LiveSetup s;
    SetupLoadReport r;
    REQUIRE(load_preset(e, s, r));
    const double g = play_gravity(s);
    const int n = static_cast<int>(s.balls.size());
    const int step = std::max(1, n / 8);
    for (int b = 0; b < n; b += step) {
      CAPTURE(e.name);
      CAPTURE(b);
      const auto p = preview_path(s, b, g);
      REQUIRE(p.valid);
      const auto evs = played(s, b, g, kPreviewHits, kPreviewSeconds);
      REQUIRE(p.hits.size() == evs.size());
      for (std::size_t i = 0; i < evs.size(); ++i) {
        CHECK(same_bits(p.hits[i].t, evs[i].t));
        CHECK(same_bits(p.hits[i].at.x, evs[i].s));
        auto ev = evs[i];
        ev.ball_id = s.balls[static_cast<std::size_t>(b)].ball_id;
        CHECK(p.hits[i].note == map_pitch(s.pitch, ev));
      }
      CHECK((p.end == PathEnd::Hits) == (static_cast<int>(p.hits.size()) == kPreviewHits));
      ++balls;
      hits += static_cast<long>(p.hits.size());
    }
  }
  MESSAGE(balls << " balls, " << hits << " hits the same as played");
  CHECK(balls >= 21);
}

TEST_CASE("path preview: each of Sunflower's arches is a closed path of two square hits") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  for (int b = 0; b < static_cast<int>(s.balls.size()); ++b) {
    CAPTURE(b);
    const auto p = preview_path(s, b, g);
    REQUIRE(p.hits.size() == static_cast<std::size_t>(kPreviewHits));
    CHECK(p.closed());
    CHECK(p.loop_hits() == 2);
    CHECK(p.gap.first == 0);
    // Every arch lasts the centre ball's bounce, 2 × the Fall; the loop is there and back.
    const double beats = p.loop_seconds() * beats_per_physics_second(true, s.tempo.bpm);
    CHECK(beats == doctest::Approx(4.0 * s.tempo.fall_beats).epsilon(1e-9));
    for (const auto& h : p.hits) {
      CHECK(h.is_square());
    }
  }
}

TEST_CASE("path preview: a throw a little off is open, and its gap shrinks as it nears") {
  auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 5;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
  PreviewOptions o;
  o.near = 1.0;
  double last = 1e9;
  for (const double off : {0.08, 0.04, 0.02, 0.01}) {
    s.balls[static_cast<std::size_t>(b)].init.vx = vx * (1.0 + off);
    const auto p = preview_path(s, b, g, o);
    CAPTURE(off);
    CHECK_FALSE(p.closed());
    REQUIRE(p.gap.found());
    CHECK(p.gap.first == 0);
    CHECK(p.gap.again == 2);
    CHECK(p.gap.distance < last);
    CHECK_FALSE(p.hits[0].is_square());
    last = p.gap.distance;
  }
  CHECK(last < 0.2);
  // With no reach asked for, an open gap is not reported.
  CHECK_FALSE(preview_path(s, b, g).gap.found());
}

TEST_CASE("path preview: a drop on a flat floor closes after one hit") {
  const auto s = factory("Nautilus");
  const double g = play_gravity(s);
  const auto p = preview_path(s, 2, g);
  REQUIRE(p.hits.size() == static_cast<std::size_t>(kPreviewHits));
  CHECK(p.closed());
  CHECK(p.loop_hits() == 1);
  CHECK(p.hits[0].is_square());
}

TEST_CASE("path preview: a ball thrown over the rim is lost, a slow ball stops at the horizon") {
  auto s = factory("Sunflower");
  const double g = play_gravity(s);
  auto& ball = s.balls[0];
  ball.init.vx = 0.0;
  ball.init.vy = 0.0;
  ball.init.x0 = 40.0; // far off the line's end: nothing under it
  auto p = preview_path(s, 0, g);
  CHECK(p.valid);
  CHECK(p.hits.empty());
  CHECK(p.end == PathEnd::Lost);

  s = factory("Sunflower");
  s.balls[0].init.vx = 0.0;
  s.balls[0].motion.gravity = kMinBallGravity; // a drop of 2.6 units then lasts 23 s
  PreviewOptions o;
  o.max_seconds = 10.0;
  p = preview_path(s, 0, g, o);
  CHECK(p.hits.empty());
  CHECK(p.end == PathEnd::Horizon);
  o.max_seconds = kPreviewSeconds;
  p = preview_path(s, 0, g, o);
  CHECK(p.hits.size() == 1); // at 23 s, then every 46 s: the second lies past 60 s
  CHECK(p.end == PathEnd::Horizon);

  CHECK_FALSE(preview_path(s, -1, g).valid);
  CHECK_FALSE(preview_path(s, 99, g).valid);
  CHECK_FALSE(preview_path(s, 1, 0.0).valid);
}
