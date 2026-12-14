// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B2.6: Tempo lock and output quantize (D36). Header-only, allocation-free: the audio thread
// (rt_engine.cpp) runs all of it.
//
// Tempo lock. The reference fall is a drop from rest from the ball line, at the centre
// (x = 0), to the line below it (tempo_lock_reference() in live_playback.hpp measures its
// height H). With the lock on:
//   - gravity is g = 2·H / T², T = fall_beats × 60 / kLockReferenceBpm: the reference fall
//     lasts `fall_beats` beats at 120 BPM;
//   - the physics clock runs at s = BPM / kLockReferenceBpm physics seconds per second.
// Physics time is then half-beats whatever the tempo, so the whole pattern stays the same
// in beats at any tempo, a tempo change included (a ball in flight keeps its arc; only the
// clock under it speeds up or slows down). The Gravity parameter is not used while locked.
// A fall that cannot be measured (no line under the ball line at the centre) leaves the
// lock inactive, with the reason shown, and the physics free.
//
// Output quantize (delay-only). Each hit is moved to the first grid line at or after it, on
// the host's beat grid (quarter notes from its song position, as the host reports it at
// the start; from the start itself without a host position). Swing moves every second grid
// line of a pair later: at `swing` % of the pair (50 % straight, 75 % at most). A note is
// never earlier than its hit and at most one grid gap later. The note's length is measured
// between quantized times (its next hit quantized too), so Next hit stays legato. A ball
// sounds at most once per grid line: its later hits that land on the same line are merged
// into the first (they send nothing; the note then lasts to the hit after them).
//
// Tempo comes from the host when it gives one, else from the Tempo parameter (D36, the
// user: "A Tempo parameter").

#include "bounce/events/collision_event.hpp"
#include "note_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace bounce::plugin {

inline constexpr double kLockReferenceBpm = 120.0;
inline constexpr double kMinTempoBpm = 20.0;
inline constexpr double kMaxTempoBpm = 300.0;
inline constexpr double kDefaultTempoBpm = 120.0;
inline constexpr double kMinSwingPercent = 50.0;
inline constexpr double kMaxSwingPercent = 75.0;
inline constexpr double kDefaultSwingPercent = 50.0;

// "Fall": how many beats the reference fall lasts (the host parameter's choices, in order).
struct FallChoice {
  double beats;
  std::string_view label;
};
inline constexpr std::array<FallChoice, 5> kFallChoices{{
    {0.25, "1/4 beat"},
    {0.5, "1/2 beat"},
    {1.0, "1 beat"},
    {2.0, "2 beats"},
    {4.0, "4 beats"},
}};
inline constexpr int kDefaultFallIndex = 3; // 2 beats: g ≈ 13 at 120 BPM for the default drop

inline int fall_index(double beats) {
  for (std::size_t i = 0; i < kFallChoices.size(); ++i) {
    if (kFallChoices[i].beats == beats) {
      return static_cast<int>(i);
    }
  }
  return -1;
}
inline double fall_beats_from_index(int index) {
  if (index < 0 || index >= static_cast<int>(kFallChoices.size())) {
    index = kDefaultFallIndex;
  }
  return kFallChoices[static_cast<std::size_t>(index)].beats;
}

// "Quantize": the grid (saved names and the host parameter's labels, in order).
struct GridChoice {
  double step_beats; // 0: off
  std::string_view name;
  std::string_view label;
};
inline constexpr std::array<GridChoice, 8> kGridChoices{{
    {0.0, "off", "Off"},
    {1.0, "1/4", "1/4"},
    {0.5, "1/8", "1/8"},
    {0.25, "1/16", "1/16"},
    {0.125, "1/32", "1/32"},
    {2.0 / 3.0, "1/4t", "1/4 T"},
    {1.0 / 3.0, "1/8t", "1/8 T"},
    {1.0 / 6.0, "1/16t", "1/16 T"},
}};

inline bool grid_from_name(std::string_view name, int& index) {
  for (std::size_t i = 0; i < kGridChoices.size(); ++i) {
    if (kGridChoices[i].name == name) {
      index = static_cast<int>(i);
      return true;
    }
  }
  return false;
}
inline double grid_step_beats(int index) {
  if (index <= 0 || index >= static_cast<int>(kGridChoices.size())) {
    return 0.0;
  }
  return kGridChoices[static_cast<std::size_t>(index)].step_beats;
}

// The tempo settings: host parameters, saved with the setup (version 6, "tempo").
struct TempoSettings {
  bool lock = false;
  double fall_beats = kFallChoices[kDefaultFallIndex].beats; // one of kFallChoices
  double bpm = kDefaultTempoBpm; // used only when the host gives no tempo
  int quantize = 0;              // index into kGridChoices (0: off)
  double swing = kDefaultSwingPercent;

  bool operator==(const TempoSettings&) const = default;
};

inline TempoSettings sanitized(TempoSettings t) {
  if (fall_index(t.fall_beats) < 0) {
    t.fall_beats = kFallChoices[kDefaultFallIndex].beats;
  }
  t.bpm = std::isfinite(t.bpm) ? std::clamp(t.bpm, kMinTempoBpm, kMaxTempoBpm) : kDefaultTempoBpm;
  if (t.quantize < 0 || t.quantize >= static_cast<int>(kGridChoices.size())) {
    t.quantize = 0;
  }
  t.swing = std::isfinite(t.swing) ? std::clamp(t.swing, kMinSwingPercent, kMaxSwingPercent)
                                   : kDefaultSwingPercent;
  return t;
}

// Why the lock cannot measure its reference fall (tempo_lock_reference()).
enum class LockProblem : std::uint8_t {
  None,
  NoLineBelow, // the line does not pass under the ball line at the centre
};

struct LockReference {
  double height = 0.0; // H, world units (> 0 when problem == None)
  LockProblem problem = LockProblem::NoLineBelow;
  bool ok() const { return problem == LockProblem::None; }
};

// The locked gravity for a reference fall of `height` lasting `fall_beats` beats at
// kLockReferenceBpm (physics seconds).
inline double lock_gravity(double height, double fall_beats) {
  const double t = fall_beats * (60.0 / kLockReferenceBpm);
  return 2.0 * height / (t * t);
}

// Physics seconds per second while locked at `bpm`.
inline double lock_time_scale(double bpm) { return bpm / kLockReferenceBpm; }

inline double beats_per_physics_second(bool locked, double bpm) {
  return (locked ? kLockReferenceBpm : bpm) / 60.0;
}

// Physics time ↔ the host's beats (quarter notes): ppq = ppq0 + (t − t0) × beats_per_t.
// Moved on (rebase) when beats_per_t changes, so it stays continuous.
struct BeatClock {
  double t0 = 0.0;
  double ppq0 = 0.0;
  double beats_per_t = 2.0;

  double ppq_at(double t) const { return ppq0 + (t - t0) * beats_per_t; }
  double t_at(double ppq) const { return t0 + (ppq - ppq0) / beats_per_t; }
  void rebase(double t_now, double new_beats_per_t) {
    ppq0 = ppq_at(t_now);
    t0 = t_now;
    beats_per_t = new_beats_per_t;
  }
};

// A hit this close after a grid line (in beats) counts as on it: rounding never pushes
// a note a whole step late. 1e-9 beats is 3 ns at 20 BPM, far below a sample.
inline constexpr double kGridSlackBeats = 1e-9;

// The first grid line at or after `ppq` (beats), with swing. `step` > 0.
inline double next_grid_line(double ppq, double step, double swing_percent) {
  const double pair = 2.0 * step;
  const double p = ppq - kGridSlackBeats;
  const double base = std::floor(p / pair) * pair;
  if (base >= p) {
    return base;
  }
  const double mid = base + pair * (swing_percent / 100.0);
  if (mid >= p) {
    return mid;
  }
  return base + pair;
}

// The quantized time of a hit at physics time t: never earlier than t.
inline double quantize_time(const BeatClock& clock, double t, double step, double swing_percent) {
  if (!(step > 0.0) || !std::isfinite(t)) {
    return t;
  }
  const double g = next_grid_line(clock.ppq_at(t), step, swing_percent);
  return std::max(t, clock.t_at(g));
}

// Hits waiting for their grid line (fixed capacity; RtEngine owns one per program).
//
// Bound: at most one entry per ball per grid line (the merge rule), and the entries span
// at most one grid gap ahead of the clock, so 100 balls keep a few hundred entries at most.
inline constexpr int kQuantizeQueueCapacity = 1024;

struct QuantizeQueue {
  struct Entry {
    bounce::core::events::CollisionEvent ev{}; // ev.t: the quantized time
    double raw_next = 0.0; // the raw time of the ball's next hit (+inf: unknown)
    NextStrike strike{};   // where that hit lands, when it is close
  };
  std::array<Entry, kQuantizeQueueCapacity> items{};
  int head = 0;
  int count = 0;
  double last_q = -std::numeric_limits<double>::infinity();
  int dropped = 0; // entries refused because the queue was full (never expected)

  void clear() {
    head = 0;
    count = 0;
    last_q = -std::numeric_limits<double>::infinity();
  }
  bool empty() const { return count == 0; }

  Entry& at(int i) { return items[static_cast<std::size_t>((head + i) % kQuantizeQueueCapacity)]; }

  // Queues a hit at quantized time `q` (kept in order: never before an earlier entry). A
  // hit of a ball already waiting on the same time merges into it.
  void push(const bounce::core::events::CollisionEvent& ev, double q, double raw_next,
            const NextStrike& strike) {
    q = std::max(q, last_q);
    for (int i = count - 1; i >= 0; --i) {
      Entry& e = at(i);
      if (e.ev.t != q) {
        break;
      }
      if (e.ev.ball_id == ev.ball_id) {
        e.raw_next = raw_next;
        e.strike = strike;
        return;
      }
    }
    if (count >= kQuantizeQueueCapacity) {
      ++dropped;
      return;
    }
    Entry& e = at(count++);
    e.ev = ev;
    e.ev.t = q;
    e.raw_next = raw_next;
    e.strike = strike;
    last_q = q;
  }

  // Takes the entries due by `t_limit`, in order, at most out.size(). An entry earlier than
  // `t_floor` (left over from a block that had more than out.size() due) is sent at
  // t_floor. Returns how many were taken.
  int pop_due(double t_limit, double t_floor,
              std::span<bounce::core::events::CollisionEvent> out_ev,
              std::span<double> out_raw_next, std::span<NextStrike> out_strike) {
    const int cap = static_cast<int>(
        std::min({out_ev.size(), out_raw_next.size(), out_strike.size()}));
    int n = 0;
    while (count > 0 && n < cap) {
      const Entry& e = at(0);
      if (e.ev.t > t_limit) {
        break;
      }
      out_ev[static_cast<std::size_t>(n)] = e.ev;
      out_ev[static_cast<std::size_t>(n)].t = std::max(e.ev.t, t_floor);
      out_raw_next[static_cast<std::size_t>(n)] = e.raw_next;
      out_strike[static_cast<std::size_t>(n)] = e.strike;
      ++n;
      head = (head + 1) % kQuantizeQueueCapacity;
      --count;
    }
    return n;
  }
};

} // namespace bounce::plugin
