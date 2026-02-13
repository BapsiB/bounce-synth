// SPDX-License-Identifier: GPL-3.0-only
#include "bounce/curve/polynomial.hpp"
#include "bounce/engine/collision_sim.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cmath>

using bounce::core::curve::compile_polynomial;
using bounce::core::engine::BallSpec;
using bounce::core::engine::BallisticInit;
using bounce::core::engine::simulate_ball_collisions;
using bounce::core::engine::simulate_multi_ball_collisions;

namespace {

bool per_ball_times_strictly_increasing(
    const bounce::core::engine::MultiBallSimResult& result) {
  double last_t[bounce::core::engine::kMaxBalls];
  for (int i = 0; i < bounce::core::engine::kMaxBalls; ++i) {
    last_t[i] = -1.0;
  }
  for (int i = 0; i < result.count; ++i) {
    const auto& event = result.events[static_cast<std::size_t>(i)];
    if (event.ball_id < 0 || event.ball_id >= bounce::core::engine::kMaxBalls) {
      return false;
    }
    if (event.t <= last_t[event.ball_id]) {
      return false;
    }
    last_t[event.ball_id] = event.t;
  }
  return true;
}

bool no_consecutive_duplicate_contact_per_ball(
    const bounce::core::engine::MultiBallSimResult& result) {
  struct LastContact {
    bool set = false;
    unsigned long long t_bits = 0;
    unsigned long long s_bits = 0;
  };
  LastContact last[bounce::core::engine::kMaxBalls]{};
  for (int i = 0; i < result.count; ++i) {
    const auto& event = result.events[static_cast<std::size_t>(i)];
    if (event.ball_id < 0 || event.ball_id >= bounce::core::engine::kMaxBalls) {
      return false;
    }
    const unsigned long long t_bits = std::bit_cast<unsigned long long>(event.t);
    const unsigned long long s_bits = std::bit_cast<unsigned long long>(event.s);
    auto& slot = last[event.ball_id];
    if (slot.set && slot.t_bits == t_bits && slot.s_bits == s_bits) {
      return false;
    }
    slot.set = true;
    slot.t_bits = t_bits;
    slot.s_bits = s_bits;
  }
  return true;
}

} // namespace

TEST_CASE("T19 bisection-progress flat-line e=1 confined lossless reaches 200 events") {
  // Parameter tuple (non-held-out): g=11.3, ball0=(-2.1,8.3,0,0), ball1=(1.7,8.3,0,0),
  // e=1.0, x_max=18.0, max_events=200.
  constexpr double kG = 11.3;
  constexpr double kY0 = 8.3;
  constexpr double kE = 1.0;
  constexpr double kXMax = 18.0;
  constexpr int kMaxEvents = 200;

  const auto curve = compile_polynomial({0.0});
  const BallSpec balls[2] = {
      {0, {-2.1, kY0, 0.0, 0.0, kG}, kE},
      {1, {1.7, kY0, 0.0, 0.0, kG}, kE},
  };
  const auto result = simulate_multi_ball_collisions(curve, balls, 2, kXMax, kMaxEvents);
  CHECK(result.count >= kMaxEvents);
  CHECK(per_ball_times_strictly_increasing(result));
  CHECK(no_consecutive_duplicate_contact_per_ball(result));

  const double expected_first_t = std::sqrt(2.0 * kY0 / kG);
  CHECK(result.events[0].t == doctest::Approx(expected_first_t).epsilon(1e-12));
}

TEST_CASE("T19 vertical vx=0 even parabola confined to x=0") {
  // Parameter tuple (non-held-out): a=0.31, y0=5.5, g=12.0, e=1.0, x_max=8.0, max_events=40.
  constexpr double kA = 0.31;
  constexpr double kY0 = 5.5;
  constexpr double kG = 12.0;
  constexpr double kE = 1.0;
  constexpr double kXMax = 8.0;
  constexpr int kMaxEvents = 40;

  const auto curve = compile_polynomial({0.0, 0.0, kA});
  const BallisticInit init{0.0, kY0, 0.0, 0.0, kG};
  const auto result = simulate_ball_collisions(curve, init, kE, kXMax, kMaxEvents, 0);
  CHECK(result.count >= 20);
  for (int i = 0; i < result.count; ++i) {
    const auto& event = result.events[static_cast<std::size_t>(i)];
    CHECK(event.s == doctest::Approx(0.0).epsilon(1e-12));
    CHECK(event.vx == doctest::Approx(0.0).epsilon(1e-12));
  }

  const double expected_first_t = std::sqrt(2.0 * kY0 / kG);
  CHECK(result.events[0].t == doctest::Approx(expected_first_t).epsilon(1e-12));
}
