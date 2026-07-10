// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/ballistic.hpp"
#include "bounce/engine/collision_sim.hpp"
#include "bounce/events/collision_event.hpp"
#include "bounce/scenario/calibration_loader.hpp"

#include <string>
#include <vector>

namespace bounce_studio {

constexpr int kMaxStudioBalls = bounce::core::scenario::kMaxScenarioBalls;
constexpr int kWindowW = 960;
constexpr int kWindowH = 640;

struct StudioBall {
  int ball_id = 0;
  double x = 0.0;
  double y = 0.0;
  double vx = 0.0;
  double vy = 0.0;
  double radius = 0.1;
  double restitution = 1.0;
};

struct StudioSetup {
  // Editable piecewise-quadratic Bézier control points (vector-drawing style).
  // Shared junction points are duplicated across adjacent segments and kept in sync on drag.
  bounce::core::curve::CompiledPiecewiseBezier curve{};
  double domain_min = 0.0;
  double domain_max = 12.0;
  double gravity = 11.0;
  std::vector<StudioBall> balls{};
  std::string scenario_id = "studio-setup";
  std::string curve_id = "studio-curve";
};

struct Viewport {
  double x_min = -0.5;
  double x_max = 12.5;
  double y_min = -1.0;
  double y_max = 8.0;
};

struct HandleId {
  int segment = -1;
  int control = -1; // 0..2 for quadratic
  bool is_ball = false;
  int ball_index = -1;
  bool valid() const { return is_ball ? ball_index >= 0 : (segment >= 0 && control >= 0); }
};

enum class Mode { Edit, Play };

struct PlaybackState {
  std::vector<bounce::core::events::CollisionEvent> events{};
  std::vector<bounce::core::engine::BallisticInit> inits{};
  std::vector<bounce::core::engine::BallisticInit> current{};
  std::vector<double> restitutions{};
  std::vector<double> arc_start_t{};
  std::vector<bool> settled{};
  std::vector<bounce::core::curve::Vec2> settle_pos{};
  double end_time = 0.0;
  std::size_t next_event = 0;
  bool ready = false;
};

StudioSetup make_default_setup();
std::string setup_to_json(const StudioSetup& setup);
bool write_setup_json(const StudioSetup& setup, const std::string& path, std::string& error);
bool copy_setup(const StudioSetup& setup, const std::string& path, std::string& error,
                bool use_clipboard);

bounce::core::scenario::CalibrationScenario to_calibration(const StudioSetup& setup);
bool rebuild_playback(const StudioSetup& setup, PlaybackState& pb, int max_events,
                      std::string& error);
void reset_playback(PlaybackState& pb);
void advance_playback_to(PlaybackState& pb, double t,
                         const bounce::core::curve::CompiledPiecewiseBezier& curve);
bounce::core::curve::Vec2 ball_pos_at(const PlaybackState& pb, int ball_index, double t);

void sync_shared_controls(StudioSetup& setup);
void recompute_domain(StudioSetup& setup);
Viewport compute_viewport(const StudioSetup& setup);

HandleId hit_test(const StudioSetup& setup, const Viewport& vp, int mx, int my, int window_w,
                  int window_h, double hit_px = 12.0);
void apply_drag(StudioSetup& setup, HandleId id, double world_x, double world_y);

void world_to_screen(const Viewport& vp, double wx, double wy, int window_w, int window_h, int& sx,
                     int& sy);
void screen_to_world(const Viewport& vp, int sx, int sy, int window_w, int window_h, double& wx,
                     double& wy);

// Interactive SDL loop. Returns process exit code.
int run_studio(const StudioSetup& initial, const std::string& copy_path);

// Headless scripted demo: mutate → play → copy JSON. Evidence path for L-21 without GUI.
int run_demo(const std::string& copy_path);

} // namespace bounce_studio
