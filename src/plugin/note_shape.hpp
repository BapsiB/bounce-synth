// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B2.3: how long a note lasts and how loud it is. Header-only, allocation-free: the
// emitter (collision_midi.hpp) runs it on the audio thread for every note-on.
//
// Length, three modes:
//   Fixed     — the note lasts `length_ms`.
//   Next hit  — the note lasts until the same ball's next hit (legato: its off and the next
//               note's on fall on one sample, the off first).
//   Air time  — the note lasts `air_percent` % of the time until the same ball's next hit.
// The time of a ball's next hit is known when it hits (the physics is solved one contact
// ahead), so the off is scheduled at the note-on, whatever the blocks. A ball with no next
// hit known (it has left the line, come to rest, or a block held more contacts than one
// advance solves) plays the Fixed length in every mode, so no note waits forever.
// Every note lasts at least kMinNoteSeconds (a note-off on its note-on's sample would be
// a note of length zero, which some synths drop).
// A ball is one voice and a key is one voice (D39, collision_midi.hpp): a note may end
// earlier than its length when its ball hits again, or another ball hits the same key.
//
// Velocity, from the hit's impact speed (world units per second):
//   x = 8 × speed                (the C-003-T1 scale: speed 15.875 gave 127)
//   u = clamp(x / 127, 0, 1)
//   curve 0:   v = min + x × ((max − min) / 127)      (linear; past u = 1 clamped below)
//   curve c:   v = min + (max − min) × u^(4^−c)       (c > 0: loud sooner, c < 0: later)
//   velocity = round(v), clamped between min and max, and into 1 … 127.
// min > max is allowed: harder hits then play softer.
// Each ball then has its own loudest velocity, `cap` (BallMotion::velocity_max): the rule's
// 1 … 127 is brought down to 1 … cap, v' = round(1 + (v − 1) × (cap − 1) / 126), so its hits
// still grow louder with speed, only up to the cap (ball_velocity()).
//
// Repeats. In a corner a ball strikes both sides a few milliseconds apart, on one key: heard as
// a glitch, not as two notes. A ball back on the key of its own note within `repeat_ms` of
// that note's start plays no new one: the note goes on (collision_midi.hpp). It is the same
// for every setup, and neither saved nor a parameter.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>

namespace bounce::plugin {

enum class LengthMode : std::uint8_t { Fixed, NextHit, AirTime };

inline constexpr int kLengthModeCount = 3;

// Saved names (setup JSON "notes.length") and the host parameter's choice labels.
struct LengthModeInfo {
  LengthMode mode;
  std::string_view name;
  std::string_view label;
};

inline constexpr std::array<LengthModeInfo, kLengthModeCount> kLengthModes{{
    {LengthMode::Fixed, "fixed", "Fixed"},
    {LengthMode::NextHit, "next_hit", "Until next hit"},
    {LengthMode::AirTime, "air_time", "Air time"},
}};

// Ranges and defaults (also the host parameters' and the saved setup's).
inline constexpr double kNoteGateSeconds = 0.10; // the default Fixed length (C-003-T1)
inline constexpr double kMinNoteSeconds = 0.005;
inline constexpr double kRepeatMs = 30.0; // past it a repeat is heard as a note of its own
inline constexpr double kMinLengthMs = 5.0;
inline constexpr double kMaxLengthMs = 4000.0;
inline constexpr double kDefaultLengthMs = 100.0;
inline constexpr double kMinAirPercent = 5.0;
inline constexpr double kMaxAirPercent = 100.0;
inline constexpr double kDefaultAirPercent = 50.0;
inline constexpr int kMinVelocityParam = 1;
inline constexpr int kDefaultVelocityMin = 1;
inline constexpr int kDefaultVelocityMax = 127;
inline constexpr double kMinVelocityCurve = -1.0;
inline constexpr double kMaxVelocityCurve = 1.0;

struct NoteShape {
  LengthMode length = LengthMode::Fixed;
  double length_ms = kDefaultLengthMs;   // Fixed, and the fallback of the other modes
  double air_percent = kDefaultAirPercent; // Air time
  int velocity_min = kDefaultVelocityMin;  // 1 … 127 (0 only in kClassicNoteShape)
  int velocity_max = kDefaultVelocityMax;  // 1 … 127
  double velocity_curve = 0.0;             // −1 … +1, 0 linear
  double repeat_ms = kRepeatMs;            // 0 only in kClassicNoteShape

  bool operator==(const NoteShape&) const = default;
};

// The C-003-T1 rule exactly: 100 ms, velocity clamp(round(8 × speed), 1, 127). The
// emitter's default argument, so the reference comparisons of B1.1 stand. Setups use
// NoteShape{} (velocity from 1, not 0: at most one step apart).
inline constexpr NoteShape kClassicNoteShape{LengthMode::Fixed, kDefaultLengthMs,
                                             kDefaultAirPercent, 0, 127, 0.0, 0.0};

inline std::string_view length_mode_name(LengthMode m) {
  return kLengthModes[static_cast<std::size_t>(m)].name;
}

inline bool length_mode_from_name(std::string_view name, LengthMode& out) {
  for (const auto& m : kLengthModes) {
    if (m.name == name) {
      out = m.mode;
      return true;
    }
  }
  return false;
}

inline double clamp_finite(double v, double lo, double hi, double fallback) {
  return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

// Every field moved into its range (what the setup reader, the parameters and the audio
// thread rely on). velocity_min may stay 0 (kClassicNoteShape).
inline NoteShape sanitized(NoteShape s) {
  if (static_cast<int>(s.length) < 0 || static_cast<int>(s.length) >= kLengthModeCount) {
    s.length = LengthMode::Fixed;
  }
  s.length_ms = clamp_finite(s.length_ms, kMinLengthMs, kMaxLengthMs, kDefaultLengthMs);
  s.air_percent = clamp_finite(s.air_percent, kMinAirPercent, kMaxAirPercent, kDefaultAirPercent);
  s.velocity_min = std::clamp(s.velocity_min, 0, 127);
  s.velocity_max = std::clamp(s.velocity_max, kMinVelocityParam, 127);
  s.velocity_curve = clamp_finite(s.velocity_curve, kMinVelocityCurve, kMaxVelocityCurve, 0.0);
  s.repeat_ms = clamp_finite(s.repeat_ms, 0.0, kRepeatMs, kRepeatMs);
  return s;
}

// The note-on velocity of a hit at `impact_speed` (see the rule at the top).
inline int shape_velocity(const NoteShape& s, double impact_speed) {
  const double x = std::isfinite(impact_speed) ? std::max(0.0, impact_speed) * 8.0 : 0.0;
  const double lo = static_cast<double>(s.velocity_min);
  const double hi = static_cast<double>(s.velocity_max);
  double v = 0.0;
  if (s.velocity_curve == 0.0) {
    v = lo + x * ((hi - lo) / 127.0);
  } else {
    const double u = std::min(x / 127.0, 1.0);
    const double e = std::pow(4.0, -s.velocity_curve);
    v = lo + (hi - lo) * std::pow(u, e);
  }
  int out = static_cast<int>(std::round(std::min(v, 1000.0)));
  out = std::clamp(out, std::min(s.velocity_min, s.velocity_max),
                   std::max(s.velocity_min, s.velocity_max));
  return std::clamp(out, 1, 127);
}

// A velocity of the rule (1 … 127) brought into 1 … cap (see the rule at the top).
inline int ball_velocity(int velocity, int cap) {
  cap = std::clamp(cap, kMinVelocityParam, 127);
  if (cap == 127) {
    return velocity;
  }
  const double v = 1.0 + (std::clamp(velocity, 1, 127) - 1.0) * (cap - 1.0) / 126.0;
  return std::clamp(static_cast<int>(std::round(v)), 1, cap);
}

// How long the note of a hit at t_on lasts, in seconds. `next_hit_t`: the time of the
// same ball's next hit, or +infinity when none is known.
inline double shape_length(const NoteShape& s, double t_on, double next_hit_t) {
  const double fixed = s.length_ms / 1000.0;
  double len = fixed;
  const bool known = std::isfinite(next_hit_t) && next_hit_t > t_on;
  if (known && s.length == LengthMode::NextHit) {
    len = next_hit_t - t_on;
  } else if (known && s.length == LengthMode::AirTime) {
    len = (next_hit_t - t_on) * (s.air_percent / 100.0);
  }
  return std::max(len, kMinNoteSeconds);
}

// The note-off time of a hit at t_on. In Next hit mode the off is the next hit's time
// itself (not t_on + length, which may differ by an ulp), so the two fall on one sample.
inline double shape_off_time(const NoteShape& s, double t_on, double next_hit_t) {
  if (s.length == LengthMode::NextHit && std::isfinite(next_hit_t) &&
      next_hit_t - t_on >= kMinNoteSeconds) {
    return next_hit_t;
  }
  return t_on + shape_length(s, t_on, next_hit_t);
}

inline constexpr double kNoNextHit = std::numeric_limits<double>::infinity();

// Where a ball's next hit lands and how hard. Worked out only for a next hit close enough to
// be a repeat (LivePlayback::diag_next_strikes).
struct NextStrike {
  double s = 0.0; // the contact's x, as CollisionEvent::s
  double impact_speed = -1.0;
  bool known() const { return impact_speed >= 0.0; }
};

} // namespace bounce::plugin
