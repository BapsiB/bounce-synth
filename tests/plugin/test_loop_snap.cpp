// SPDX-License-Identifier: GPL-3.0-only
// The loop snap: a throw or a place asked a few pixels off a loop is drawn onto it, exactly
// (Sunflower's 13 arches, by the throw and by the place); a level throw swept along its speed
// catches the arch and is held; the fewest hits win, and a longer loop is not offered beside a
// shorter one; a loop the engine loses is not offered; far from every loop nothing is; a line
// of loops is slid along.
#include "line_shapes.hpp"
#include "loop_snap.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "single_balls.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <utility>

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

// The editor's scale at its base size: 80 px a world unit, so a throw's arrow (its speed ×
// kThrowArrowSeconds) is 20 px a unit a second.
constexpr double kPlacePx = 80.0;
constexpr double kThrowPx = kPlacePx * kThrowArrowSeconds;

// A throw asked (dx, dy) pixels off (vx, vy).
LoopAsk throw_off(double vx, double vy, double dx, double dy, LoopDrag drag = LoopDrag::Throw) {
  LoopAsk ask;
  ask.drag = drag;
  ask.a = vx + dx / kThrowPx;
  ask.b = vy + dy / kThrowPx;
  ask.px_per_a = kThrowPx;
  ask.px_per_b = kThrowPx;
  return ask;
}

LoopAsk place_off(double x, double y, double dx, double dy, LoopDrag drag = LoopDrag::Place) {
  LoopAsk ask;
  ask.drag = drag;
  ask.a = x + dx / kPlacePx;
  ask.b = y + dy / kPlacePx;
  ask.px_per_a = kPlacePx;
  ask.px_per_b = kPlacePx;
  return ask;
}

} // namespace

TEST_CASE("loop snap: each of Sunflower's throws, asked a few pixels off, snaps to its arch") {
  const auto preset = factory("Sunflower");
  const double g = play_gravity(preset);
  const double beats = beats_per_physics_second(true, preset.tempo.bpm);
  double worst = 0.0;
  for (int b = 0; b < static_cast<int>(preset.balls.size()); ++b) {
    const double vx = preset.balls[static_cast<std::size_t>(b)].init.vx;
    for (const auto& off : {std::pair{-3.0, 4.0}, std::pair{2.0, -5.0}, std::pair{3.0, -3.0}}) {
      CAPTURE(b);
      CAPTURE(off.first);
      CAPTURE(off.second);
      const auto ask = throw_off(vx, 0.0, off.first, off.second);
      const auto r = find_loop_snap(preset, b, g, ask);
      REQUIRE(r.found);
      CHECK(r.loop_hits == 2);
      CHECK_FALSE(r.on_line); // the arch is a point: the one level throw that closes
      CHECK(same_bits(r.b, 0.0)); // level, exactly
      CHECK(std::abs(r.a - vx) <= 1e-9);
      worst = std::max(worst, std::abs(r.a - vx));
      CHECK(r.distance_px == doctest::Approx(std::hypot(off.first, off.second)).epsilon(1e-6));
      CHECK(r.loop_seconds * beats == doctest::Approx(4.0 * preset.tempo.fall_beats).epsilon(1e-9));
      // The snapped throw previews as a closed path, and the loop holds when played.
      auto s = preset;
      s.balls[static_cast<std::size_t>(b)].init.vx = r.a;
      s.balls[static_cast<std::size_t>(b)].init.vy = r.b;
      const auto p = preview_path(s, b, g);
      CHECK(p.closed());
      CHECK(p.loop_hits() == 2);
      int hits = 0;
      CHECK(loop_holds(s, b, g, 32, kMaxLoopHits, &hits));
      CHECK(hits == 2);
    }
  }
  MESSAGE("39 throws snapped; the furthest from the preset's speed by " << worst);
}

TEST_CASE("loop snap: on the Parabola shape, a level throw from the centre catches an arch of any width") {
  // line_shapes.hpp: from the centre, d above the ball line, level, at sqrt(2 g d), a ball
  // flies an arch whose feet are 2 sqrt(f d) out. Made by hand: the ball placed d above the
  // ball line, its throw dragged level (the level snap), its length swept.
  auto s = make_default_live_setup();
  REQUIRE(apply_line_shape(s, LineShape::Parabola, 0) == ShapeResult::Done);
  int b = -1;
  REQUIRE(take_off_line(s, 0, {0.0, s.line_p0.y + 1.0}, b) == BallEditResult::Done);
  const double g = play_gravity(s);
  // (The shape's walls stand 6 out: an arch fits between them up to d = 1.38.)
  for (const double d : {0.1, 0.3, 0.6, 1.0, 1.2}) {
    CAPTURE(d);
    REQUIRE(move_single(s, b, {0.0, s.line_p0.y + d}) != BallEditResult::NotSingle);
    const double vx = std::sqrt(2.0 * g * d);
    for (const double off : {4.0, -5.0}) {
      CAPTURE(off);
      const auto r = find_loop_snap(s, b, g, throw_off(vx, 0.0, off, 0.0, LoopDrag::ThrowX));
      REQUIRE(r.found);
      CHECK(r.loop_hits == 2);
      CHECK(same_bits(r.b, 0.0));
      CHECK(r.a == doctest::Approx(vx).epsilon(1e-9));
    }
    // And to the left as well.
    const auto left = find_loop_snap(s, b, g, throw_off(-vx, 0.0, 3.0, 0.0, LoopDrag::ThrowX));
    REQUIRE(left.found);
    CHECK(left.a == doctest::Approx(-vx).epsilon(1e-9));
  }
}

TEST_CASE("loop snap: a level throw swept along its speed catches the arch, and is held") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  // (Balls with no other loop within 20 px along the level: ball 9 has a second two-hit loop
  // 8 px short of its arch, which holds the hand first.)
  for (const int b : {1, 5, 11}) {
    CAPTURE(b);
    const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
    LoopSnapper snapper;
    double caught = 0.0;
    bool have = false;
    for (int d = -8; d <= 12; ++d) {
      CAPTURE(d);
      const auto ask = throw_off(vx, 0.0, d, 0.0, LoopDrag::ThrowX);
      const auto r = snapper.snap(s, b, g, ask);
      const bool arch = r.found && std::abs(r.a - vx) <= 1e-9;
      if (d <= -7) {
        CHECK_FALSE(arch); // past the catch (6 px)
      } else if (d >= -5 && d <= 8) {
        REQUIRE(arch); // caught, then held until the hand is 9 px away
        CHECK(r.loop_hits == 2);
        CHECK(same_bits(r.b, 0.0));
        if (!have) {
          caught = r.a;
          have = true;
        } else {
          CHECK(r.held);
          CHECK(same_bits(r.a, caught)); // the same value all the while
          CHECK(r.previews == 0);        // a held loop costs no path
        }
      } else if (d >= 10) {
        CHECK_FALSE(arch); // let go
      }
    }
    CHECK(have);
  }
}

TEST_CASE("loop snap: the fewest hits win; a longer loop is not offered beside a shorter one") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 5;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
  // A line of 8-hit loops passes 1 px beside ball 5's arch (upright in the plane of the
  // throws). With the catch narrowed to 3 px and no room asked, it is what is found on it.
  // (Loops this long are left out of a drag of both values unless asked for: `all`.)
  LoopSnapOptions all;
  all.max_free_hits = kMaxLoopHits;
  LoopSnapOptions narrow = all;
  narrow.catch_px = 3.0;
  narrow.room_px = 0.0;
  LoopSnapOptions no_room = all;
  no_room.room_px = 0.0;

  // 5 px up the line: the 8-hit loop lies under the hand, the arch 5.1 px away: the arch.
  auto ask = throw_off(vx, 0.0, -1.0, 5.0);
  auto r = find_loop_snap(s, b, g, ask, narrow);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 8);
  CHECK(r.distance_px < 1.0);
  r = find_loop_snap(s, b, g, ask, all);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 2);
  CHECK(std::abs(r.a - vx) <= 1e-9);
  CHECK(r.distance_px == doctest::Approx(std::hypot(1.0, 5.0)).epsilon(1e-6));

  // 9 px up: the arch is past the catch, but within 12 px of the 8-hit loop: nothing.
  ask = throw_off(vx, 0.0, -1.0, 9.0);
  r = find_loop_snap(s, b, g, ask, no_room);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 8);
  r = find_loop_snap(s, b, g, ask, all);
  CHECK_FALSE(r.found);
  CHECK(same_bits(r.a, ask.a));
  CHECK(same_bits(r.b, ask.b));

  // 13 px up: room enough: the 8-hit loop.
  ask = throw_off(vx, 0.0, -1.0, 13.0);
  r = find_loop_snap(s, b, g, ask, all);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 8);
  CHECK(r.on_line);

  // Never more hits than asked.
  LoopSnapOptions short_loops = all;
  short_loops.max_loop_hits = 6;
  CHECK_FALSE(find_loop_snap(s, b, g, ask, short_loops).found);
}

TEST_CASE("loop snap: with both values free the long loops are left out; a held value reaches them") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 5;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
  LoopSnapOptions all;
  all.max_free_hits = kMaxLoopHits;

  // The 8-hit loop 13 px above ball 5's arch (the test above): not offered to a free hand.
  auto ask = throw_off(vx, 0.0, -1.0, 13.0);
  auto r = find_loop_snap(s, b, g, ask);
  CHECK_FALSE(r.found);
  CHECK(same_bits(r.a, ask.a));
  CHECK(same_bits(r.b, ask.b));

  // A 6-hit loop lies about 18 px short of the arch along the level throws. Beside it, both
  // values free: nothing, unless asked for.
  ask = throw_off(vx, 0.0, -20.0, 3.0);
  CHECK_FALSE(find_loop_snap(s, b, g, ask).found);
  r = find_loop_snap(s, b, g, ask, all);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 6);

  // The throw held level (the editor's level snap): the 6-hit loop is caught.
  LoopSnapper snapper;
  const auto level = throw_off(vx, 0.0, -20.0, 0.0, LoopDrag::ThrowX);
  r = snapper.snap(s, b, g, level);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 6);
  CHECK(same_bits(r.b, 0.0));
  const double a6 = r.a;
  // The hand leaves the level: the loop lets it go, though it is 3 px away.
  r = snapper.snap(s, b, g, ask);
  CHECK_FALSE(r.found);
  CHECK(same_bits(r.a, ask.a));
  CHECK(same_bits(r.b, ask.b));
  // Back on the level: the loop again, as remembered (nothing worked out anew).
  CHECK(snapper.known() >= 1);
  r = snapper.snap(s, b, g, level);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 6);
  CHECK(same_bits(r.a, a6));
  CHECK(r.solves == 0);
}

TEST_CASE("loop snap: a loop the engine loses is not offered") {
  // A hill, its top at x = 0.3337, and a ball thrown straight up over it: over the top it
  // bounces in place, but the least error rolls it off, down the hill and past the line's end.
  using bounce::core::curve::compile_piecewise_bezier;
  using bounce::core::curve::compile_quadratic_bezier;
  auto s = make_default_live_setup();
  s.curve = compile_piecewise_bezier(
      {compile_quadratic_bezier({-6.0, 0.0}, {0.6674, 4.0}, {6.0, 0.0})});
  recompute_domain(s);
  s.tempo.lock = false;
  s.line_count = 0;
  s.balls.resize(1);
  auto& ball = s.balls[0];
  ball = {};
  ball.single = true;
  ball.init.x0 = 0.3337 + 1e-9;
  ball.init.y0 = 3.5;
  ball.init.vy = 1.0;
  const double g = 11.0;

  // A hair off the top the ball is lost within a few bounces.
  PreviewOptions o;
  o.max_hits = 200;
  const auto p = preview_path(s, 0, g, o);
  CHECK(p.end == PathEnd::Lost);
  CHECK(p.hits.size() < 60);
  CHECK_FALSE(loop_holds(s, 0, g));

  // Its place swept across the top, its height held: the top closes the path, and is refused.
  LoopSnapper snapper;
  int refused = 0;
  int solves = 0;
  for (int d = -10; d <= 10; ++d) {
    if (d == 0) {
      continue;
    }
    CAPTURE(d);
    const auto ask = place_off(0.3337, 3.5, d, 0.0, LoopDrag::PlaceX);
    const auto r = snapper.snap(s, 0, g, ask);
    CHECK_FALSE(r.found);
    CHECK(same_bits(r.a, ask.a));
    refused += r.refused;
    solves += r.solves;
  }
  CHECK(refused == 1); // worked out once, refused, and not worked out again
  CHECK(solves <= 3);
  CHECK(snapper.known() == 0);
}

TEST_CASE("loop snap: nothing far from every loop, nor for a ball that cannot loop") {
  auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 5;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;

  // 28 px from the arch, no loop of up to 8 hits within reach: three paths, nothing found,
  // the values as asked.
  auto ask = throw_off(vx, 0.0, 20.0, 20.0);
  auto r = find_loop_snap(s, b, g, ask);
  CHECK_FALSE(r.found);
  CHECK(same_bits(r.a, ask.a));
  CHECK(same_bits(r.b, ask.b));
  CHECK(r.previews == 3);
  CHECK(r.solves == 0);
  CHECK_FALSE(r.more);

  // A throw brought to rest; a ball at rest moved; no such ball; no gravity.
  ask = throw_off(0.0, 0.0, 0.0, 0.0);
  r = find_loop_snap(s, b, g, ask);
  CHECK_FALSE(r.found);
  CHECK(r.previews == 0);
  CHECK_FALSE(find_loop_snap(s, -1, g, ask).found);
  CHECK_FALSE(find_loop_snap(s, 99, g, ask).found);
  CHECK_FALSE(find_loop_snap(s, b, 0.0, throw_off(vx, 0.0, 2.0, 0.0)).found);
  auto still = s;
  still.balls[static_cast<std::size_t>(b)].init.vx = 0.0;
  const auto& at = still.balls[static_cast<std::size_t>(b)].init;
  r = find_loop_snap(still, b, g, place_off(at.x0, at.y0, 2.0, 2.0));
  CHECK_FALSE(r.found);
  CHECK(r.previews == 0);

  // A ball that loses speed at each hit never comes back the same.
  auto dull = s;
  dull.balls[static_cast<std::size_t>(b)].restitution = 0.9;
  r = find_loop_snap(dull, b, g, throw_off(vx, 0.0, 2.0, 1.0));
  CHECK_FALSE(r.found);
  CHECK(r.previews == 0);

  // On the arch itself the path is closed already: there is nothing to draw the hand to.
  r = find_loop_snap(s, b, g, throw_off(vx, 0.0, 0.0, 0.0));
  CHECK_FALSE(r.found);
  CHECK(r.previews == 1);
}

TEST_CASE("loop snap: a line of loops is slid along, every value on it a loop") {
  const auto preset = factory("Sunflower");
  const double g = play_gravity(preset);
  const int b = 5;
  const double vx = preset.balls[static_cast<std::size_t>(b)].init.vx;
  // A line of 6-hit loops runs about 18 px left of ball 5's arch. The hand goes up beside it
  // (loops this long asked for: by default both values free stop at max_free_hits).
  LoopSnapOptions all;
  all.max_free_hits = kMaxLoopHits;
  LoopSnapper snapper;
  double last_a = 0.0, last_b = 0.0;
  int paths = 0;
  for (int k = 0; k <= 20; ++k) {
    CAPTURE(k);
    const auto ask = throw_off(vx, 0.0, -20.0, 8.0 + k);
    const auto r = snapper.snap(preset, b, g, ask, all);
    REQUIRE(r.found);
    CHECK(r.loop_hits == 6);
    CHECK(r.on_line);
    CHECK(r.distance_px < 3.0);
    if (k > 0) {
      CHECK(r.held);
      // It follows the hand: about a pixel a pixel, and not the same value twice.
      const double moved = std::hypot((r.a - last_a) * kThrowPx, (r.b - last_b) * kThrowPx);
      CHECK(moved > 0.5);
      CHECK(moved < 2.0);
      paths += r.previews;
    }
    last_a = r.a;
    last_b = r.b;
    auto s = preset;
    s.balls[static_cast<std::size_t>(b)].init.vx = r.a;
    s.balls[static_cast<std::size_t>(b)].init.vy = r.b;
    const auto p = preview_path(s, b, g);
    CHECK(p.closed());
    CHECK(p.loop_hits() == 6);
  }
  MESSAGE("sliding along a line of loops: " << paths / 20.0 << " paths a move");
  CHECK(paths <= 20 * 12);
  // 12 px aside: let go.
  const auto away = snapper.snap(preset, b, g, throw_off(vx, 0.0, -32.0, 28.0), all);
  CHECK_FALSE((away.found && away.loop_hits == 6 && away.held));
}

TEST_CASE("loop snap: a thrown ball's place snaps to where its path closes") {
  const auto preset = factory("Sunflower");
  const double g = play_gravity(preset);
  for (const int b : {0, 5, 12}) {
    CAPTURE(b);
    const auto init = preset.balls[static_cast<std::size_t>(b)].init;
    // Its place held on the centre by a peer, its height swept: the arch's height.
    LoopSnapper snapper;
    bool caught = false;
    for (int d = -8; d <= 8; ++d) {
      CAPTURE(d);
      const auto ask = place_off(init.x0, init.y0, 0.0, d, LoopDrag::PlaceY);
      const auto r = snapper.snap(preset, b, g, ask);
      if (std::abs(d) <= 5) {
        REQUIRE(r.found);
        CHECK(r.loop_hits == 2);
        CHECK(same_bits(r.a, init.x0)); // the held value as held
        CHECK(std::abs(r.b - init.y0) <= 1e-9);
        caught = true;
      } else if (d <= -7) {
        CHECK_FALSE(r.found);
      }
    }
    CHECK(caught);
    // Both free, a few pixels off: back to the preset's place.
    for (const auto& off : {std::pair{3.0, 3.0}, std::pair{-4.0, 2.0}}) {
      const auto r = find_loop_snap(preset, b, g, place_off(init.x0, init.y0, off.first, off.second));
      REQUIRE(r.found);
      CHECK(r.loop_hits == 2);
      CHECK(std::abs(r.a - init.x0) <= 1e-9);
      CHECK(std::abs(r.b - init.y0) <= 1e-9);
    }
  }
}

TEST_CASE("loop snap: a search cut short goes on at the next call, and ends the same") {
  const auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 0;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
  // Ball 0's arch, 5 px off: the arch is worked out first, then the bounce in place 20 px
  // away that might have crowded it. One lead a call:
  LoopSnapOptions one;
  one.max_previews = 1;
  const auto ask = throw_off(vx, 0.0, 4.0, 3.0);
  LoopSnapper snapper;
  auto r = snapper.snap(s, b, g, ask, one);
  CHECK(r.more);
  CHECK_FALSE(r.found); // not offered while a shorter loop may lie beside it
  CHECK(r.solves == 1);
  int calls = 1;
  while (r.more && calls < 20) {
    r = snapper.snap(s, b, g, ask, one);
    CHECK(r.solves <= 1);
    ++calls;
  }
  CHECK(calls >= 2);
  CHECK(calls < 20);
  REQUIRE(r.found);
  CHECK(r.loop_hits == 2);
  CHECK(std::abs(r.a - vx) <= 1e-9);
  // The same as the whole search at once.
  const auto whole = find_loop_snap(s, b, g, ask);
  REQUIRE(whole.found);
  CHECK(same_bits(whole.a, r.a));
  CHECK(same_bits(whole.b, r.b));
  CHECK_FALSE(whole.more);
}

TEST_CASE("loop snap: what is found is forgotten when the ball, the line or gravity changes") {
  auto s = factory("Sunflower");
  const double g = play_gravity(s);
  const int b = 5;
  const double vx = s.balls[static_cast<std::size_t>(b)].init.vx;
  LoopSnapper snapper;
  auto r = snapper.snap(s, b, g, throw_off(vx, 0.0, 3.0, 0.0, LoopDrag::ThrowX));
  REQUIRE(r.found);
  CHECK(snapper.known() >= 1);
  // The same hand under a stronger gravity: the arch held is no longer one.
  r = snapper.snap(s, b, 2.0 * g, throw_off(vx, 0.0, 3.0, 0.0, LoopDrag::ThrowX));
  CHECK_FALSE((r.found && std::abs(r.a - vx) <= 1e-9));
  CHECK_FALSE(r.held);
  snapper.reset();
  CHECK(snapper.known() == 0);
}
