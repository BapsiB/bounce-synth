// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Thin plugin-side live next-event stepper. Calls frozen bounce-core
// step_ball_next_collision_bezier one collision at a time — never bulk
// simulate_*(..., large N) on Play.

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/ballistic.hpp"
#include "bounce/engine/collision_sim.hpp"
#include "bounce/engine/vca.hpp"
#include "bounce/events/collision_event.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace bounce::plugin {

// Live UI cap (C-004-T3). Independent of core::engine::kMaxBalls (bulk sim = 5).
// Live path uses per-ball step_ball_next_collision_bezier; never bulk simulate_*.
constexpr int kMaxLiveBalls = 100;
constexpr int kMinLiveBalls = 1;

struct LiveBallSpec {
  int ball_id = 0;
  bounce::core::engine::BallisticInit init{};
  double restitution = 1.0;
};

struct LiveSetup {
  bounce::core::curve::CompiledPiecewiseBezier curve{};
  double domain_min = 0.0;
  double domain_max = 12.0;
  double gravity = 11.0;
  std::vector<LiveBallSpec> balls{};
  // Ball line editor (C-004-T3): balls regenerate evenly on segment P0→P1.
  bounce::core::curve::Vec2 line_p0{1.0, 7.0};
  bounce::core::curve::Vec2 line_p1{11.0, 7.0};
  int line_count = 1;
};

struct LiveBallPose {
  bounce::core::curve::Vec2 pos{};
  bool settled = false;
};

// Snapshot for diagnosis (bug001 / DIAG-STUCK-REBOUND). Not a product API.
struct LiveBallDebug {
  int ball_id = 0;
  bounce::core::engine::BallisticInit init{};
  double restitution = 1.0;
  double abs_time = 0.0;
  double x_min = 0.0;
  bool settled = false;
  // True once VCA/vertical step returns !found: keep ballistic flight, no more contacts.
  bool flight_only = false;
  bounce::core::curve::Vec2 settle_pos{};
  int depart_segment = -1;
  double depart_s = 0.0;
  // Why the live path marked settled / flight_only (empty if still seeking contacts).
  std::string settle_reason{};
};

// Owns mutable ActiveBall-equivalent state; advances by discovering the next
// accepted collision only when wall/audio time reaches it.
class LivePlayback {
public:
  void reset(const LiveSetup& setup);
  void seek(double t_abs);
  // Advance simulation clock to t_abs; returns number of NEW accepted collisions
  // applied during this call (0..small). Each collision is solved live via
  // step_ball_next_collision_bezier (max one accepted event of work per loop).
  int advance_to(double t_abs);
  LiveBallPose pose(int ball_index, double t_abs) const;
  LiveBallDebug debug_ball(int ball_index) const;
  int ball_count() const { return ball_count_; }
  int event_count() const { return event_count_; }
  double sim_time() const { return sim_time_; }
  bool ready() const { return ready_; }
  const bounce::core::events::CollisionEvent* last_event() const {
    return event_count_ > 0 ? &last_event_ : nullptr;
  }
  bool peek_next_event_time(double& t_out) const;
  // Diagnosis: accepted collisions since last clear_diag_events() (ordered).
  void clear_diag_events() { diag_events_.clear(); }
  const std::vector<bounce::core::events::CollisionEvent>& diag_events() const {
    return diag_events_;
  }

private:
  struct BallRuntime {
    bounce::core::engine::ActiveBall active{};
    bounce::core::curve::Vec2 settle_pos{};
    std::string settle_reason{};
    bool flight_only = false;
  };

  LiveSetup setup_{};
  std::array<BallRuntime, kMaxLiveBalls> balls_{};
  int ball_count_ = 0;
  double sim_time_ = 0.0;
  int event_count_ = 0;
  bool ready_ = false;
  bounce::core::events::CollisionEvent last_event_{};
  std::vector<bounce::core::events::CollisionEvent> diag_events_{};
  // Cached earliest pending contact beyond last advance horizon (UI hint only).
  bool next_valid_ = false;
  int next_ball_index_ = -1;
  bounce::core::engine::BallCollisionStep next_step_{};
  bounce::core::events::CollisionEvent next_event_{};
};

LiveSetup make_default_live_setup();
void sync_shared_controls(LiveSetup& setup);
void recompute_domain(LiveSetup& setup);
// Clamp line_count to [1,100] and rebuild balls at even t on P0→P1.
// Defaults: vx=0, vy=0, restitution=1, g=setup.gravity; ball_id=0..N-1.
void regenerate_line_balls(LiveSetup& setup);
std::string setup_to_json(const LiveSetup& setup);
bool write_setup_json(const LiveSetup& setup, const std::string& path, std::string& error);
// Minimal bounce-plugin-setup-v1 loader (fixture/smoke). Returns false + error on parse fail.
bool load_setup_json(const std::string& path, LiveSetup& setup, std::string& error);

// Center-X align clip helpers (C-004-T2). Domain = Bézier control extents.
inline double curve_center_x(const LiveSetup& setup) {
  return 0.5 * (setup.domain_min + setup.domain_max);
}

// Convert snap threshold from screen pixels to world X via current view width.
inline double snap_threshold_world_x(double view_x_min, double view_x_max, float canvas_width_px,
                                     float snap_px = 6.0f) {
  const float w = canvas_width_px > 1.0f ? canvas_width_px : 1.0f;
  return static_cast<double>(snap_px) * (view_x_max - view_x_min) / static_cast<double>(w);
}

inline double maybe_snap_x(double wx, double x_center, double thr_world) {
  return std::abs(wx - x_center) <= thr_world ? x_center : wx;
}

} // namespace bounce::plugin
