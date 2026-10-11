// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Reference for the B1.1 emitter: the C-003-T1 collision→MIDI emitter exactly as shipped
// in OUT_129 (src/plugin/collision_midi.hpp at commit 1fbd762), vectors and all. The
// allocation-free emitter in src/plugin/collision_midi.hpp must produce the same MIDI,
// event for event; test_midi_emit.cpp compares the two. Do not edit this copy.

#include "collision_midi.hpp" // MidiEmit, PendingNoteOff, ActiveBallNote, map, constants

#include <algorithm>
#include <cmath>
#include <vector>

namespace bounce::plugin::reference {

inline void emit_midi_for_block(double block_start_t, int n_samples, double sample_rate,
                                const std::vector<bounce::core::events::CollisionEvent>& collisions,
                                std::vector<PendingNoteOff>& pending_offs,
                                std::vector<ActiveBallNote>& active_by_ball,
                                std::vector<MidiEmit>& out) {
  out.clear();
  if (sample_rate <= 0.0 || n_samples <= 0) {
    return;
  }
  const double block_end_t = block_start_t + static_cast<double>(n_samples) / sample_rate;

  auto sample_of = [&](double t) -> int {
    const double raw = std::round((t - block_start_t) * sample_rate);
    int s = static_cast<int>(raw);
    if (s < 0) {
      s = 0;
    }
    if (s >= n_samples) {
      s = n_samples - 1;
    }
    return s;
  };

  auto ensure_active_slot = [&](int ball_id) {
    if (ball_id < 0) {
      return;
    }
    if (static_cast<int>(active_by_ball.size()) <= ball_id) {
      active_by_ball.resize(static_cast<std::size_t>(ball_id) + 1);
    }
  };

  struct Stamp {
    double t = 0.0;
    int tie = 0; // lower first: gate-off (0) before collision (1) at equal t
    int kind = 0; // 0 = pending gate off, 1 = collision
    int index = 0;
  };
  std::vector<Stamp> stamps;
  stamps.reserve(pending_offs.size() + collisions.size());

  for (std::size_t i = 0; i < pending_offs.size(); ++i) {
    const double t = pending_offs[i].t_off;
    if (t + 1e-15 >= block_start_t && t <= block_end_t + 1e-15) {
      stamps.push_back(Stamp{t, 0, 0, static_cast<int>(i)});
    }
  }
  for (std::size_t i = 0; i < collisions.size(); ++i) {
    const double t = collisions[i].t;
    if (t + 1e-15 >= block_start_t && t <= block_end_t + 1e-15) {
      stamps.push_back(Stamp{t, 1, 1, static_cast<int>(i)});
    }
  }
  std::sort(stamps.begin(), stamps.end(), [](const Stamp& a, const Stamp& b) {
    if (a.t != b.t) {
      return a.t < b.t;
    }
    if (a.tie != b.tie) {
      return a.tie < b.tie;
    }
    return a.index < b.index;
  });

  std::vector<char> drop_pending(pending_offs.size(), 0);

  for (const auto& st : stamps) {
    if (st.kind == 0) {
      if (drop_pending[static_cast<std::size_t>(st.index)]) {
        continue;
      }
      const auto& p = pending_offs[static_cast<std::size_t>(st.index)];
      MidiEmit e{};
      e.kind = MidiEmitKind::NoteOff;
      e.pitch = p.pitch;
      e.channel = p.channel;
      e.sample_offset = sample_of(p.t_off);
      e.ball_id = p.ball_id;
      e.t = p.t_off;
      out.push_back(e);
      ensure_active_slot(p.ball_id);
      if (p.ball_id >= 0 &&
          static_cast<std::size_t>(p.ball_id) < active_by_ball.size()) {
        auto& slot = active_by_ball[static_cast<std::size_t>(p.ball_id)];
        if (slot.active && slot.pitch == p.pitch) {
          slot.active = false;
        }
      }
      drop_pending[static_cast<std::size_t>(st.index)] = 1;
      continue;
    }

    const auto& ev = collisions[static_cast<std::size_t>(st.index)];
    ensure_active_slot(ev.ball_id);
    auto& slot = active_by_ball[static_cast<std::size_t>(ev.ball_id)];
    const int sample = sample_of(ev.t);

    if (slot.active) {
      MidiEmit cut{};
      cut.kind = MidiEmitKind::NoteOff;
      cut.pitch = slot.pitch;
      cut.channel = slot.channel;
      cut.sample_offset = sample;
      cut.ball_id = ev.ball_id;
      cut.t = ev.t;
      out.push_back(cut);
      for (std::size_t pi = 0; pi < pending_offs.size(); ++pi) {
        if (pending_offs[pi].ball_id == ev.ball_id) {
          drop_pending[pi] = 1;
        }
      }
    }

    const int pitch = default_map_pitch(ev.ball_id);
    const int vel = default_map_velocity(ev.impact_speed);
    MidiEmit on{};
    on.kind = MidiEmitKind::NoteOn;
    on.pitch = pitch;
    on.velocity = vel;
    on.channel = kDefaultMidiChannel;
    on.sample_offset = sample;
    on.ball_id = ev.ball_id;
    on.t = ev.t;
    out.push_back(on);

    slot.active = true;
    slot.pitch = pitch;
    slot.channel = kDefaultMidiChannel;

    // Schedule gate off (may land in a later block).
    PendingNoteOff off{};
    off.t_off = ev.t + kNoteGateSeconds;
    off.pitch = pitch;
    off.channel = kDefaultMidiChannel;
    off.ball_id = ev.ball_id;
    pending_offs.push_back(off);
    drop_pending.push_back(0);

    // If gate falls inside this same block, stamp it for later emission.
    if (off.t_off <= block_end_t + 1e-15) {
      // Insert remaining work: append and continue — stamps already sorted, so
      // handle same-block gate by immediate check after loop via pending scan.
      // Fall through: we keep it in pending_offs; a second pass below emits due offs.
    }
  }

  // Second pass: gate-offs scheduled during this block that land still in-block
  // (and were not cut). Chronological order vs already-emitted ons is preserved
  // because gate is always t_on+0.10 > t_on.
  for (std::size_t i = 0; i < pending_offs.size(); ++i) {
    if (drop_pending[i]) {
      continue;
    }
    const auto& p = pending_offs[i];
    if (p.t_off + 1e-15 < block_start_t || p.t_off > block_end_t + 1e-15) {
      continue;
    }
    // Skip if already emitted in first pass (original pending).
    bool already = false;
    for (const auto& e : out) {
      if (e.kind == MidiEmitKind::NoteOff && e.ball_id == p.ball_id && e.pitch == p.pitch &&
          std::abs(e.t - p.t_off) < 1e-12) {
        already = true;
        break;
      }
    }
    if (already) {
      drop_pending[i] = 1;
      continue;
    }
    MidiEmit e{};
    e.kind = MidiEmitKind::NoteOff;
    e.pitch = p.pitch;
    e.channel = p.channel;
    e.sample_offset = sample_of(p.t_off);
    e.ball_id = p.ball_id;
    e.t = p.t_off;
    out.push_back(e);
    ensure_active_slot(p.ball_id);
    if (p.ball_id >= 0 && static_cast<std::size_t>(p.ball_id) < active_by_ball.size()) {
      auto& slot = active_by_ball[static_cast<std::size_t>(p.ball_id)];
      if (slot.active && slot.pitch == p.pitch) {
        slot.active = false;
      }
    }
    drop_pending[i] = 1;
  }

  std::vector<PendingNoteOff> kept;
  kept.reserve(pending_offs.size());
  for (std::size_t i = 0; i < pending_offs.size(); ++i) {
    if (drop_pending[i]) {
      continue;
    }
    kept.push_back(pending_offs[i]);
  }
  pending_offs.swap(kept);

  std::stable_sort(out.begin(), out.end(), [](const MidiEmit& a, const MidiEmit& b) {
    if (a.sample_offset != b.sample_offset) {
      return a.sample_offset < b.sample_offset;
    }
    // NoteOff before NoteOn at same sample when cutting.
    if (a.kind != b.kind) {
      return a.kind == MidiEmitKind::NoteOff;
    }
    return a.ball_id < b.ball_id;
  });
}

} // namespace bounce::plugin::reference
