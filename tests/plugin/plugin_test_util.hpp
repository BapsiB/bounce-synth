// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Shared helpers for bounce-plugin-tests: bit-exact comparisons and random setups.

#include "collision_midi.hpp"
#include "live_playback.hpp"

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/vca.hpp"
#include "bounce/events/collision_event.hpp"

#include <bit>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace bounce::plugin::test {

inline bool same_bits(double a, double b) {
  return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

inline bool same_step(const bounce::core::engine::BallCollisionStep& a,
                      const bounce::core::engine::BallCollisionStep& b) {
  return a.found == b.found && a.accepted == b.accepted && same_bits(a.t, b.t) &&
         same_bits(a.x, b.x) && same_bits(a.y, b.y) && same_bits(a.impact_speed, b.impact_speed) &&
         a.segment_index == b.segment_index && same_bits(a.segment_s, b.segment_s) &&
         a.root_path == b.root_path;
}

inline bool same_event(const bounce::core::events::CollisionEvent& a,
                       const bounce::core::events::CollisionEvent& b) {
  return same_bits(a.t, b.t) && a.ball_id == b.ball_id && same_bits(a.s, b.s) &&
         same_bits(a.impact_speed, b.impact_speed) && same_bits(a.normal_x, b.normal_x) &&
         same_bits(a.normal_y, b.normal_y) && same_bits(a.vx, b.vx) && a.seq == b.seq &&
         a.schema_version == b.schema_version;
}

// The frozen engine's search, as a CollisionSearchFn.
inline bounce::core::engine::BallCollisionStep engine_search(
    const bounce::core::curve::CompiledPiecewiseBezier& curve,
    const bounce::core::engine::BallisticInit& init, double x_min, double x_max, int depart_segment,
    double depart_s) {
  return bounce::core::engine::step_ball_next_collision_bezier(curve, init, x_min, x_max,
                                                               depart_segment, depart_s);
}

// A bowl like the default line's, rim at `rim_y`, n balls on the default ball line.
inline LiveSetup make_bowl(int n_balls, double rim_y, double gravity = 11.0) {
  auto setup = make_default_live_setup();
  setup.curve.segments[0].control[0] = {-6.0, rim_y};
  setup.curve.segments[1].control[2] = {6.0, rim_y};
  setup.gravity = gravity;
  setup.line_count = n_balls;
  regenerate_line_balls(setup);
  sync_shared_controls(setup);
  recompute_domain(setup);
  return setup;
}

// A random piecewise curve over [x0, x1] with 1–4 quadratic or cubic segments, shared
// junctions; x is monotone when `monotone`, otherwise controls wander.
inline bounce::core::curve::CompiledPiecewiseBezier random_curve(std::mt19937_64& rng,
                                                                 bool allow_cubic, bool monotone) {
  using bounce::core::curve::BezierKind;
  using bounce::core::curve::CompiledBezierSegment;
  std::uniform_int_distribution<int> nseg_d(1, 4);
  std::uniform_real_distribution<double> y_d(-0.5, 7.0);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  const int nseg = nseg_d(rng);
  const double x0 = -6.0 - 2.0 * u(rng);
  const double x1 = 6.0 + 2.0 * u(rng);
  bounce::core::curve::CompiledPiecewiseBezier curve;
  bounce::core::curve::Vec2 start{x0, y_d(rng)};
  for (int i = 0; i < nseg; ++i) {
    const double xa = x0 + (x1 - x0) * static_cast<double>(i) / nseg;
    const double xb = x0 + (x1 - x0) * static_cast<double>(i + 1) / nseg;
    CompiledBezierSegment seg{};
    const bool cubic = allow_cubic && u(rng) < 0.4;
    seg.kind = cubic ? BezierKind::Cubic : BezierKind::Quadratic;
    seg.control[0] = start;
    const int last = cubic ? 3 : 2;
    for (int c = 1; c <= last; ++c) {
      double x = xa + (xb - xa) * static_cast<double>(c) / last;
      if (!monotone && c < last) {
        x += (u(rng) - 0.5) * (xb - xa) * 1.6;
      }
      seg.control[static_cast<std::size_t>(c)] = {x, y_d(rng)};
    }
    seg.control[static_cast<std::size_t>(last)].x = xb;
    start = seg.control[static_cast<std::size_t>(last)];
    curve.segments.push_back(seg);
  }
  return curve;
}

// A random quadratic live setup (the plugin's own curve family) with n balls.
inline LiveSetup random_live_setup(std::mt19937_64& rng, int n_balls) {
  std::uniform_real_distribution<double> u(0.0, 1.0);
  LiveSetup setup = make_default_live_setup();
  setup.curve = random_curve(rng, /*allow_cubic=*/false, /*monotone=*/u(rng) < 0.7);
  setup.gravity = 4.0 + 20.0 * u(rng);
  setup.line_p0 = {-5.0 + 2.0 * u(rng), 7.5 + 2.0 * u(rng)};
  setup.line_p1 = {3.0 + 2.0 * u(rng), 7.5 + 2.0 * u(rng)};
  setup.line_count = n_balls;
  regenerate_line_balls(setup);
  // Some balls thrown sideways or up, so the vx != 0 search runs from the first drop.
  for (auto& b : setup.balls) {
    if (u(rng) < 0.5) {
      b.init.vx = (u(rng) - 0.5) * 6.0;
      b.init.vy = (u(rng) - 0.3) * 4.0;
    }
  }
  sync_shared_controls(setup);
  recompute_domain(setup);
  return setup;
}

// Every event of a run, advancing in blocks of `block_dur` seconds up to `seconds`.
inline std::vector<bounce::core::events::CollisionEvent> run_events(LivePlayback& pb,
                                                                    double seconds,
                                                                    double block_dur) {
  std::vector<bounce::core::events::CollisionEvent> all;
  double t = 0.0;
  while (t < seconds) {
    t += block_dur;
    pb.clear_diag_events();
    pb.advance_to(t);
    const auto evs = pb.diag_events();
    all.insert(all.end(), evs.begin(), evs.end());
  }
  return all;
}

// B2.3: one voice per key (D39), as a synth sees the stream. Every note-on finds its key
// silent, every note-off finds it sounding; `sounding` is left with the keys still on at the
// end. Returns false at the first breach, with `why` saying where.
inline bool keys_balanced(const std::vector<MidiEmit>& emits, std::map<int, int>* sounding_out,
                          std::string* why = nullptr) {
  std::map<int, int> on; // key → index of its note-on
  for (std::size_t i = 0; i < emits.size(); ++i) {
    const auto& e = emits[i];
    const int key = midi_key_index(e.channel, e.pitch);
    const bool is_on = on.count(key) != 0;
    if (e.kind == MidiEmitKind::NoteOn ? is_on : !is_on) {
      if (why != nullptr) {
        *why = std::string(e.kind == MidiEmitKind::NoteOn ? "note-on on a sounding key "
                                                         : "note-off on a silent key ") +
               std::to_string(e.pitch) + " at emit " + std::to_string(i) + " (ball " +
               std::to_string(e.ball_id) + ")";
      }
      return false;
    }
    if (e.kind == MidiEmitKind::NoteOn) {
      on[key] = static_cast<int>(i);
    } else {
      on.erase(key);
    }
  }
  if (sounding_out != nullptr) {
    *sounding_out = on;
  }
  return true;
}

// The same, and nothing left sounding at the end.
inline bool keys_balanced_and_silent(const std::vector<MidiEmit>& emits, std::string* why = nullptr) {
  std::map<int, int> left;
  if (!keys_balanced(emits, &left, why)) {
    return false;
  }
  if (!left.empty() && why != nullptr) {
    *why = std::to_string(left.size()) + " notes still sounding at the end";
  }
  return left.empty();
}

} // namespace bounce::plugin::test
