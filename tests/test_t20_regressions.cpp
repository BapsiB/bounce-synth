// SPDX-License-Identifier: GPL-3.0-only
#include "bounce/curve/polynomial.hpp"
#include "bounce/engine/collision_sim.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using bounce::core::curve::compile_polynomial;
using bounce::core::engine::BallSpec;
using bounce::core::engine::BallisticInit;
using bounce::core::engine::kVSettle;
using bounce::core::engine::simulate_ball_collisions;
using bounce::core::engine::simulate_multi_ball_collisions;

namespace {

// L-22: flat y=0 contacts from rest at height h, restitution e ∈ (0,1):
// t_0 = sqrt(2 h / g); t_k = t_0 * (1 + 2 e (1 - e^k) / (1 - e)) for k >= 1.
double flat_contact_time(double h, double g, double e, int k) {
  const double t1 = std::sqrt(2.0 * h / g);
  if (k == 0) {
    return t1;
  }
  return t1 + 2.0 * t1 * e * (1.0 - std::pow(e, k)) / (1.0 - e);
}

// L-22: post-bounce normal speed after contact k is sqrt(2 g h) * e^{k+1}.
int flat_settle_event_count(double h, double g, double e) {
  const double v0 = std::sqrt(2.0 * g * h);
  int k = 0;
  while (v0 * std::pow(e, k + 1) >= kVSettle) {
    ++k;
  }
  return k + 1;
}

} // namespace

TEST_CASE("T20 multi-ball staggered settle matches closed-form and emits no post-S-1 events") {
  // Distinctness: (g=10, h=5, e=1/2, vx=1, x0={0,3}) — not any sealed/retired
  // HOB/HOB2 multi-ball settle tuple (retired settle-3/4 use parabola coeff 1/8, e=3/5).
  // Stagger: identical clocks → TB-1 tie-sets (ball0 then ball1); neither emits past S-1.
  constexpr double kG = 10.0;
  constexpr double kH = 5.0;
  constexpr double kE = 0.5;
  constexpr double kXMax = 100.0;
  constexpr int kMaxEvents = 200;

  const auto curve = compile_polynomial({0.0});
  const BallSpec balls[2] = {
      {0, {0.0, kH, 1.0, 0.0, kG}, kE},
      {1, {3.0, kH, 1.0, 0.0, kG}, kE},
  };
  const auto result = simulate_multi_ball_collisions(curve, balls, 2, kXMax, kMaxEvents);

  const int n_per = flat_settle_event_count(kH, kG, kE);
  CHECK(n_per >= 2);
  CHECK(result.count == 2 * n_per);

  std::vector<double> times0;
  std::vector<double> times1;
  for (int i = 0; i < result.count; ++i) {
    const auto& ev = result.events[static_cast<std::size_t>(i)];
    if (ev.ball_id == 0) {
      times0.push_back(ev.t);
    } else if (ev.ball_id == 1) {
      times1.push_back(ev.t);
    } else {
      FAIL("unexpected ball_id");
    }
  }
  CHECK(static_cast<int>(times0.size()) == n_per);
  CHECK(static_cast<int>(times1.size()) == n_per);

  for (int k = 0; k < n_per; ++k) {
    const double t_exp = flat_contact_time(kH, kG, kE, k);
    CHECK(times0[static_cast<std::size_t>(k)] == doctest::Approx(t_exp).epsilon(1e-12));
    CHECK(times1[static_cast<std::size_t>(k)] == doctest::Approx(t_exp).epsilon(1e-12));
  }

  for (int k = 0; k < n_per; ++k) {
    const auto& a = result.events[static_cast<std::size_t>(2 * k)];
    const auto& b = result.events[static_cast<std::size_t>(2 * k + 1)];
    CHECK(a.ball_id == 0);
    CHECK(b.ball_id == 1);
    CHECK(a.t == doctest::Approx(b.t).epsilon(1e-15));
  }
}

TEST_CASE("T20 vertical orbit vx=0 e=1 even parabola sustains with exact symmetry") {
  // Distinctness: (a=0.37, y0=7.1, g=13.0, e=1, x_max=9) ≠ T19 (0.31,5.5,12) and ≠ D4 (1/4,6,10).
  constexpr double kA = 0.37;
  constexpr double kY0 = 7.1;
  constexpr double kG = 13.0;
  constexpr double kE = 1.0;
  constexpr double kXMax = 9.0;
  constexpr int kMaxEvents = 60;

  const auto curve = compile_polynomial({0.0, 0.0, kA});
  const BallisticInit init{0.0, kY0, 0.0, 0.0, kG};
  const auto result = simulate_ball_collisions(curve, init, kE, kXMax, kMaxEvents, 0);
  CHECK(result.count >= 50);

  // L-22 period: at x=0 on even parabola the contact is a flat-floor equivalent;
  // t1 = sqrt(2 y0 / g); subsequent contacts at t1 + k * (2 t1).
  const double t1 = std::sqrt(2.0 * kY0 / kG);
  const double period = 2.0 * t1;
  for (int i = 0; i < result.count; ++i) {
    const auto& ev = result.events[static_cast<std::size_t>(i)];
    CHECK(ev.s == 0.0);
    CHECK(ev.vx == 0.0);
    const double t_expected = t1 + static_cast<double>(i) * period;
    CHECK(ev.t == doctest::Approx(t_expected).epsilon(1e-12));
  }
}
