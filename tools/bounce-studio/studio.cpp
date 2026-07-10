// SPDX-License-Identifier: GPL-3.0-only
#include "studio.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace bounce_studio {
namespace {

bounce::core::curve::Vec2 eval_bezier_at_x(const bounce::core::curve::CompiledPiecewiseBezier& curve,
                                           double contact_x) {
  constexpr double kEps = 1e-9;
  for (const auto& segment : curve.segments) {
    double xmin = segment.control[0].x;
    double xmax = segment.control[0].x;
    for (const auto& p : segment.control) {
      xmin = std::min(xmin, p.x);
      xmax = std::max(xmax, p.x);
    }
    if (contact_x < xmin - kEps || contact_x > xmax + kEps) {
      continue;
    }
    double slo = 0.0;
    double shi = 1.0;
    for (int i = 0; i < 64; ++i) {
      const double sm = 0.5 * (slo + shi);
      const double xm = bounce::core::curve::eval(segment, sm).x;
      if (xm < contact_x) {
        slo = sm;
      } else {
        shi = sm;
      }
    }
    const double s = 0.5 * (slo + shi);
    return bounce::core::curve::eval(segment, s);
  }
  if (!curve.segments.empty()) {
    return bounce::core::curve::eval(curve.segments.front(), 0.0);
  }
  return {};
}

void apply_event(PlaybackState& pb, const bounce::core::events::CollisionEvent& event,
                 const bounce::core::curve::CompiledPiecewiseBezier& curve) {
  const int idx = event.ball_id;
  if (idx < 0 || idx >= static_cast<int>(pb.current.size())) {
    return;
  }
  auto& state = pb.current[static_cast<std::size_t>(idx)];
  const double dt = event.t - pb.arc_start_t[static_cast<std::size_t>(idx)];
  const double vy_contact = state.vy - state.g * dt;
  const double nx = event.normal_x;
  const double ny = event.normal_y;
  const double vn = state.vx * nx + vy_contact * ny;
  const double restitution = pb.restitutions[static_cast<std::size_t>(idx)];
  bounce::core::engine::ReflectedVelocity reflected{};
  reflected.vx = state.vx - (1.0 + restitution) * vn * nx;
  reflected.vy = vy_contact - (1.0 + restitution) * vn * ny;
  reflected.normal_speed_out = std::abs(vn);
  if (bounce::core::engine::should_settle_after_bounce(restitution, reflected.normal_speed_out)) {
    pb.settled[static_cast<std::size_t>(idx)] = true;
    pb.settle_pos[static_cast<std::size_t>(idx)] = eval_bezier_at_x(curve, event.s);
    return;
  }
  const auto curve_pos = eval_bezier_at_x(curve, event.s);
  state.x0 = curve_pos.x;
  state.y0 = curve_pos.y;
  state.vx = reflected.vx;
  state.vy = reflected.vy;
  pb.arc_start_t[static_cast<std::size_t>(idx)] = event.t;
}

std::string fmt_num(double v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.17g", v);
  return buf;
}

void draw_filled_circle(SDL_Renderer* renderer, int cx, int cy, int radius) {
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      if (dx * dx + dy * dy <= radius * radius) {
        SDL_RenderDrawPoint(renderer, cx + dx, cy + dy);
      }
    }
  }
}

void draw_hud(SDL_Renderer* renderer, Mode mode, double gravity, double restitution, double sim_t,
              int event_count, bool playing) {
  // Simple top status bar (no text raster — stdout carries numeric HUD).
  SDL_SetRenderDrawColor(renderer, 20, 24, 32, 255);
  SDL_Rect bar{0, 0, kWindowW, 28};
  SDL_RenderFillRect(renderer, &bar);
  SDL_SetRenderDrawColor(renderer, 90, 160, 220, 255);
  if (mode == Mode::Edit) {
    SDL_Rect chip{8, 6, 48, 16};
    SDL_RenderFillRect(renderer, &chip);
  } else if (playing) {
    SDL_Rect chip{8, 6, 48, 16};
    SDL_SetRenderDrawColor(renderer, 80, 200, 120, 255);
    SDL_RenderFillRect(renderer, &chip);
  } else {
    SDL_Rect chip{8, 6, 48, 16};
    SDL_SetRenderDrawColor(renderer, 200, 160, 80, 255);
    SDL_RenderFillRect(renderer, &chip);
  }
  // Gravity / restitution meters (relative bars).
  const int g_px = static_cast<int>(std::clamp(gravity / 30.0, 0.0, 1.0) * 120.0);
  SDL_SetRenderDrawColor(renderer, 220, 120, 80, 255);
  SDL_Rect gbar{70, 10, g_px, 8};
  SDL_RenderFillRect(renderer, &gbar);
  const int e_px = static_cast<int>(std::clamp(restitution, 0.0, 1.0) * 80.0);
  SDL_SetRenderDrawColor(renderer, 120, 200, 220, 255);
  SDL_Rect ebar{210, 10, e_px, 8};
  SDL_RenderFillRect(renderer, &ebar);
  (void)sim_t;
  (void)event_count;
}

void print_help() {
  std::cout
      << "bounce-studio controls:\n"
      << "  mouse drag  edit Bézier handles / ball rest positions (Edit mode)\n"
      << "  Space       Play / Pause (runs frozen exact engine)\n"
      << "  R           Reset to edit pose\n"
      << "  C           Copy setup JSON (clipboard + file)\n"
      << "  [ / ]       gravity -1 / +1\n"
      << "  , / .       restitution -0.05 / +0.05\n"
      << "  H           print this help\n"
      << "  Esc / Q     quit\n";
}

void print_status(Mode mode, const StudioSetup& setup, double sim_t, int events, bool playing) {
  const double e = setup.balls.empty() ? 1.0 : setup.balls.front().restitution;
  std::cout << "status mode=" << (mode == Mode::Edit ? "edit" : "play")
            << " playing=" << (playing ? 1 : 0) << " g=" << fmt_num(setup.gravity)
            << " e=" << fmt_num(e) << " balls=" << setup.balls.size()
            << " segs=" << setup.curve.segments.size() << " t=" << fmt_num(sim_t)
            << " events=" << events << '\n';
}

} // namespace

StudioSetup make_default_setup() {
  StudioSetup setup{};
  setup.domain_min = 0.0;
  setup.domain_max = 12.0;
  setup.gravity = 11.0;
  setup.scenario_id = "studio-setup";
  setup.curve_id = "studio-curve";

  bounce::core::curve::CompiledBezierSegment a{};
  a.kind = bounce::core::curve::BezierKind::Quadratic;
  a.control[0] = {0.0, 6.0};
  a.control[1] = {3.0, 0.5};
  a.control[2] = {6.0, 0.5};

  bounce::core::curve::CompiledBezierSegment b{};
  b.kind = bounce::core::curve::BezierKind::Quadratic;
  b.control[0] = {6.0, 0.5};
  b.control[1] = {9.0, 0.5};
  b.control[2] = {12.0, 6.0};

  setup.curve.segments = {a, b};

  StudioBall ball{};
  ball.ball_id = 0;
  ball.x = 4.0;
  ball.y = 3.0;
  ball.vx = 1.25;
  ball.vy = 0.0;
  ball.radius = 0.1;
  ball.restitution = 1.0;
  setup.balls.push_back(ball);
  return setup;
}

void sync_shared_controls(StudioSetup& setup) {
  auto& segs = setup.curve.segments;
  for (std::size_t i = 1; i < segs.size(); ++i) {
    // Keep C0: start of segment i matches end of segment i-1.
    segs[i].control[0] = segs[i - 1].control[2];
  }
}

void recompute_domain(StudioSetup& setup) {
  if (setup.curve.segments.empty()) {
    setup.domain_min = 0.0;
    setup.domain_max = 1.0;
    return;
  }
  double xmin = setup.curve.segments.front().control[0].x;
  double xmax = xmin;
  for (const auto& seg : setup.curve.segments) {
    for (int i = 0; i < 3; ++i) {
      xmin = std::min(xmin, seg.control[static_cast<std::size_t>(i)].x);
      xmax = std::max(xmax, seg.control[static_cast<std::size_t>(i)].x);
    }
  }
  setup.domain_min = xmin;
  setup.domain_max = xmax;
  if (!(setup.domain_max > setup.domain_min)) {
    setup.domain_max = setup.domain_min + 1.0;
  }
}

Viewport compute_viewport(const StudioSetup& setup) {
  Viewport vp{};
  double xmin = setup.domain_min;
  double xmax = setup.domain_max;
  double ymin = 0.0;
  double ymax = 1.0;
  bool first = true;
  for (const auto& seg : setup.curve.segments) {
    for (int i = 0; i < 3; ++i) {
      const auto& p = seg.control[static_cast<std::size_t>(i)];
      if (first) {
        xmin = xmax = p.x;
        ymin = ymax = p.y;
        first = false;
      } else {
        xmin = std::min(xmin, p.x);
        xmax = std::max(xmax, p.x);
        ymin = std::min(ymin, p.y);
        ymax = std::max(ymax, p.y);
      }
    }
  }
  for (const auto& ball : setup.balls) {
    xmin = std::min(xmin, ball.x - ball.radius);
    xmax = std::max(xmax, ball.x + ball.radius);
    ymin = std::min(ymin, ball.y - ball.radius);
    ymax = std::max(ymax, ball.y + ball.radius);
  }
  const double dx = std::max(1e-6, xmax - xmin);
  const double dy = std::max(1e-6, ymax - ymin);
  const double pad_x = 0.08 * dx;
  const double pad_y = 0.12 * dy;
  vp.x_min = xmin - pad_x;
  vp.x_max = xmax + pad_x;
  vp.y_min = ymin - pad_y;
  vp.y_max = ymax + pad_y;
  return vp;
}

void world_to_screen(const Viewport& vp, double wx, double wy, int window_w, int window_h, int& sx,
                     int& sy) {
  const double u = (wx - vp.x_min) / (vp.x_max - vp.x_min);
  const double v = (wy - vp.y_min) / (vp.y_max - vp.y_min);
  sx = static_cast<int>(std::lround(u * (window_w - 1)));
  // y-up world → y-down screen
  sy = static_cast<int>(std::lround((1.0 - v) * (window_h - 1)));
}

void screen_to_world(const Viewport& vp, int sx, int sy, int window_w, int window_h, double& wx,
                     double& wy) {
  const double u = static_cast<double>(sx) / static_cast<double>(window_w - 1);
  const double v = 1.0 - static_cast<double>(sy) / static_cast<double>(window_h - 1);
  wx = vp.x_min + u * (vp.x_max - vp.x_min);
  wy = vp.y_min + v * (vp.y_max - vp.y_min);
}

HandleId hit_test(const StudioSetup& setup, const Viewport& vp, int mx, int my, int window_w,
                  int window_h, double hit_px) {
  HandleId best{};
  double best_d2 = hit_px * hit_px;

  for (std::size_t bi = 0; bi < setup.balls.size(); ++bi) {
    int sx = 0;
    int sy = 0;
    world_to_screen(vp, setup.balls[bi].x, setup.balls[bi].y, window_w, window_h, sx, sy);
    const double dx = static_cast<double>(sx - mx);
    const double dy = static_cast<double>(sy - my);
    const double d2 = dx * dx + dy * dy;
    if (d2 <= best_d2) {
      best_d2 = d2;
      best = HandleId{};
      best.is_ball = true;
      best.ball_index = static_cast<int>(bi);
    }
  }

  for (std::size_t si = 0; si < setup.curve.segments.size(); ++si) {
    for (int ci = 0; ci < 3; ++ci) {
      const auto& p = setup.curve.segments[si].control[static_cast<std::size_t>(ci)];
      int sx = 0;
      int sy = 0;
      world_to_screen(vp, p.x, p.y, window_w, window_h, sx, sy);
      const double dx = static_cast<double>(sx - mx);
      const double dy = static_cast<double>(sy - my);
      const double d2 = dx * dx + dy * dy;
      if (d2 <= best_d2) {
        best_d2 = d2;
        best = HandleId{};
        best.segment = static_cast<int>(si);
        best.control = ci;
      }
    }
  }
  return best;
}

void apply_drag(StudioSetup& setup, HandleId id, double world_x, double world_y) {
  if (!id.valid()) {
    return;
  }
  if (id.is_ball) {
    auto& ball = setup.balls[static_cast<std::size_t>(id.ball_index)];
    ball.x = world_x;
    ball.y = world_y;
    return;
  }
  auto& segs = setup.curve.segments;
  const int si = id.segment;
  const int ci = id.control;
  segs[static_cast<std::size_t>(si)].control[static_cast<std::size_t>(ci)].x = world_x;
  segs[static_cast<std::size_t>(si)].control[static_cast<std::size_t>(ci)].y = world_y;

  // Keep C0 junctions: dragging end of segment N updates start of N+1 (and vice versa).
  if (ci == 2 && si + 1 < static_cast<int>(segs.size())) {
    segs[static_cast<std::size_t>(si + 1)].control[0].x = world_x;
    segs[static_cast<std::size_t>(si + 1)].control[0].y = world_y;
  }
  if (ci == 0 && si > 0) {
    segs[static_cast<std::size_t>(si - 1)].control[2].x = world_x;
    segs[static_cast<std::size_t>(si - 1)].control[2].y = world_y;
  }
  recompute_domain(setup);
}

std::string setup_to_json(const StudioSetup& setup) {
  std::ostringstream out;
  out << "{\n";
  out << "  \"schema_version\": \"1\",\n";
  out << "  \"scenario_id\": \"" << setup.scenario_id << "\",\n";
  out << "  \"family\": \"STUDIO\",\n";
  out << "  \"provenance_tier\": 2,\n";
  out << "  \"curve\": {\n";
  out << "    \"curve_id\": \"" << setup.curve_id << "\",\n";
  out << "    \"family\": \"piecewise-bezier\",\n";
  out << "    \"domain\": [\n";
  out << "      \"" << fmt_num(setup.domain_min) << "\",\n";
  out << "      \"" << fmt_num(setup.domain_max) << "\"\n";
  out << "    ],\n";
  out << "    \"segments\": [\n";
  for (std::size_t si = 0; si < setup.curve.segments.size(); ++si) {
    const auto& seg = setup.curve.segments[si];
    out << "      {\n";
    out << "        \"kind\": \"quadratic\",\n";
    out << "        \"control\": [\n";
    for (int ci = 0; ci < 3; ++ci) {
      const auto& p = seg.control[static_cast<std::size_t>(ci)];
      out << "          [\n";
      out << "            " << fmt_num(p.x) << ",\n";
      out << "            " << fmt_num(p.y) << "\n";
      out << "          ]" << (ci < 2 ? "," : "") << "\n";
    }
    out << "        ]\n";
    out << "      }" << (si + 1 < setup.curve.segments.size() ? "," : "") << "\n";
  }
  out << "    ]\n";
  out << "  },\n";
  out << "  \"initial_state\": [\n";
  for (std::size_t bi = 0; bi < setup.balls.size(); ++bi) {
    const auto& ball = setup.balls[bi];
    out << "    {\n";
    out << "      \"ball_id\": " << ball.ball_id << ",\n";
    out << "      \"pos\": {\n";
    out << "        \"x\": \"" << fmt_num(ball.x) << "\",\n";
    out << "        \"y\": \"" << fmt_num(ball.y) << "\"\n";
    out << "      },\n";
    out << "      \"vel\": {\n";
    out << "        \"vx\": \"" << fmt_num(ball.vx) << "\",\n";
    out << "        \"vy\": \"" << fmt_num(ball.vy) << "\"\n";
    out << "      },\n";
    out << "      \"radius\": \"" << fmt_num(ball.radius) << "\",\n";
    out << "      \"restitution\": \"" << fmt_num(ball.restitution) << "\"\n";
    out << "    }" << (bi + 1 < setup.balls.size() ? "," : "") << "\n";
  }
  out << "  ],\n";
  out << "  \"physics\": {\n";
  out << "    \"gravity\": \"" << fmt_num(setup.gravity) << "\"\n";
  out << "  },\n";
  out << "  \"reference_events\": [],\n";
  out << "  \"verification\": {\n";
  out << "    \"method\": \"none-studio-export\",\n";
  out << "    \"residual_max\": \"0\"\n";
  out << "  }\n";
  out << "}\n";
  return out.str();
}

bool write_setup_json(const StudioSetup& setup, const std::string& path, std::string& error) {
  std::ofstream out(path);
  if (!out) {
    error = "failed to open " + path;
    return false;
  }
  out << setup_to_json(setup);
  if (!out) {
    error = "failed to write " + path;
    return false;
  }
  return true;
}

bool copy_setup(const StudioSetup& setup, const std::string& path, std::string& error,
                bool use_clipboard) {
  const std::string json = setup_to_json(setup);
  {
    std::ofstream out(path);
    if (!out) {
      error = "failed to open " + path;
      return false;
    }
    out << json;
    if (!out) {
      error = "failed to write " + path;
      return false;
    }
  }
  std::cout << "copy: wrote " << path << " (" << json.size() << " bytes)\n";
  std::cout << "----- begin setup JSON -----\n" << json << "----- end setup JSON -----\n";
  if (use_clipboard) {
    if (SDL_SetClipboardText(json.c_str()) == 0) {
      std::cout << "copy: clipboard ok\n";
    } else {
      std::cout << "copy: clipboard unavailable (" << SDL_GetError() << "); file+stdout ok\n";
    }
  }
  return true;
}

bounce::core::scenario::CalibrationScenario to_calibration(const StudioSetup& setup) {
  bounce::core::scenario::CalibrationScenario sc{};
  sc.curve_family = bounce::core::scenario::ScenarioCurveFamily::PiecewiseBezier;
  sc.piecewise_bezier = setup.curve;
  sc.domain_min = setup.domain_min;
  sc.domain_max = setup.domain_max;
  sc.ball_count = std::min(static_cast<int>(setup.balls.size()), kMaxStudioBalls);
  for (int i = 0; i < sc.ball_count; ++i) {
    const auto& src = setup.balls[static_cast<std::size_t>(i)];
    auto& dst = sc.balls[static_cast<std::size_t>(i)];
    dst.ball_id = src.ball_id;
    dst.restitution = src.restitution;
    dst.init.x0 = src.x;
    dst.init.y0 = src.y;
    dst.init.vx = src.vx;
    dst.init.vy = src.vy;
    dst.init.g = setup.gravity;
  }
  sc.ref_event_count = 0;
  return sc;
}

bool rebuild_playback(const StudioSetup& setup, PlaybackState& pb, int max_events,
                      std::string& error) {
  pb = PlaybackState{};
  const auto scenario = to_calibration(setup);
  struct Ctx {
    std::vector<bounce::core::events::CollisionEvent>* events = nullptr;
  } ctx{&pb.events};

  bounce::core::engine::EventEmitSink sink{};
  sink.user_data = &ctx;
  sink.on_event = [](void* user_data, const bounce::core::events::CollisionEvent& event) -> bool {
    auto* c = static_cast<Ctx*>(user_data);
    c->events->push_back(event);
    return true;
  };

  const auto result =
      bounce::core::scenario::run_calibration_scenario(scenario, max_events, &sink);
  if (result.count != static_cast<int>(pb.events.size())) {
    error = "event stream mismatch from frozen engine";
    return false;
  }

  pb.inits.resize(static_cast<std::size_t>(scenario.ball_count));
  pb.current.resize(static_cast<std::size_t>(scenario.ball_count));
  pb.restitutions.resize(static_cast<std::size_t>(scenario.ball_count));
  pb.arc_start_t.assign(static_cast<std::size_t>(scenario.ball_count), 0.0);
  pb.settled.assign(static_cast<std::size_t>(scenario.ball_count), false);
  pb.settle_pos.assign(static_cast<std::size_t>(scenario.ball_count), {});
  for (int i = 0; i < scenario.ball_count; ++i) {
    pb.inits[static_cast<std::size_t>(i)] = scenario.balls[static_cast<std::size_t>(i)].init;
    pb.current[static_cast<std::size_t>(i)] = pb.inits[static_cast<std::size_t>(i)];
    pb.restitutions[static_cast<std::size_t>(i)] =
        scenario.balls[static_cast<std::size_t>(i)].restitution;
  }
  pb.end_time = pb.events.empty() ? 0.0 : pb.events.back().t;
  pb.next_event = 0;
  pb.ready = true;
  return true;
}

void reset_playback(PlaybackState& pb) {
  for (std::size_t i = 0; i < pb.inits.size(); ++i) {
    pb.current[i] = pb.inits[i];
    pb.arc_start_t[i] = 0.0;
    pb.settled[i] = false;
  }
  pb.next_event = 0;
}

void advance_playback_to(PlaybackState& pb, double t,
                         const bounce::core::curve::CompiledPiecewiseBezier& curve) {
  if (!pb.ready) {
    return;
  }
  if (t < 0.0) {
    t = 0.0;
  }
  // Restart if seeking backwards.
  if (pb.next_event > 0 && (pb.events.empty() || t + 1e-15 < pb.events[pb.next_event - 1].t)) {
    reset_playback(pb);
  }
  while (pb.next_event < pb.events.size() && pb.events[pb.next_event].t <= t + 1e-15) {
    apply_event(pb, pb.events[pb.next_event], curve);
    ++pb.next_event;
  }
}

bounce::core::curve::Vec2 ball_pos_at(const PlaybackState& pb, int ball_index, double t) {
  if (ball_index < 0 || ball_index >= static_cast<int>(pb.current.size())) {
    return {};
  }
  if (pb.settled[static_cast<std::size_t>(ball_index)]) {
    return pb.settle_pos[static_cast<std::size_t>(ball_index)];
  }
  const auto& state = pb.current[static_cast<std::size_t>(ball_index)];
  const double dt = t - pb.arc_start_t[static_cast<std::size_t>(ball_index)];
  const auto p = bounce::core::engine::position_at_time(state, dt);
  return {p.x, p.y};
}

int run_studio(const StudioSetup& initial, const std::string& copy_path) {
  StudioSetup setup = initial;
  sync_shared_controls(setup);
  recompute_domain(setup);

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
    std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
    return 1;
  }

  SDL_Window* window =
      SDL_CreateWindow("bounce-studio (I-009-T1)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                       kWindowW, kWindowH, SDL_WINDOW_SHOWN);
  if (window == nullptr) {
    std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << '\n';
    SDL_Quit();
    return 1;
  }
  SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
  if (renderer == nullptr) {
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  }
  if (renderer == nullptr) {
    std::cerr << "SDL_CreateRenderer failed: " << SDL_GetError() << '\n';
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  print_help();
  print_status(Mode::Edit, setup, 0.0, 0, false);

  Mode mode = Mode::Edit;
  PlaybackState pb{};
  bool playing = false;
  double sim_t = 0.0;
  Uint32 play_anchor_ticks = 0;
  double play_anchor_t = 0.0;

  HandleId drag{};
  bool dragging = false;

  bool running = true;
  while (running) {
    SDL_Event ev{};
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) {
        running = false;
      } else if (ev.type == SDL_KEYDOWN) {
        const SDL_Keycode key = ev.key.keysym.sym;
        if (key == SDLK_ESCAPE || key == SDLK_q) {
          running = false;
        } else if (key == SDLK_h) {
          print_help();
        } else if (key == SDLK_LEFTBRACKET) {
          setup.gravity = std::max(0.1, setup.gravity - 1.0);
          print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
        } else if (key == SDLK_RIGHTBRACKET) {
          setup.gravity = std::min(50.0, setup.gravity + 1.0);
          print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
        } else if (key == SDLK_COMMA) {
          for (auto& ball : setup.balls) {
            ball.restitution = std::max(0.05, ball.restitution - 0.05);
          }
          print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
        } else if (key == SDLK_PERIOD) {
          for (auto& ball : setup.balls) {
            ball.restitution = std::min(1.0, ball.restitution + 0.05);
          }
          print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
        } else if (key == SDLK_c) {
          std::string err;
          if (!copy_setup(setup, copy_path, err, true)) {
            std::cerr << "copy failed: " << err << '\n';
          }
        } else if (key == SDLK_r) {
          mode = Mode::Edit;
          playing = false;
          sim_t = 0.0;
          pb = PlaybackState{};
          std::cout << "reset: edit pose\n";
          print_status(mode, setup, sim_t, 0, playing);
        } else if (key == SDLK_SPACE) {
          if (mode == Mode::Edit || !pb.ready) {
            std::string err;
            if (!rebuild_playback(setup, pb, 200, err)) {
              std::cerr << "play failed: " << err << '\n';
            } else {
              mode = Mode::Play;
              playing = true;
              sim_t = 0.0;
              reset_playback(pb);
              play_anchor_ticks = SDL_GetTicks();
              play_anchor_t = 0.0;
              std::cout << "play: engine events=" << pb.events.size()
                        << " end_t=" << fmt_num(pb.end_time) << '\n';
              print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
            }
          } else {
            if (playing) {
              playing = false;
              std::cout << "pause: t=" << fmt_num(sim_t) << '\n';
            } else {
              playing = true;
              play_anchor_ticks = SDL_GetTicks();
              play_anchor_t = sim_t;
              std::cout << "resume: t=" << fmt_num(sim_t) << '\n';
            }
            print_status(mode, setup, sim_t, static_cast<int>(pb.events.size()), playing);
          }
        }
      } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
        if (mode == Mode::Edit) {
          const Viewport vp = compute_viewport(setup);
          drag = hit_test(setup, vp, ev.button.x, ev.button.y, kWindowW, kWindowH);
          dragging = drag.valid();
          if (dragging) {
            std::cout << "drag: "
                      << (drag.is_ball ? ("ball " + std::to_string(drag.ball_index))
                                       : ("seg " + std::to_string(drag.segment) + " ctrl " +
                                          std::to_string(drag.control)))
                      << '\n';
          }
        }
      } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
        dragging = false;
        drag = HandleId{};
      } else if (ev.type == SDL_MOUSEMOTION && dragging && mode == Mode::Edit) {
        const Viewport vp = compute_viewport(setup);
        double wx = 0.0;
        double wy = 0.0;
        screen_to_world(vp, ev.motion.x, ev.motion.y, kWindowW, kWindowH, wx, wy);
        apply_drag(setup, drag, wx, wy);
      }
    }

    if (mode == Mode::Play && playing && pb.ready) {
      const Uint32 now = SDL_GetTicks();
      sim_t = play_anchor_t + static_cast<double>(now - play_anchor_ticks) / 1000.0;
      if (sim_t > pb.end_time + 0.5) {
        playing = false;
        sim_t = pb.end_time;
        std::cout << "play: finished\n";
      }
      advance_playback_to(pb, sim_t, setup.curve);
    }

    const Viewport vp = compute_viewport(setup);
    SDL_SetRenderDrawColor(renderer, 18, 20, 28, 255);
    SDL_RenderClear(renderer);

    // Grid
    SDL_SetRenderDrawColor(renderer, 36, 40, 52, 255);
    for (int i = 0; i <= 10; ++i) {
      const int x = i * (kWindowW / 10);
      const int y = i * (kWindowH / 10);
      SDL_RenderDrawLine(renderer, x, 0, x, kWindowH);
      SDL_RenderDrawLine(renderer, 0, y, kWindowW, y);
    }

    // Curve polyline
    SDL_SetRenderDrawColor(renderer, 220, 220, 230, 255);
    for (const auto& seg : setup.curve.segments) {
      int prev_x = 0;
      int prev_y = 0;
      bool have = false;
      for (int i = 0; i <= 48; ++i) {
        const double s = static_cast<double>(i) / 48.0;
        const auto p = bounce::core::curve::eval(seg, s);
        int sx = 0;
        int sy = 0;
        world_to_screen(vp, p.x, p.y, kWindowW, kWindowH, sx, sy);
        if (have) {
          SDL_RenderDrawLine(renderer, prev_x, prev_y, sx, sy);
        }
        prev_x = sx;
        prev_y = sy;
        have = true;
      }
    }

    // Control handles + arms
    if (mode == Mode::Edit) {
      for (const auto& seg : setup.curve.segments) {
        int p0x = 0, p0y = 0, p1x = 0, p1y = 0, p2x = 0, p2y = 0;
        world_to_screen(vp, seg.control[0].x, seg.control[0].y, kWindowW, kWindowH, p0x, p0y);
        world_to_screen(vp, seg.control[1].x, seg.control[1].y, kWindowW, kWindowH, p1x, p1y);
        world_to_screen(vp, seg.control[2].x, seg.control[2].y, kWindowW, kWindowH, p2x, p2y);
        SDL_SetRenderDrawColor(renderer, 90, 110, 140, 255);
        SDL_RenderDrawLine(renderer, p0x, p0y, p1x, p1y);
        SDL_RenderDrawLine(renderer, p1x, p1y, p2x, p2y);
        SDL_SetRenderDrawColor(renderer, 240, 200, 80, 255);
        draw_filled_circle(renderer, p0x, p0y, 5);
        draw_filled_circle(renderer, p2x, p2y, 5);
        SDL_SetRenderDrawColor(renderer, 120, 200, 255, 255);
        draw_filled_circle(renderer, p1x, p1y, 5);
      }
    }

    // Balls
    for (std::size_t bi = 0; bi < setup.balls.size(); ++bi) {
      double bx = setup.balls[bi].x;
      double by = setup.balls[bi].y;
      if (mode == Mode::Play && pb.ready) {
        const auto pos = ball_pos_at(pb, static_cast<int>(bi), sim_t);
        bx = pos.x;
        by = pos.y;
      }
      int sx = 0;
      int sy = 0;
      world_to_screen(vp, bx, by, kWindowW, kWindowH, sx, sy);
      const double span = vp.x_max - vp.x_min;
      const int r_px =
          std::max(4, static_cast<int>(std::lround(setup.balls[bi].radius / span * kWindowW)));
      SDL_SetRenderDrawColor(renderer, 240, 120, 100, 255);
      draw_filled_circle(renderer, sx, sy, r_px);
    }

    const double e = setup.balls.empty() ? 1.0 : setup.balls.front().restitution;
    draw_hud(renderer, mode, setup.gravity, e, sim_t, static_cast<int>(pb.events.size()), playing);
    SDL_RenderPresent(renderer);
    SDL_Delay(8);
  }

  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}

int run_demo(const std::string& copy_path) {
  // L-21 scripted walkthrough: default → drag curve handle → drag ball → tweak g → play → copy.
  StudioSetup setup = make_default_setup();
  std::cout << "demo: start default setup\n";
  print_status(Mode::Edit, setup, 0.0, 0, false);

  // Drag middle control of first segment upward (vector-handle feel).
  apply_drag(setup, HandleId{0, 1, false, -1}, 3.0, 2.0);
  std::cout << "demo: dragged seg0 ctrl1 → (3, 2)\n";

  // Drag ball rest pose.
  apply_drag(setup, HandleId{-1, -1, true, 0}, 3.5, 4.0);
  std::cout << "demo: dragged ball0 → (3.5, 4)\n";

  setup.gravity = 12.0;
  std::cout << "demo: gravity → 12\n";

  PlaybackState pb{};
  std::string err;
  if (!rebuild_playback(setup, pb, 200, err)) {
    std::cerr << "demo play failed: " << err << '\n';
    return 1;
  }
  std::cout << "demo: play events=" << pb.events.size() << " end_t=" << fmt_num(pb.end_time)
            << '\n';
  // Sample a few playback times (same path as interactive animation).
  for (double t : {0.0, 0.25, 0.5, 1.0}) {
    if (t > pb.end_time && !pb.events.empty()) {
      t = pb.end_time;
    }
    advance_playback_to(pb, t, setup.curve);
    const auto pos = ball_pos_at(pb, 0, t);
    std::cout << "demo: t=" << fmt_num(t) << " ball0=(" << fmt_num(pos.x) << "," << fmt_num(pos.y)
              << ")\n";
  }

  // Clipboard may be unavailable headless; always write file + stdout.
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    std::cout << "demo: SDL_Init skipped/failed (" << SDL_GetError()
              << "); copying via file+stdout only\n";
    if (!write_setup_json(setup, copy_path, err)) {
      std::cerr << "demo copy failed: " << err << '\n';
      return 1;
    }
    const std::string json = setup_to_json(setup);
    std::cout << "copy: wrote " << copy_path << " (" << json.size() << " bytes)\n";
    std::cout << "----- begin setup JSON -----\n" << json << "----- end setup JSON -----\n";
    return 0;
  }
  if (!copy_setup(setup, copy_path, err, true)) {
    std::cerr << "demo copy failed: " << err << '\n';
    SDL_Quit();
    return 1;
  }
  SDL_Quit();
  std::cout << "demo: done\n";
  return 0;
}

} // namespace bounce_studio
