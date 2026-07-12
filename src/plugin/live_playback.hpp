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
#include <cstddef>
#include <string>
#include <vector>

namespace bounce::plugin {

constexpr int kMaxLiveBalls = bounce::core::engine::kMaxBalls;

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
};

struct LiveBallPose {
  bounce::core::curve::Vec2 pos{};
  bool settled = false;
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
  int ball_count() const { return ball_count_; }
  int event_count() const { return event_count_; }
  double sim_time() const { return sim_time_; }
  bool ready() const { return ready_; }
  const bounce::core::events::CollisionEvent* last_event() const {
    return event_count_ > 0 ? &last_event_ : nullptr;
  }
  bool peek_next_event_time(double& t_out) const;

private:
  struct BallRuntime {
    bounce::core::engine::ActiveBall active{};
    bounce::core::curve::Vec2 settle_pos{};
  };

  LiveSetup setup_{};
  std::array<BallRuntime, kMaxLiveBalls> balls_{};
  int ball_count_ = 0;
  double sim_time_ = 0.0;
  int event_count_ = 0;
  bool ready_ = false;
  bounce::core::events::CollisionEvent last_event_{};
  // Cached earliest pending contact beyond last advance horizon (UI hint only).
  bool next_valid_ = false;
  int next_ball_index_ = -1;
  bounce::core::engine::BallCollisionStep next_step_{};
  bounce::core::events::CollisionEvent next_event_{};
};

LiveSetup make_default_live_setup();
void sync_shared_controls(LiveSetup& setup);
void recompute_domain(LiveSetup& setup);
std::string setup_to_json(const LiveSetup& setup);
bool write_setup_json(const LiveSetup& setup, const std::string& path, std::string& error);

} // namespace bounce::plugin
