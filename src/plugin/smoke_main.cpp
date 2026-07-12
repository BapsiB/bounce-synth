// SPDX-License-Identifier: GPL-3.0-only
// Headless smoke for C-004-T1: live next-event playback + JSON roundtrip (no GUI).
#include "live_playback.hpp"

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
