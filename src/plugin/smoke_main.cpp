// SPDX-License-Identifier: GPL-3.0-only
// Headless smoke for C-004: live next-event playback + JSON + T4/T5 peer snaps.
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

void print_default_controls(const bounce::plugin::LiveSetup& setup) {
  std::cout << "default_controls:\n";
  for (std::size_t si = 0; si < setup.curve.segments.size(); ++si) {
    const auto& seg = setup.curve.segments[si];
    std::cout << "  segment" << si << ":";
    for (int c = 0; c < 3; ++c) {
      std::cout << " (" << seg.control[static_cast<std::size_t>(c)].x << ", "
                << seg.control[static_cast<std::size_t>(c)].y << ")";
    }
    std::cout << '\n';
  }
  std::cout << "  line: (" << setup.line_p0.x << ", " << setup.line_p0.y << ") -> ("
            << setup.line_p1.x << ", " << setup.line_p1.y << ")\n";
  std::cout << "  viewport_x: -6.5 .. 6.5\n";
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

  // Fresh default (symmetric about x=0) — do not mutate before control dump.
  auto setup = bounce::plugin::make_default_live_setup();
  bounce::plugin::recompute_domain(setup);
  print_default_controls(setup);

  // --- C-004-T4: fixed center + guide does not drift ---
  const double x_center = bounce::plugin::curve_center_x(setup);
  std::cout << "center: x_center=" << x_center << '\n';
  if (x_center != 0.0) {
    std::cerr << "center: FAIL expected 0\n";
    return 10;
  }

  const double guide_before = bounce::plugin::guide_x();
  std::cout << "guide: before_domain_change guide_x=" << guide_before << '\n';
  if (guide_before != 0.0) {
    std::cerr << "guide: FAIL before expected 0\n";
    return 11;
  }

  // Domain-changing control move (leftmost default control drifts left).
  setup.curve.segments[0].control[0] = {-8.0, 6.0};
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  const double guide_after = bounce::plugin::guide_x();
  std::cout << "guide: after_domain_change guide_x=" << guide_after
            << " domain=[" << setup.domain_min << "," << setup.domain_max << "]\n";
  if (guide_after != 0.0) {
    std::cerr << "guide: FAIL after expected 0 (must not drift with domain)\n";
    return 12;
  }

  // Restore default curve for remaining demos.
  setup = bounce::plugin::make_default_live_setup();
  bounce::plugin::recompute_domain(setup);

  // Viewport matching editor (C-004-T4).
  constexpr double kViewXMin = -6.5;
  constexpr double kViewXMax = 6.5;
  constexpr double kViewYMin = -1.0;
  constexpr double kViewYMax = 8.0;
  constexpr float kCanvasW = 884.0f;
  constexpr float kCanvasH = 528.0f;
  constexpr float kSnapPx = 6.0f;
  const double thr_x =
      bounce::plugin::snap_threshold_world_x(kViewXMin, kViewXMax, kCanvasW, kSnapPx);
  const double thr_y =
      bounce::plugin::snap_threshold_world_y(kViewYMin, kViewYMax, kCanvasH, kSnapPx);
  std::cout << "snap: thr_x=" << thr_x << " thr_y=" << thr_y << " (6px)\n";

  // Peer set while dragging segment0 control1 (−3, 0.5): peers include (−6,6),(0,0.5),(3,0.5),(6,6)
  const auto peers = bounce::plugin::collect_bezier_peers(setup, 0, 1);
  std::cout << "peers: count=" << peers.size() << " (drag seg0 ctrl1)\n";

  // Same-Y: approach peer y=0.5 from slightly above.
  {
    const double before_y = 0.5 + 0.5 * thr_y;
    const double before_x = -3.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_y: before_y=" << before_y << " after_y=" << r.y
              << (r.snapped_y && r.y == 0.5 ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_y && r.y == 0.5)) {
      std::cerr << "peer_y: FAIL same-Y snap\n";
      return 13;
    }
  }

  // Same-X: approach peer x=0 from the left.
  {
    const double before_x = 0.0 - 0.5 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_x: before_x=" << before_x << " after_x=" << r.x
              << (r.snapped_same_x && r.x == 0.0 ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_same_x && r.x == 0.0)) {
      std::cerr << "peer_x: FAIL same-X snap\n";
      return 14;
    }
  }

  // Mirror −X: approach −(peer.x) for peer at x=3 → candidate −3.
  {
    const double peer_x = 3.0;
    const double target = -peer_x;
    const double before_x = target + 0.5 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "mirror_x: before_x=" << before_x << " after_x=" << r.x
              << (r.snapped_mirror && r.x == target ? " SNAPPED" : " MISS") << '\n';
    if (!(r.snapped_mirror && r.x == target)) {
      std::cerr << "mirror_x: FAIL mirror snap expected " << target << " got " << r.x << '\n';
      return 15;
    }
  }

  // Near-miss same-X: outside threshold of peer x=0.
  {
    const double before_x = 0.0 + 2.0 * thr_x;
    const double before_y = 2.0;
    const auto r =
        bounce::plugin::apply_curve_peer_snaps(before_x, before_y, peers, thr_x, thr_y);
    std::cout << "peer_x: before_x=" << before_x << " after_x=" << r.x
              << (!r.snapped_x ? " NOSNAP" : " UNEXPECTED") << '\n';
    if (r.snapped_x || r.x != before_x) {
      std::cerr << "peer_x: FAIL near-miss should NOSNAP\n";
      return 16;
    }
  }
  std::cout << "bezier_peers: OK\n";

  // --- C-004-T5: line-end peer snaps (peer = other endpoint) ---
  // Dragging line_p0 toward peer line_p1 = (5, 7); also mirror −5 and center 0.
  {
    const bounce::core::curve::Vec2 other = setup.line_p1; // (5, 7) on default
    const std::vector<bounce::core::curve::Vec2> line_peers{other};

    // Same Y as other end.
    {
      const double before_y = other.y + 0.5 * thr_y;
      const double before_x = -5.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_y: before_y=" << before_y << " after_y=" << r.y
                << (r.snapped_y && r.y == other.y ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_y && r.y == other.y)) {
        std::cerr << "line_peer_y: FAIL same-Y snap\n";
        return 17;
      }
    }

    // Same X as other end.
    {
      const double before_x = other.x - 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_same_x && r.x == other.x ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_same_x && r.x == other.x)) {
        std::cerr << "line_peer_x: FAIL same-X snap\n";
        return 18;
      }
    }

    // Mirror −X of other end: −other.x = −5.
    {
      const double target = -other.x;
      const double before_x = target + 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_mirror_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_mirror && r.x == target ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_mirror && r.x == target)) {
        std::cerr << "line_mirror_x: FAIL mirror snap expected " << target << " got " << r.x
                  << '\n';
        return 19;
      }
    }

    // Center X at 0.
    {
      const double before_x = 0.0 + 0.5 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_center_x: before_x=" << before_x << " after_x=" << r.x
                << (r.snapped_center && r.x == 0.0 ? " SNAPPED" : " MISS") << '\n';
      if (!(r.snapped_center && r.x == 0.0)) {
        std::cerr << "line_center_x: FAIL center snap\n";
        return 20;
      }
    }

    // Near-miss same-X: outside threshold of other.x=5.
    {
      const double before_x = other.x + 2.0 * thr_x;
      const double before_y = 4.0;
      const auto r =
          bounce::plugin::apply_curve_peer_snaps(before_x, before_y, line_peers, thr_x, thr_y);
      std::cout << "line_peer_x: before_x=" << before_x << " after_x=" << r.x
                << (!r.snapped_x ? " NOSNAP" : " UNEXPECTED") << '\n';
      if (r.snapped_x || r.x != before_x) {
        std::cerr << "line_peer_x: FAIL near-miss should NOSNAP\n";
        return 21;
      }
    }
  }

  // Scripted curve edit (same idea as studio --demo), then line demos.
  setup.curve.segments[0].control[1] = {-3.0, 2.0};
  setup.gravity = 12.0;
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);

  // --- C-004-T3: N=10 even placement (recentred line) ---
  setup.line_p0 = {-5.0, 7.0};
  setup.line_p1 = {5.0, 7.0};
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
