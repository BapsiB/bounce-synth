// SPDX-License-Identifier: GPL-3.0-only
#include "path_preview.hpp"

#include <cmath>

namespace bounce::plugin {

PathGap find_gap(const std::vector<PreviewHit>& hits, double near) {
  const int n = static_cast<int>(hits.size());
  // The shortest loop first (a path that closes after 2 hits also repeats after 4), then the
  // earliest pair. `closed` picks the pass: the same hit, or an open pair within reach.
  const auto pass = [&](bool closed) {
    PathGap best;
    for (int lag = 1; lag < n && !best.found(); ++lag) {
      for (int i = 0; i + lag < n; ++i) {
        const auto& a = hits[static_cast<std::size_t>(i)];
        const auto& b = hits[static_cast<std::size_t>(i + lag)];
        const double speed = std::hypot(a.leave.vx, a.leave.vy);
        if (!(speed > 0.0)) {
          continue;
        }
        const double d = std::hypot(b.at.x - a.at.x, b.at.y - a.at.y);
        const double turn =
            std::hypot(b.leave.vx - a.leave.vx, b.leave.vy - a.leave.vy) / speed;
        if (closed) {
          if (d <= kClosedGap && turn <= kClosedGap) {
            return PathGap{i, i + lag, d, turn, true};
          }
        } else if (d <= near && turn < kGapTurn && !best.found()) {
          best = {i, i + lag, d, turn, false};
        }
      }
    }
    return best;
  };
  if (const auto same = pass(true); same.found()) {
    return same;
  }
  return near > 0.0 ? pass(false) : PathGap{};
}

PathPreview preview_path(const LiveSetup& s, int ball, double g, const PreviewOptions& o) {
  PathPreview out;
  if (ball < 0 || ball >= static_cast<int>(s.balls.size())) {
    return out;
  }
  const auto& launch = s.balls[static_cast<std::size_t>(ball)];
  g = launch.motion.gravity_for(g);
  if (!(g > 0.0)) {
    return out;
  }
  out.valid = true;
  out.start = launch.init;
  out.start.g = g;
  const PitchMap& pitch = o.pitch != nullptr ? *o.pitch : s.pitch;

  bounce::live::LivePlayback pb;
  pb.reset({s.curve, g, {{0, out.start, launch.restitution}}});
  pb.advance_to(0.0); // solves the first contact, as the first block of a play does

  out.end = PathEnd::Hits;
  while (static_cast<int>(out.hits.size()) < o.max_hits) {
    double t = 0.0;
    if (!pb.peek_next_event_time(t) || !std::isfinite(t)) {
      out.end = pb.state(0).settled ? PathEnd::Rest : PathEnd::Lost;
      break;
    }
    if (t > o.max_seconds) {
      out.end = PathEnd::Horizon;
      break;
    }
    pb.clear_diag_events();
    if (pb.advance_to(t) < 1) {
      out.end = pb.state(0).settled ? PathEnd::Rest : PathEnd::Lost;
      break;
    }
    const auto state = pb.state(0);
    const auto events = pb.diag_events();
    const auto points = pb.diag_hit_points();
    for (std::size_t i = 0; i < events.size(); ++i) {
      if (static_cast<int>(out.hits.size()) >= o.max_hits) {
        break;
      }
      PreviewHit h;
      h.t = events[i].t;
      h.at = {points[i].x, points[i].y};
      h.normal = {points[i].nx, points[i].ny};
      // Several hits at one instant (a corner): the flights between them last no time.
      h.leave = state.init;
      h.leave.g = g;
      h.impact_speed = events[i].impact_speed;
      auto ev = events[i];
      ev.ball_id = launch.ball_id;
      h.note = map_pitch(pitch, ev);
      const double speed = std::hypot(h.leave.vx, h.leave.vy);
      h.square = speed > 0.0 ? (h.leave.vx * h.normal.y - h.leave.vy * h.normal.x) / speed : 0.0;
      out.hits.push_back(h);
    }
    if (state.settled) {
      out.end = PathEnd::Rest;
      break;
    }
  }
  out.gap = find_gap(out.hits, o.near);
  return out;
}

} // namespace bounce::plugin
