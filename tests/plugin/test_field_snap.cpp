// SPDX-License-Identifier: GPL-3.0-only
// The ball panel's fields dragged: each place and speed lands exactly on the value that closes
// the path (Sunflower's throws, by Speed X alone); gravity puts a closed path's loop in a simple
// ratio to the main pulse, and closes a thrown ball's path; the time shift takes exact fractions
// of the ball's loop, or of a beat; nothing is caught far from all of these, and a value nothing
// catches is the hand's, rounded as it would be typed.
#include "field_snap.hpp"
#include "line_shapes.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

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

double play_gravity(const LiveSetup& s) {
  if (s.tempo.lock) {
    if (const auto ref = tempo_lock_reference(s); ref.ok()) {
      return lock_gravity(ref.height, s.tempo.fall_beats);
    }
  }
  return s.gravity;
}

double beats(const LiveSetup& s) { return beats_per_physics_second(s.tempo.lock, s.tempo.bpm); }

LiveBallSpec& ball(LiveSetup& s, int b) { return s.balls[static_cast<std::size_t>(b)]; }

double& value_of(LiveSetup& s, int b, BallField f) {
  auto& spec = ball(s, b);
  switch (f) {
  case BallField::Gravity: return spec.motion.gravity;
  case BallField::X: return spec.init.x0;
  case BallField::Y: return spec.init.y0;
  case BallField::Vx: return spec.init.vx;
  case BallField::Vy: return spec.init.vy;
  case BallField::Shift: break;
  }
  return spec.motion.shift_beats;
}

// A drag from `start`, a pixel a move as far as `px`, the search let finish at each.
FieldSnap dragged(LiveSetup& s, int b, BallField f, double start, int px) {
  FieldSnapper snapper;
  FieldSnap r;
  for (int i = 1; i <= std::abs(px); ++i) {
    const double asked = field_value(f, start, px < 0 ? -i : i);
    do {
      r = snapper.snap(s, b, f, asked, play_gravity(s), beats(s));
    } while (r.more);
    value_of(s, b, f) = r.value;
  }
  return r;
}

} // namespace

TEST_CASE("field drag: an uncaught value is the hand's, rounded as it would be typed") {
  CHECK(same_bits(field_value(BallField::X, 0.123456, 0.0), 0.123456)); // not moved: itself
  CHECK(same_bits(field_value(BallField::X, 2.61025, 8.0), 2.71));      // 80 px a unit
  CHECK(same_bits(field_value(BallField::Y, 1.0, -80.0), 0.0));
  CHECK(same_bits(field_value(BallField::Vx, 1.0, 40.0), 2.0));
  CHECK(field_value(BallField::Vx, 0.0, 30.0, 0.75) == doctest::Approx(0.75)); // "1" shown
  CHECK(same_bits(field_value(BallField::Gravity, 5.0, 1.0), 5.05)); // 1 % a pixel
  CHECK(field_value(BallField::Gravity, 5.0, 139.3) == doctest::Approx(20.0).epsilon(0.01));
  CHECK(same_bits(field_value(BallField::Gravity, 0.011, -500.0), kMinBallGravity));
  CHECK(same_bits(field_value(BallField::Gravity, 9000.0, 500.0), kMaxBallGravity));
  CHECK(same_bits(field_value(BallField::Shift, 0.0, 50.0), 1.0)); // 50 px a beat
  CHECK(same_bits(field_value(BallField::Shift, 15.0, 400.0), kMaxShiftBeats));
}

TEST_CASE("field drag: Sunflower's throws are found by Speed X alone") {
  const auto preset = factory("Sunflower");
  for (int b = 0; b < static_cast<int>(preset.balls.size()); ++b) {
    CAPTURE(b);
    auto s = preset;
    const double want = ball(s, b).init.vx;
    // From a speed typed 30 px short of the arch, the hand brought 3 px past it.
    const double start = std::round((want - 30.0 * field_rate(BallField::Vx)) * 10.0) / 10.0;
    ball(s, b).init.vx = start;
    const int px = static_cast<int>(std::lround((want - start) / field_rate(BallField::Vx))) + 3;
    const auto r = dragged(s, b, BallField::Vx, start, px);
    // (Some balls have another loop of as few hits within the hold of their arch: the hand,
    // coming from that side, may be held by it first. Asked afresh, the arch is the nearest.)
    FieldSnapper fresh;
    const auto there = fresh.snap(s, b, BallField::Vx, want + 0.02, play_gravity(s), beats(s));
    REQUIRE(there.found);
    CHECK(std::abs(there.value - want) <= 1e-9);
    CHECK(there.words == "loop of 2 hits");
    REQUIRE(r.found);
    CHECK(loop_holds(s, b, play_gravity(s)));
    INFO("dragged to " << r.value << ", the arch's " << want);
    CHECK(std::abs(r.value - want) <= 1e-9);
  }
}

TEST_CASE("field drag: a place and Speed Y land where the path closes, and nothing far from it") {
  const auto preset = factory("Sunflower");
  const double g = play_gravity(preset);
  for (const auto f : {BallField::X, BallField::Y, BallField::Vy}) {
    CAPTURE(static_cast<int>(f));
    auto s = preset;
    const double want = value_of(s, 11, f);
    FieldSnapper snapper;
    const auto r = snapper.snap(s, 11, f, want + 4.0 * field_rate(f), g, beats(s));
    REQUIRE(r.found);
    CHECK(std::abs(r.value - want) <= 1e-9);
    CHECK(r.distance_px == doctest::Approx(4.0).epsilon(1e-6));
    snapper.reset();
    const double far = want + 30.0 * field_rate(f);
    const auto none = snapper.snap(s, 11, f, far, g, beats(s));
    CHECK_FALSE(none.found);
    CHECK(same_bits(none.value, far));
    CHECK(none.words.empty());
  }
}

TEST_CASE("field drag: a closed path that gravity leaves closed takes a simple ratio to the main pulse") {
  // Dropped on level steps (Pendulum, Nautilus), thrown straight up (Nine worlds).
  for (const char* name : {"Pendulum", "Nautilus", "Nine worlds"}) {
    const auto preset = factory(name);
    const double g = play_gravity(preset);
    const double pulse = main_pulse_seconds(preset, g, beats(preset));
    if (preset.tempo.lock) {
      CHECK(pulse * beats(preset) == doctest::Approx(2.0 * preset.tempo.fall_beats));
    }
    double worst = 0.0;
    for (int b = 0; b < static_cast<int>(preset.balls.size()); ++b) {
      const auto before = preview_path(preset, b, g);
      REQUIRE(before.closed());
      for (const auto& ratio : kPulseRatios) {
        CAPTURE(name);
        CAPTURE(b);
        CAPTURE(ratio.p);
        CAPTURE(ratio.q);
        const double want = pulse * ratio.q / ratio.p;
        // Where the ratio lies, by halving: the loop is shorter the stronger the gravity.
        double lo = kMinBallGravity, hi = kMaxBallGravity;
        auto s = preset;
        const auto seconds = [&](double at) {
          ball(s, b).motion.gravity = at;
          PreviewOptions o;
          o.max_hits = 8;
          o.max_seconds = 1e6;
          return preview_path(s, b, g, o).loop_seconds();
        };
        for (int i = 0; i < 40; ++i) {
          const double mid = std::sqrt(lo * hi);
          (seconds(mid) > want ? lo : hi) = mid;
        }
        FieldSnapper snapper;
        const auto r = snapper.snap(preset, b, BallField::Gravity, lo * 1.04, g, beats(preset));
        REQUIRE(r.found);
        CHECK(r.words == std::to_string(ratio.p) + " : " + std::to_string(ratio.q) +
                             " with the main pulse");
        CHECK(r.distance_px == doctest::Approx(3.94).epsilon(0.01));
        ball(s, b).motion.gravity = r.value;
        const auto after = preview_path(s, b, g);
        CHECK(after.closed());
        CHECK(after.loop_hits() == before.loop_hits());
        worst = std::max(worst, std::abs(after.loop_seconds() / want - 1.0));
      }
    }
    CHECK(worst <= 1e-13);
    MESSAGE(name << ": the loop's length off its ratio by at most " << worst);
  }
}

TEST_CASE("field drag: a ratio is held to 9 px, then let go") {
  const auto s = factory("Pendulum");
  const double g = play_gravity(s);
  FieldSnapper snapper;
  const auto at = [&](double px) {
    return snapper.snap(s, 0, BallField::Gravity, g * std::pow(1.01, px), g, beats(s));
  };
  CHECK_FALSE(at(7.0).found); // ball 0 hangs over the centre: 1 : 1 at the main gravity
  const auto caught = at(5.0);
  REQUIRE(caught.found);
  CHECK_FALSE(caught.held);
  CHECK(caught.value == doctest::Approx(g).epsilon(1e-12));
  const auto held = at(8.5);
  CHECK(held.found);
  CHECK(held.held);
  CHECK(same_bits(held.value, caught.value));
  CHECK_FALSE(at(9.5).found);
  CHECK_FALSE(at(8.5).found); // let go: caught again only from 6 px
  const auto between = at(29.0); // half way to 4 : 3
  CHECK_FALSE(between.found);
  CHECK(between.words.empty());
}

TEST_CASE("field drag: without a line under the centre the ratios are to the beat") {
  auto s = factory("Pendulum");
  bool beat = true;
  main_pulse_seconds(s, 11.0, 2.0, &beat);
  CHECK_FALSE(beat);
  s.line_p0.y = s.line_p1.y = -50.0;
  CHECK(main_pulse_seconds(s, 11.0, 2.0, &beat) == doctest::Approx(0.5));
  CHECK(beat);
}

TEST_CASE("field drag: a thrown ball's gravity lands where its path closes") {
  const auto preset = factory("Sunflower");
  const double g = play_gravity(preset);
  for (const int b : {0, 5, 11}) {
    CAPTURE(b);
    for (const double px : {-4.0, 4.0}) {
      auto s = preset;
      ball(s, b).motion.gravity = g * std::pow(1.01, px);
      FieldSnapper snapper;
      const auto r =
          snapper.snap(s, b, BallField::Gravity, ball(s, b).motion.gravity, g, beats(s));
      REQUIRE(r.found);
      CHECK(std::abs(r.value - g) <= 1e-9);
      CHECK(r.words == "loop of 2 hits");
      CHECK(r.distance_px == doctest::Approx(4.0).epsilon(1e-6));
      ball(s, b).motion.gravity = r.value;
      CHECK(preview_path(s, b, g).closed());
      CHECK(loop_holds(s, b, g));
    }
  }
  // Moving the gravity does not make the search forget: the drag's own value is not in its key.
  auto s = preset;
  const auto r = dragged(s, 5, BallField::Gravity, 4.5, 11);
  CHECK(r.found);
  CHECK(std::abs(r.value - g) <= 1e-9);
}

TEST_CASE("field drag: a ball at rest on an open path is offered no gravity") {
  const auto s = factory("Three ages");
  const double g = play_gravity(s);
  FieldSnapper snapper;
  for (int px = -300; px <= 300; px += 2) {
    const double asked = g * std::pow(1.01, px);
    const auto r = snapper.snap(s, 1, BallField::Gravity, asked, g, beats(s));
    CHECK_FALSE(r.found);
    CHECK(same_bits(r.value, asked));
  }
}

TEST_CASE("field drag: a ball at rest on the Parabola, down, over and straight up the other side") {
  // One place of the line of loops of 4 hits (test_loop_snap.cpp), reached by each field.
  auto s = make_default_live_setup();
  REQUIRE(apply_line_shape(s, LineShape::Parabola, 0) == ShapeResult::Done);
  ball(s, 0).init.x0 = 2.4;
  ball(s, 0).init.y0 = 4.3;
  const double g = play_gravity(s);
  auto r = dragged(s, 0, BallField::Y, 4.2, 10); // 0.0125 a pixel: the line is at 4.32
  REQUIRE(r.found);
  CHECK(r.words == "loop of 4 hits");
  CHECK(loop_holds(s, 0, g));
  const double y = r.value;
  // Across, its height kept: the same place again, from either side.
  for (const double px : {-4.0, 5.0}) {
    FieldSnapper snapper;
    r = snapper.snap(s, 0, BallField::X, 2.4 + px * field_rate(BallField::X), g, beats(s));
    REQUIRE(r.found);
    CHECK(r.words == "loop of 4 hits");
    CHECK(std::abs(r.value - 2.4) < 1e-9);
  }
  // Gravity keeps the path and changes the loop's length only: the ratios to the main pulse.
  ball(s, 0).init.y0 = y;
  const double pulse = main_pulse_seconds(s, g, beats(s));
  const double loop = preview_path(s, 0, g).loop_seconds();
  for (const auto& ratio : {PulseRatio{1, 2}, PulseRatio{1, 3}, PulseRatio{1, 4}}) {
    CAPTURE(ratio.q);
    const double want = g * std::pow(loop / (pulse * ratio.q), 2.0);
    FieldSnapper snapper;
    r = snapper.snap(s, 0, BallField::Gravity, want * 1.03, g, beats(s));
    REQUIRE(r.found);
    CHECK(r.words == "1 : " + std::to_string(ratio.q) + " with the main pulse");
    auto there = s;
    ball(there, 0).motion.gravity = r.value;
    const auto p = preview_path(there, 0, g);
    CHECK(p.loop_hits() == 4);
    CHECK(p.loop_seconds() == doctest::Approx(pulse * ratio.q).epsilon(1e-12));
    CHECK(loop_holds(there, 0, g));
  }
  // And the time shift takes parts of that loop.
  FieldSnapper snapper;
  const double half = 0.5 * loop * beats(s);
  r = snapper.snap(s, 0, BallField::Shift, half + 0.06, g, beats(s));
  REQUIRE(r.found);
  CHECK(r.words == "1/2 loop later");
  CHECK(std::abs(r.value - half) < 1e-12);
}

TEST_CASE("field drag: the time shift takes exact fractions of the ball's loop") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const double loop = preview_path(s, 3, g).loop_seconds() * beats(s);
  REQUIRE(loop == doctest::Approx(8.0).epsilon(1e-9));
  struct Case {
    double part;
    const char* words;
  };
  for (const auto& c : {Case{1.0 / 2.0, "1/2 loop later"}, Case{1.0 / 3.0, "1/3 loop later"},
                        Case{2.0 / 3.0, "2/3 loop later"}, Case{1.0 / 4.0, "1/4 loop later"},
                        Case{3.0 / 4.0, "3/4 loop later"}, Case{1.0, "1 loop later"},
                        Case{2.0, "2 loops later"}, Case{4.0 / 3.0, "1 1/3 loops later"},
                        Case{-1.0 / 3.0, "1/3 loop earlier"}, Case{0.0, "no shift"}}) {
    CAPTURE(c.words);
    FieldSnapper snapper;
    const double want = c.part * loop;
    const double asked = want + (want > 15.0 ? -0.08 : 0.08);
    const auto r = snapper.snap(s, 3, BallField::Shift, asked, g, beats(s));
    REQUIRE(r.found);
    CHECK(std::abs(r.value - want) <= 4e-15);
    CHECK(r.words == c.words);
  }
  FieldSnapper snapper;
  const auto none = snapper.snap(s, 3, BallField::Shift, 0.15 * loop, g, beats(s));
  CHECK_FALSE(none.found);
  CHECK(same_bits(none.value, 0.15 * loop));
}

TEST_CASE("field drag: without a loop the time shift takes whole beats, halves and quarters") {
  const auto s = factory("Three ages");
  const double g = play_gravity(s);
  REQUIRE_FALSE(preview_path(s, 1, g).closed());
  FieldSnapper snapper;
  const auto at = [&](double beat) {
    snapper.reset();
    return snapper.snap(s, 1, BallField::Shift, beat, g, beats(s));
  };
  CHECK(same_bits(at(2.06).value, 2.0));
  CHECK(at(2.06).words == "2 beats later");
  CHECK(same_bits(at(-1.46).value, -1.5));
  CHECK(at(-1.46).words == "1 1/2 beats earlier");
  CHECK(same_bits(at(0.28).value, 0.25));
  CHECK(at(0.28).words == "1/4 beat later");
  CHECK(same_bits(at(15.96).value, 16.0));
  CHECK_FALSE(at(0.36).found); // 5.5 px from the nearest
  CHECK(same_bits(at(0.36).value, 0.36));
}
