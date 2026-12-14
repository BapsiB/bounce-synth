// SPDX-License-Identifier: GPL-3.0-only
// D37: the engine's real-time copy of the sampled search must equal the frozen engine's own,
// bit for bit. The plugin no longer plays with it (the engine's default is the hybrid search,
// tests/plugin/test_live_playback_rt.cpp); the engine keeps it for old replays and for lines
// the hybrid does not take.
#include "plugin_test_util.hpp"
#include "bounce/live/rt_collision.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <random>

using bounce::core::engine::BallCollisionStep;
using bounce::core::engine::BallisticInit;
using bounce::plugin::test::same_step;

namespace {

struct Tally {
  int cases = 0;
  int found = 0;
  int s_path = 0; // results that came from the s-parameter fallback
  int mismatches = 0;
};

void compare_one(const bounce::core::curve::CompiledPiecewiseBezier& curve,
                 const BallisticInit& init, double x_min, double x_max, int depart_segment,
                 double depart_s, Tally& tally) {
  const BallCollisionStep want = bounce::core::engine::step_ball_next_collision_bezier(
      curve, init, x_min, x_max, depart_segment, depart_s);
  const BallCollisionStep got =
      bounce::live::rt::step_ball_next_collision_bezier(curve, init, x_min, x_max, depart_segment,
                                                          depart_s);
  ++tally.cases;
  if (want.found) {
    ++tally.found;
    if (want.root_path == bounce::core::engine::CollisionRootPath::BezierSParam) {
      ++tally.s_path;
    }
  }
  if (!same_step(want, got)) {
    ++tally.mismatches;
    if (tally.mismatches <= 3) {
      MESSAGE("mismatch: init x0=" << init.x0 << " y0=" << init.y0 << " vx=" << init.vx
                                   << " vy=" << init.vy << " g=" << init.g << " engine t=" << want.t
                                   << " found=" << want.found << " rt t=" << got.t
                                   << " found=" << got.found);
    }
  }
}

} // namespace

TEST_CASE("D37 rt search equals the frozen engine: free flights over random curves") {
  std::mt19937_64 rng(20261209);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  Tally tally;
  for (int c = 0; c < 400; ++c) {
    const auto curve = bounce::plugin::test::random_curve(rng, /*allow_cubic=*/true, u(rng) < 0.7);
    double dmin = curve.segments.front().control[0].x;
    double dmax = curve.segments.back().control[curve.segments.back().kind ==
                                                        bounce::core::curve::BezierKind::Cubic
                                                    ? 3
                                                    : 2]
                      .x;
    for (int k = 0; k < 10; ++k) {
      BallisticInit init{};
      init.x0 = dmin + (dmax - dmin) * u(rng);
      init.y0 = 7.0 + 4.0 * u(rng);
      init.vx = (u(rng) < 0.1) ? 0.0 : (u(rng) - 0.5) * 8.0;
      init.vy = (u(rng) - 0.5) * 10.0;
      init.g = 1.0 + 29.0 * u(rng);
      const double x_bound = init.vx >= 0.0 ? dmax : dmin;
      compare_one(curve, init, init.x0, x_bound, -1, 0.0, tally);
    }
  }
  MESSAGE("free flights: cases=" << tally.cases << " found=" << tally.found << " s_path="
                                 << tally.s_path << " mismatches=" << tally.mismatches);
  CHECK(tally.mismatches == 0);
  CHECK(tally.found > tally.cases / 2);
}

TEST_CASE("D37 rt search equals the frozen engine: departures from the curve") {
  // The state just after a bounce: on the curve, moving away, departure recorded.
  std::mt19937_64 rng(77);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  Tally tally;
  for (int c = 0; c < 400; ++c) {
    const auto curve = bounce::plugin::test::random_curve(rng, /*allow_cubic=*/true, u(rng) < 0.7);
    const double dmin = curve.segments.front().control[0].x;
    const auto& last = curve.segments.back();
    const double dmax =
        last.control[last.kind == bounce::core::curve::BezierKind::Cubic ? 3 : 2].x;
    for (int k = 0; k < 10; ++k) {
      const int si = static_cast<int>(u(rng) * static_cast<double>(curve.segments.size())) %
                     static_cast<int>(curve.segments.size());
      const auto& seg = curve.segments[static_cast<std::size_t>(si)];
      const double s = u(rng);
      const auto p = bounce::core::curve::eval(seg, s);
      const auto n = bounce::core::curve::normal(seg, s);
      const double speed = 1.0 + 9.0 * u(rng);
      // Outward along the normal, plus some tangential slide.
      BallisticInit init{};
      init.x0 = p.x;
      init.y0 = p.y;
      init.vx = speed * (n.nx + (u(rng) - 0.5) * n.ny);
      init.vy = speed * (n.ny - (u(rng) - 0.5) * n.nx);
      init.g = 1.0 + 29.0 * u(rng);
      if (init.vx == 0.0) {
        init.vx = 1e-3;
      }
      const double x_min = init.vx > 0.0
                               ? std::nextafter(p.x, std::numeric_limits<double>::infinity())
                               : std::nextafter(p.x, -std::numeric_limits<double>::infinity());
      const double x_bound = init.vx > 0.0 ? dmax : dmin;
      compare_one(curve, init, x_min, x_bound, si, s, tally);
      // Same state without the departure hint (the engine then finds it itself).
      compare_one(curve, init, x_min, x_bound, -1, 0.0, tally);
    }
  }
  MESSAGE("departures: cases=" << tally.cases << " found=" << tally.found
                               << " s_path=" << tally.s_path << " mismatches=" << tally.mismatches);
  CHECK(tally.mismatches == 0);
  CHECK(tally.found > tally.cases / 3);
}

TEST_CASE("D37 rt search equals the frozen engine: grazing and degenerate inputs") {
  Tally tally;
  auto setup = bounce::plugin::make_default_live_setup();
  bounce::plugin::recompute_domain(setup);
  const auto& curve = setup.curve;
  // Horizontal skims at the bottom (y = 0.5 is the flat bottom), tiny speeds, zero g,
  // huge speeds, starts outside the domain.
  const BallisticInit cases[] = {
      {-1.0, 0.5000001, 1e-6, 0.0, 11.0},  {-1.0, 0.5, 2.0, 0.0, 11.0},
      {-2.0, 3.0, 1e-9, -1e-9, 11.0},      {-2.0, 3.0, 1.0, 1.0, 0.0},
      {-2.0, 3.0, 400.0, -300.0, 11.0},    {-9.0, 3.0, 1.0, 0.0, 11.0},
      {9.0, 3.0, -1.0, 0.0, 11.0},         {0.0, 0.5, 1.0, 1e-12, 11.0},
      {-6.0, 6.0, 0.5, 0.0, 11.0},         {6.0, 6.0, -0.5, 0.0, 11.0},
      {-3.0, 2.0, 3.0, 5.0, 1e-12},        {2.0, 100.0, 0.25, 0.0, 30.0},
  };
  for (const auto& init : cases) {
    const double x_bound = init.vx >= 0.0 ? setup.domain_max : setup.domain_min;
    compare_one(curve, init, init.x0, x_bound, -1, 0.0, tally);
    compare_one(curve, init, init.x0, x_bound, 0, 0.5, tally);
    compare_one(curve, init, init.x0, x_bound, 1, 0.0, tally);
  }
  MESSAGE("edge cases: cases=" << tally.cases << " found=" << tally.found
                               << " mismatches=" << tally.mismatches);
  CHECK(tally.mismatches == 0);
}
