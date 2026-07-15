// SPDX-License-Identifier: GPL-3.0-only
// Headless smoke for C-004: live next-event playback + JSON + center-X snap proof.
#include "live_playback.hpp"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
  std::string out_path = "docs/03_TRACKS/C-004_plugin_shell/reports/smoke_setup.json";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) {
      out_path = argv[++i];
    }
  }

  auto setup = bounce::plugin::make_default_live_setup();
  // Scripted edit (same idea as studio --demo): move a handle and ball, tweak g.
  setup.curve.segments[0].control[1] = {3.0, 2.0};
  setup.balls[0].init.x0 = 3.5;
  setup.balls[0].init.y0 = 4.0;
  setup.gravity = 12.0;
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  for (auto& b : setup.balls) {
    b.init.g = setup.gravity;
  }

  // --- C-004-T2 center-X snap demo (headless; mirrors PluginEditor pixel→world) ---
  const double x_center = bounce::plugin::curve_center_x(setup);
  // Match editor viewport defaults (-0.5..12.5) and a typical canvas width (~884 px).
  constexpr double kViewXMin = -0.5;
  constexpr double kViewXMax = 12.5;
  constexpr float kCanvasW = 884.0f;
  constexpr float kSnapPx = 6.0f;
  const double thr =
      bounce::plugin::snap_threshold_world_x(kViewXMin, kViewXMax, kCanvasW, kSnapPx);
  const double before_near = x_center + 0.5 * thr; // inside threshold → snaps
  const double after_near = bounce::plugin::maybe_snap_x(before_near, x_center, thr);
  const double before_far = x_center + 2.0 * thr; // outside → unchanged
  const double after_far = bounce::plugin::maybe_snap_x(before_far, x_center, thr);
  std::cout << "snap: domain=[" << setup.domain_min << "," << setup.domain_max << "]"
            << " x_center=" << x_center << " thr_world=" << thr << " (6px)\n";
  std::cout << "snap: handle near before_x=" << before_near << " after_x=" << after_near
            << (after_near == x_center ? " SNAPPED" : " MISS") << '\n';
  std::cout << "snap: ball far   before_x=" << before_far << " after_x=" << after_far
            << (after_far == before_far ? " NOSNAP" : " UNEXPECTED") << '\n';
  if (after_near != x_center || after_far != before_far) {
    std::cerr << "snap: FAIL evidence check\n";
    return 3;
  }
  // Apply a snapped handle + ball edit so JSON reflects center-X placement.
  setup.curve.segments[0].control[1].x = after_near;
  setup.balls[0].init.x0 = after_near;
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  std::cout << "snap: applied control[1].x and ball0.x0 -> " << after_near << '\n';

  bounce::plugin::LivePlayback pb;
  pb.reset(setup);
  std::cout << "smoke: start live playback balls=" << pb.ball_count()
            << " segs=" << setup.curve.segments.size() << " g=" << setup.gravity << '\n';

  // Advance in small wall-clock-like steps; each step solves at most the contacts due now.
  double t = 0.0;
  const double dt = 1.0 / 60.0;
  int steps = 0;
  while (t < 5.0 && steps < 400) {
    t += dt;
    const int before = pb.event_count();
    pb.advance_to(t);
    const int after = pb.event_count();
    if (after > before) {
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

  std::string err;
  if (!bounce::plugin::write_setup_json(setup, out_path, err)) {
    std::cerr << "smoke: write failed: " << err << '\n';
    return 1;
  }
  std::cout << "smoke: wrote " << out_path << '\n';
  std::cout << "smoke: DONE events=" << pb.event_count() << " t=" << t
            << " (live next-event; no bulk simulate)\n";
  return pb.event_count() > 0 ? 0 : 2;
}
