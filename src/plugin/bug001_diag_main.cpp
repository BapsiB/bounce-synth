// SPDX-License-Identifier: GPL-3.0-only
// DIAG-STUCK-REBOUND: load bug001.json, advance LivePlayback, emit per-ball timeline.
#include "live_playback.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct BallStats {
  int ball_id = -1;
  int events = 0;
  double first_t = -1.0;
  double last_t = -1.0;
};

} // namespace

int main(int argc, char** argv) {
  std::string fixture = "docs/03_TRACKS/C-004_plugin_shell/reports/bug001.json";
  std::string out_path = "docs/03_TRACKS/C-004_plugin_shell/reports/bug001_diag.txt";
  double t_end = 5.0;
  std::string tag = "run";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--fixture" && i + 1 < argc) {
      fixture = argv[++i];
    } else if (a == "--out" && i + 1 < argc) {
      out_path = argv[++i];
    } else if (a == "--t" && i + 1 < argc) {
      t_end = std::strtod(argv[++i], nullptr);
    } else if (a == "--tag" && i + 1 < argc) {
      tag = argv[++i];
    }
  }

  bounce::plugin::LiveSetup setup{};
  std::string err;
  if (!bounce::plugin::load_setup_json(fixture, setup, err)) {
    std::cerr << "bug001_diag: load failed: " << err << '\n';
    return 1;
  }

  bounce::plugin::LivePlayback pb;
  pb.reset(setup);
  if (!pb.ready() || pb.ball_count() != static_cast<int>(setup.balls.size())) {
    std::cerr << "bug001_diag: FAIL ready/ball_count balls=" << pb.ball_count() << '\n';
    return 2;
  }

  std::ofstream log(out_path);
  if (!log) {
    std::cerr << "bug001_diag: cannot write " << out_path << '\n';
    return 3;
  }

  log << "# bug001_diag tag=" << tag << " fixture=" << fixture << " t_end=" << t_end << "\n";
  log << "# balls=" << pb.ball_count() << " gravity=" << setup.gravity
      << " segments=" << setup.curve.segments.size() << "\n";

  // The playback's event buffer is fixed-size (B1.1): collect after each advance.
  std::vector<bounce::core::events::CollisionEvent> all_events;
  const double dt = 1.0 / 120.0;
  for (double t = dt; t <= t_end + 1e-15; t += dt) {
    const double t_clamp = t > t_end ? t_end : t;
    pb.clear_diag_events();
    pb.advance_to(t_clamp);
    const auto evs = pb.diag_events();
    all_events.insert(all_events.end(), evs.begin(), evs.end());
  }

  std::vector<BallStats> stats(static_cast<std::size_t>(pb.ball_count()));
  for (int i = 0; i < pb.ball_count(); ++i) {
    stats[static_cast<std::size_t>(i)].ball_id = setup.balls[static_cast<std::size_t>(i)].ball_id;
  }

  log << "# event_log: seq t ball_id impact vx\n";
  for (const auto& ev : all_events) {
    log << "EVENT seq=" << ev.seq << " t=" << ev.t << " ball_id=" << ev.ball_id
        << " impact=" << ev.impact_speed << " vx=" << ev.vx << "\n";
    for (auto& st : stats) {
      if (st.ball_id == ev.ball_id) {
        ++st.events;
        if (st.first_t < 0.0) {
          st.first_t = ev.t;
        }
        st.last_t = ev.t;
      }
    }
  }

  log << "# per_ball_summary tag=" << tag << " sim_t=" << pb.sim_time()
      << " total_events=" << pb.event_count() << "\n";
  log << "# ball_id events first_t last_t settled flight_only final_x final_y vx vy reason\n";
  int stuck = 0;
  int still_contacting = 0;
  for (int i = 0; i < pb.ball_count(); ++i) {
    const auto dbg = pb.debug_ball(i);
    const auto& st = stats[static_cast<std::size_t>(i)];
    const auto pose = pb.pose(i, pb.sim_time());
    // Stuck = e=1 ball frozen on curve via settled (false park). flight_only is OK (exits).
    const bool is_stuck = dbg.settled && dbg.restitution >= 1.0 - 1e-15;
    if (is_stuck) {
      ++stuck;
    }
    if (!dbg.settled && !dbg.flight_only) {
      ++still_contacting;
    }
    char line[768];
    std::snprintf(
        line, sizeof(line),
        "BALL id=%d events=%d first_t=%.17g last_t=%.17g settled=%d flight_only=%d "
        "xy=(%.17g,%.17g) v=(%.17g,%.17g) reason=%s%s\n",
        dbg.ball_id, st.events, st.first_t, st.last_t, dbg.settled ? 1 : 0,
        dbg.flight_only ? 1 : 0, pose.pos.x, pose.pos.y, dbg.init.vx, dbg.init.vy,
        dbg.settle_reason.empty() ? "-" : dbg.settle_reason.c_str(), is_stuck ? " STUCK" : "");
    log << line;
    std::cout << line;
  }
  log << "STUCK_COUNT " << stuck << " still_contacting=" << still_contacting << "\n";
  std::cout << "STUCK_COUNT " << stuck << " still_contacting=" << still_contacting
            << " total_events=" << pb.event_count() << " tag=" << tag << "\n";
  log << "DONE tag=" << tag << "\n";
  return 0;
}
