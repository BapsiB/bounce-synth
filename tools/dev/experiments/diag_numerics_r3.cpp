// SPDX-License-Identifier: GPL-3.0-only
#include "bounce/curve/polynomial.hpp"
#include "bounce/engine/vca.hpp"
#include "bounce/scenario/calibration_loader.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

using bounce::core::engine::BallCollisionStep;
using bounce::core::engine::BallisticInit;

void print_step(const char* call, const BallCollisionStep& step) {
  std::cout << std::setprecision(17) << "{\"call\":\"" << call << "\",\"found\":"
            << (step.found ? "true" : "false") << ",\"accepted\":"
            << (step.accepted ? "true" : "false") << ",\"root_path\":"
            << static_cast<int>(step.root_path) << ",\"t_rel\":" << step.t << ",\"x\":"
            << step.x << "}\n";
}

int correct_state_probe() {
  const auto curve = bounce::core::curve::compile_polynomial({0.0, 0.0, 2.0 / 7.0});
  BallisticInit init{};
  init.x0 = -0x1.17966c8b864d5p-4;
  init.y0 = 0x1.5cf8411f6e047p-10;
  init.vx = 0x1.3f43a48d60cb6p-1;
  init.vy = 0x1.1781cd5470264p-1;
  init.g = 12.0;
  const double x_min =
      std::nextafter(init.x0, std::numeric_limits<double>::infinity());
  const double x_max = 0.28971861009541034501334081010699449319203110588851;

  print_step("step_ball_next_collision_x",
             bounce::core::engine::step_ball_next_collision_x(curve, init, x_min, x_max));
  print_step("step_ball_next_collision_time",
             bounce::core::engine::step_ball_next_collision_time(curve, init, x_max));
  print_step("step_ball_next_collision",
             bounce::core::engine::step_ball_next_collision(curve, init, x_min, x_max));
  return 0;
}

int flat_control(const char* scenario_path) {
  bounce::core::scenario::CalibrationScenario scenario{};
  if (!bounce::core::scenario::load_calibration_scenario(scenario_path, scenario)) {
    std::cerr << "failed to load scenario\n";
    return 1;
  }
  if (scenario.curve_family !=
          bounce::core::scenario::ScenarioCurveFamily::Polynomial ||
      scenario.coeff_count != 1 || scenario.ball_count != 1) {
    std::cerr << "flat-control requires one-ball constant polynomial\n";
    return 1;
  }
  const auto result =
      bounce::core::scenario::run_calibration_scenario(scenario, 200);
  const auto& ball = scenario.balls[0];
  const double first =
      std::sqrt(2.0 * (ball.init.y0 - scenario.coeffs[0]) / ball.init.g);
  const double period = 2.0 * first;
  for (int seq = 0; seq < result.count; ++seq) {
    const double direct_t = first + period * static_cast<double>(seq);
    const double direct_x = ball.init.x0 + ball.init.vx * direct_t;
    const auto& event = result.events[static_cast<std::size_t>(seq)];
    std::cout << std::setprecision(17) << "{\"seq\":" << seq
              << ",\"actual_t\":" << event.t << ",\"actual_x\":" << event.s
              << ",\"direct_t\":" << direct_t << ",\"direct_x\":" << direct_x
              << "}\n";
  }
  return result.count == 200 ? 0 : 2;
}

} // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "correct-state") {
    return correct_state_probe();
  }
  if (argc == 3 && std::string(argv[1]) == "flat-control") {
    return flat_control(argv[2]);
  }
  std::cerr << "usage: diag_numerics_r3 correct-state | flat-control <scenario>\n";
  return 1;
}
