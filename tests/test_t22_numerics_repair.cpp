// SPDX-License-Identifier: GPL-3.0-only
#include "bounce/curve/polynomial.hpp"
#include "bounce/engine/collision_sim.hpp"
#include "bounce/engine/vca.hpp"
#include "bounce/scenario/calibration_loader.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <iomanip>
#include <iostream>

#ifndef BOUNCE_SOURCE_DIR
#define BOUNCE_SOURCE_DIR "."
#endif

using bounce::core::curve::compile_polynomial;
using bounce::core::engine::BallSpec;
using bounce::core::engine::BallisticInit;
using bounce::core::engine::CollisionRootPath;
using bounce::core::engine::simulate_multi_ball_collisions;
using bounce::core::engine::step_ball_next_collision;
using bounce::core::engine::step_ball_next_collision_time_primary;

namespace {

bool strictly_increasing_without_duplicate_contacts(
    const bounce::core::engine::MultiBallSimResult& result) {
  for (int i = 1; i < result.count; ++i) {
    const auto& previous = result.events[static_cast<std::size_t>(i - 1)];
    const auto& current = result.events[static_cast<std::size_t>(i)];
    if (current.t <= previous.t || (current.t == previous.t && current.s == previous.s)) {
      return false;
    }
  }
  return true;
}

} // namespace

TEST_CASE("T22 wrapper uses time-polynomial primary for nonzero vx") {
  const auto curve = compile_polynomial({0.0});
  const BallisticInit init{0.0, 1.0, 0.1, 0.0, 10.0};
  const auto step = step_ball_next_collision_time_primary(curve, init, 0.0, 1000.0);

  REQUIRE(step.found);
  CHECK(step.accepted);
  CHECK(step.root_path == CollisionRootPath::TimeFallback);
  CHECK(step.t > 0.0);
  CHECK(std::isfinite(step.t));
  CHECK(std::isfinite(step.x));
  CHECK(std::isfinite(step.y));
  CHECK(std::isfinite(step.impact_speed));
}

TEST_CASE("T22 default wrapper uses x-primary for nonzero vx") {
  const auto curve = compile_polynomial({0.0});
  const BallisticInit init{0.0, 1.0, 0.1, 0.0, 10.0};
  const auto step = step_ball_next_collision(curve, init, 0.0, 1000.0);

  REQUIRE(step.found);
  CHECK(step.accepted);
  CHECK(step.root_path == CollisionRootPath::XPrimary);
  CHECK(step.t > 0.0);
  CHECK(std::isfinite(step.t));
  CHECK(std::isfinite(step.x));
  CHECK(std::isfinite(step.y));
  CHECK(std::isfinite(step.impact_speed));
}

TEST_CASE("T22 calibration parabola emits 200 monotone unique contacts") {
  constexpr const char* kFixture =
      BOUNCE_SOURCE_DIR "/data/scenarios/calibration/t17/CF-E1-parabola-periodic.json";
  bounce::core::scenario::CalibrationScenario scenario{};
  REQUIRE(bounce::core::scenario::load_calibration_scenario(kFixture, scenario));

  const auto result = bounce::core::scenario::run_calibration_scenario(scenario, 200);
  REQUIRE(result.count == 200);
  CHECK(strictly_increasing_without_duplicate_contacts(result));
}

TEST_CASE("T22 registered flat orbit stays within 250 ns through 1000 events") {
  constexpr int kHorizon = 1000;
  const auto curve = compile_polynomial({0.0});
  const BallSpec ball{0, {0.0, 1.0, 0.1, 0.0, 10.0}, 1.0};
  const auto result = simulate_multi_ball_collisions(curve, &ball, 1, 1000.0, kHorizon);

  REQUIRE(result.count == kHorizon);
  CHECK(strictly_increasing_without_duplicate_contacts(result));

  const long double first_time = std::sqrt(2.0L / 10.0L);
  long double worst_time_error = 0.0L;
  long double worst_position_error = 0.0L;
  int worst_time_sequence = -1;
  int worst_position_sequence = -1;
  std::cout << std::scientific << std::setprecision(20);
  for (int sequence = 0; sequence < result.count; ++sequence) {
    const auto& event = result.events[static_cast<std::size_t>(sequence)];
    const long double expected_time =
        static_cast<long double>(2 * sequence + 1) * first_time;
    const long double expected_position = 0.1L * expected_time;
    const long double time_error =
        std::abs(static_cast<long double>(event.t) - expected_time);
    const long double position_error =
        std::abs(static_cast<long double>(event.s) - expected_position);
    if (time_error > worst_time_error) {
      worst_time_error = time_error;
      worst_time_sequence = sequence;
    }
    if (position_error > worst_position_error) {
      worst_position_error = position_error;
      worst_position_sequence = sequence;
    }
    if ((sequence + 1) % 200 == 0) {
      std::cout << "T22 flat event=" << sequence + 1 << " seq=" << sequence
                << " time_error_s=" << time_error
                << " position_error_m=" << position_error << '\n';
    }
  }
  std::cout << "T22 flat worst_time_error_s=" << worst_time_error
            << " seq=" << worst_time_sequence << '\n';
  std::cout << "T22 flat worst_position_error_m=" << worst_position_error
            << " seq=" << worst_position_sequence << '\n';

  CHECK(worst_time_error <= 2.5e-7L);
}
