// SPDX-License-Identifier: GPL-3.0-only
// Headless smoke for C-004: live next-event playback + JSON + line editor (T3).
#include "live_playback.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>

namespace {

void print_line_sample(const bounce::plugin::LiveSetup& setup, int max_print) {
  std::cout << "line: count=" << setup.line_count << " balls=" << setup.balls.size()
            << " p0=(" << setup.line_p0.x << "," << setup.line_p0.y << ") p1=("
            << setup.line_p1.x << "," << setup.line_p1.y << ")\n";
  const int n = static_cast<int>(setup.balls.size());
  const int show = n < max_print ? n : max_print;
  for (int i = 0; i < show; ++i) {
    const auto& b = setup.balls[static_cast<std::size_t>(i)];
    std::cout << "  ball[" << b.ball_id << "]=(" << b.init.x0 << "," << b.init.y0 << ") e="
              << b.restitution << " v=(" << b.init.vx << "," << b.init.vy << ")\n";
  }
  if (n > show) {
    const auto& last = setup.balls.back();
    std::cout << "  ... ball[" << last.ball_id << "]=(" << last.init.x0 << "," << last.init.y0
              << ")\n";
  }
}

bool assert_even_spacing(const bounce::plugin::LiveSetup& setup) {
  const int n = setup.line_count;
  if (static_cast<int>(setup.balls.size()) != n) {
    std::cerr << "line: FAIL size mismatch balls=" << setup.balls.size() << " count=" << n
              << '\n';
    return false;
  }
  for (int i = 0; i < n; ++i) {
    const double t = (n == 1) ? 0.5 : static_cast<double>(i) / static_cast<double>(n - 1);
    const double ex = (1.0 - t) * setup.line_p0.x + t * setup.line_p1.x;
    const double ey = (1.0 - t) * setup.line_p0.y + t * setup.line_p1.y;
    const auto& b = setup.balls[static_cast<std::size_t>(i)];
    if (b.ball_id != i || std::abs(b.init.x0 - ex) > 1e-12 || std::abs(b.init.y0 - ey) > 1e-12) {
      std::cerr << "line: FAIL placement i=" << i << " got=(" << b.init.x0 << "," << b.init.y0
                << ") expect=(" << ex << "," << ey << ")\n";
      return false;
    }
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  std::string out_path = "docs/03_TRACKS/C-004_plugin_shell/reports/smoke_setup.json";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) {
      out_path = argv[++i];
    }
  }

  auto setup = bounce::plugin::make_default_live_setup();
  // Scripted curve edit (same idea as studio --demo).
  setup.curve.segments[0].control[1] = {3.0, 2.0};
  setup.gravity = 12.0;
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);

  // --- C-004-T2 center-X snap still applies to line endpoints ---
  const double x_center = bounce::plugin::curve_center_x(setup);
  constexpr double kViewXMin = -0.5;
  constexpr double kViewXMax = 12.5;
  constexpr float kCanvasW = 884.0f;
  constexpr float kSnapPx = 6.0f;
  const double thr =
      bounce::plugin::snap_threshold_world_x(kViewXMin, kViewXMax, kCanvasW, kSnapPx);
  const double before_near = x_center + 0.5 * thr;
  const double after_near = bounce::plugin::maybe_snap_x(before_near, x_center, thr);
  const double before_far = x_center + 2.0 * thr;
  const double after_far = bounce::plugin::maybe_snap_x(before_far, x_center, thr);
  std::cout << "snap: domain=[" << setup.domain_min << "," << setup.domain_max << "]"
            << " x_center=" << x_center << " thr_world=" << thr << " (6px)\n";
  std::cout << "snap: line_end near before_x=" << before_near << " after_x=" << after_near
            << (after_near == x_center ? " SNAPPED" : " MISS") << '\n';
  std::cout << "snap: line_end far  before_x=" << before_far << " after_x=" << after_far
            << (after_far == before_far ? " NOSNAP" : " UNEXPECTED") << '\n';
  if (after_near != x_center || after_far != before_far) {
    std::cerr << "snap: FAIL evidence check\n";
    return 3;
  }

  // --- C-004-T3: N=10 even placement ---
  setup.line_p0 = {1.0, 7.0};
  setup.line_p1 = {11.0, 7.0};
  setup.line_count = 10;
  bounce::plugin::regenerate_line_balls(setup);
  std::cout << "line: N=10 demo\n";
  print_line_sample(setup, 10);
  if (!assert_even_spacing(setup)) {
    return 4;
  }
  std::cout << "line: N=10 PLACEMENT_OK\n";

  // --- C-004-T3: N=100 even placement ---
  setup.line_count = 100;
  bounce::plugin::regenerate_line_balls(setup);
  std::cout << "line: N=100 demo\n";
  print_line_sample(setup, 3);
  if (!assert_even_spacing(setup) || setup.balls.size() != 100) {
    std::cerr << "line: FAIL N=100\n";
    return 5;
  }
  std::cout << "line: N=100 PLACEMENT_OK balls=" << setup.balls.size() << '\n';

  // Live playback with N=100 (elastic, live next-event — no bulk simulate).
  for (auto& b : setup.balls) {
    b.init.g = setup.gravity;
  }
  bounce::plugin::LivePlayback pb;
  const auto t0 = std::chrono::steady_clock::now();
  pb.reset(setup);
  std::cout << "smoke: start live playback balls=" << pb.ball_count()
            << " segs=" << setup.curve.segments.size() << " g=" << setup.gravity
            << " (kMaxLiveBalls=" << bounce::plugin::kMaxLiveBalls << ")\n";
  if (pb.ball_count() != 100) {
    std::cerr << "smoke: FAIL live ball_count=" << pb.ball_count() << " expected 100\n";
    return 6;
  }

  double t = 0.0;
  const double dt = 1.0 / 60.0;
  int steps = 0;
  while (t < 2.0 && steps < 200) {
    t += dt;
    const int before = pb.event_count();
    pb.advance_to(t);
    const int after = pb.event_count();
    if (after > before && (after <= 3 || after % 25 == 0)) {
      const auto* ev = pb.last_event();
      std::cout << "smoke: collision seq=" << (ev ? ev->seq : -1) << " t=" << (ev ? ev->t : t)
                << " total=" << after << '\n';
    }
    if (steps % 60 == 0) {
      const auto pose = pb.pose(0, t);
      std::cout << "smoke: t=" << t << " ball0=(" << pose.pos.x << "," << pose.pos.y
                << ") events=" << pb.event_count() << '\n';
    }
    ++steps;
  }
  const auto t1 = std::chrono::steady_clock::now();
  const double wall_ms =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  std::cout << "smoke: N=100 live wall_ms=" << wall_ms << " sim_t=" << t
            << " events=" << pb.event_count() << " (live next-event; no bulk simulate)\n";
  if (wall_ms > 30000.0) {
    std::cerr << "smoke: FAIL Play unusably slow wall_ms=" << wall_ms << '\n';
    return 7;
  }

  std::string err;
  if (!bounce::plugin::write_setup_json(setup, out_path, err)) {
    std::cerr << "smoke: write failed: " << err << '\n';
    return 1;
  }
  std::cout << "smoke: wrote " << out_path << '\n';
  std::cout << "smoke: DONE events=" << pb.event_count() << " t=" << t
            << " N=" << setup.line_count << '\n';
  return pb.event_count() > 0 ? 0 : 2;
}
