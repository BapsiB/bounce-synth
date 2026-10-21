// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Locked default CollisionEvent → MIDI map (C-003-T1 / decision 27).
// Header-only so headless smoke and the AudioProcessor share one formula.
//
// B1.1: allocation-free. The note state and the output live in fixed-capacity
// buffers sized for the worst block, so emit_midi_for_block() can run on the audio
// thread. Its output is the C-003-T1 emitter's, event for event; bounce-plugin-tests
// keeps that emitter as a reference and compares the two.

#include "bounce/events/collision_event.hpp"
#include "pitch_map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

namespace bounce::plugin {

constexpr int kDefaultMidiChannel = 0; // JUCE ch 0 = MIDI channel 1
constexpr double kNoteGateSeconds = 0.10; // Note Off at t_on + 100 ms (unless cut by re-collide)

// Capacities (B1.1). Bounds, with at most 100 balls (kMaxLiveBalls) and at most
// kMaxCollisionsPerBlock collisions per block (LivePlayback's kMaxStepsPerAdvance):
// - a ball id has at most one note-off pending between blocks (a new hit cuts the old
//   note), so pending ≤ 100 carried + 256 new = 356;
// - one note slot per ball id: ≤ 100;
// - emits per block ≤ 100 carried offs + 2 × 256 (cut + on) + 256 same-block offs = 868.
constexpr int kMaxCollisionsPerBlock = 256;
constexpr int kMaxPendingNoteOffs = 512;
constexpr int kMaxNoteSlots = 128;
constexpr int kMaxMidiEmitsPerBlock = 1024;

inline int default_map_velocity(double impact_speed) {
  const double scaled = std::round(impact_speed * 8.0);
  const int v = static_cast<int>(scaled);
  return std::clamp(v, 1, 127);
}

enum class MidiEmitKind { NoteOn, NoteOff };

struct MidiEmit {
  MidiEmitKind kind = MidiEmitKind::NoteOn;
  int pitch = 60;
  int velocity = 100; // Note On only; ignored for Note Off
  int channel = kDefaultMidiChannel;
  int sample_offset = 0;
  int ball_id = 0;
  double t = 0.0; // absolute sim time of the emit
};

struct PendingNoteOff {
  double t_off = 0.0;
  int pitch = 60;
  int channel = kDefaultMidiChannel;
  int ball_id = 0;
};

struct ActiveBallNote {
  bool active = false;
  int pitch = 60;
  int channel = kDefaultMidiChannel;
};

// One block's MIDI, in output order.
struct MidiEmitBuffer {
  std::array<MidiEmit, kMaxMidiEmitsPerBlock> items{};
  int count = 0;

  void clear() { count = 0; }
  bool push(const MidiEmit& e) {
    if (count >= kMaxMidiEmitsPerBlock) {
      return false;
    }
    items[static_cast<std::size_t>(count++)] = e;
    return true;
  }
  const MidiEmit* begin() const { return items.data(); }
  const MidiEmit* end() const { return items.data() + count; }
  int size() const { return count; }
};

// Notes sounding and note-offs scheduled across blocks, plus the per-block scratch the
// emitter needs (kept here so the audio thread's stack stays small).
struct MidiNoteState {
  struct Stamp {
    double t = 0.0;
    int tie = 0; // lower first: gate-off (0) before collision (1) at equal t
    int kind = 0; // 0 = pending gate off, 1 = collision
    int index = 0;
  };

  std::array<PendingNoteOff, kMaxPendingNoteOffs> pending{};
  int pending_count = 0;
  // Note slot per ball id (the C-003-T1 emitter indexed a vector by ball_id).
  std::array<ActiveBallNote, kMaxNoteSlots> slots{};
  std::array<int, kMaxNoteSlots> slot_ball_id{};
  int slot_count = 0;
  // Events not handled because a buffer above was full. Never expected (see the bounds
  // at the top); counted so a test can assert it stays 0.
  int overflow = 0;

  // Scratch for one call of emit_midi_for_block().
  std::array<Stamp, kMaxPendingNoteOffs + kMaxCollisionsPerBlock> stamps{};
  int stamp_count = 0;
  std::array<unsigned char, kMaxPendingNoteOffs> drop{};

  void reset() {
    pending_count = 0;
    slot_count = 0;
    overflow = 0;
  }

  ActiveBallNote* find_slot(int ball_id) {
    for (int i = 0; i < slot_count; ++i) {
      if (slot_ball_id[static_cast<std::size_t>(i)] == ball_id) {
        return &slots[static_cast<std::size_t>(i)];
      }
    }
    return nullptr;
  }

  ActiveBallNote* ensure_slot(int ball_id) {
    if (auto* s = find_slot(ball_id)) {
      return s;
    }
    if (slot_count >= kMaxNoteSlots) {
      return nullptr;
    }
    slot_ball_id[static_cast<std::size_t>(slot_count)] = ball_id;
    slots[static_cast<std::size_t>(slot_count)] = ActiveBallNote{};
    return &slots[static_cast<std::size_t>(slot_count++)];
  }
};

inline void reset_midi_note_state(MidiNoteState& state) { state.reset(); }

// Sample-accurate collision→MIDI for one audio block.
// Rule (SPEC §3): Note On at event time; Note Off at t_on + 0.10 s, or earlier if
// the same ball_id collides again (cut prior note at the new collision sample).
// No allocation, no locks, no exceptions.
// B1.4: the general form. `origin_t` is the time of the block's sample 0; the block takes
// the collisions and gate-offs with times in [block_start_t, block_end_t] (the window), each
// at the sample nearest its time (round((t − origin_t) × rate), kept inside the block).
// RtEngine passes the window [origin − ½ sample, origin + n − ½ sample], so every event goes
// to the block holding its nearest sample whatever the block sizes: the same MIDI however
// the host cuts its blocks. emit_midi_for_block() is the C-003-T1 form (window = block).
// B2.2: each note-on's pitch is map_pitch(pitch, collision) (pitch_map.hpp); the default,
// kClassicPitchMap, is the C-003-T1 rule. A note's off always carries the pitch its on had.
inline void emit_midi_for_span(double origin_t, double block_start_t, double block_end_t,
                               int n_samples, double sample_rate,
                               std::span<const bounce::core::events::CollisionEvent> collisions,
                               MidiNoteState& st, MidiEmitBuffer& out,
                               const PitchMap& pitch_map = kClassicPitchMap) {
  out.clear();
  if (sample_rate <= 0.0 || n_samples <= 0) {
    return;
  }

  auto sample_of = [&](double t) -> int {
    const double raw = std::round((t - origin_t) * sample_rate);
    int s = static_cast<int>(raw);
    if (s < 0) {
      s = 0;
    }
    if (s >= n_samples) {
      s = n_samples - 1;
    }
    return s;
  };

  auto emit = [&](const MidiEmit& e) {
    if (!out.push(e)) {
      ++st.overflow;
    }
  };

  // Gate-offs due and collisions inside the block, in time order.
  st.stamp_count = 0;
  auto add_stamp = [&](double t, int kind, int index) {
    if (st.stamp_count >= static_cast<int>(st.stamps.size())) {
      ++st.overflow;
      return;
    }
    st.stamps[static_cast<std::size_t>(st.stamp_count++)] =
        MidiNoteState::Stamp{t, kind, kind, index};
  };
  for (int i = 0; i < st.pending_count; ++i) {
    const double t = st.pending[static_cast<std::size_t>(i)].t_off;
    if (t + 1e-15 >= block_start_t && t <= block_end_t + 1e-15) {
      add_stamp(t, 0, i);
    }
  }
  for (std::size_t i = 0; i < collisions.size(); ++i) {
    const double t = collisions[i].t;
    if (t + 1e-15 >= block_start_t && t <= block_end_t + 1e-15) {
      add_stamp(t, 1, static_cast<int>(i));
    }
  }
  // (t, tie, index) is unique per stamp, so any correct sort gives the C-003-T1 order.
  // Insertion sort: no allocation, and a handful of stamps per block in practice.
  auto stamp_less = [](const MidiNoteState::Stamp& a, const MidiNoteState::Stamp& b) {
    if (a.t != b.t) {
      return a.t < b.t;
    }
    if (a.tie != b.tie) {
      return a.tie < b.tie;
    }
    return a.index < b.index;
  };
  for (int i = 1; i < st.stamp_count; ++i) {
    const auto key = st.stamps[static_cast<std::size_t>(i)];
    int j = i - 1;
    while (j >= 0 && stamp_less(key, st.stamps[static_cast<std::size_t>(j)])) {
      st.stamps[static_cast<std::size_t>(j + 1)] = st.stamps[static_cast<std::size_t>(j)];
      --j;
    }
    st.stamps[static_cast<std::size_t>(j + 1)] = key;
  }

  for (int i = 0; i < st.pending_count; ++i) {
    st.drop[static_cast<std::size_t>(i)] = 0;
  }

  for (int si = 0; si < st.stamp_count; ++si) {
    const auto stamp = st.stamps[static_cast<std::size_t>(si)];
    if (stamp.kind == 0) {
      if (st.drop[static_cast<std::size_t>(stamp.index)]) {
        continue;
      }
      const auto p = st.pending[static_cast<std::size_t>(stamp.index)];
      MidiEmit e{};
      e.kind = MidiEmitKind::NoteOff;
      e.pitch = p.pitch;
      e.channel = p.channel;
      e.sample_offset = sample_of(p.t_off);
      e.ball_id = p.ball_id;
      e.t = p.t_off;
      emit(e);
      if (auto* slot = st.find_slot(p.ball_id)) {
        if (slot->active && slot->pitch == p.pitch) {
          slot->active = false;
        }
      }
      st.drop[static_cast<std::size_t>(stamp.index)] = 1;
      continue;
    }

    const auto& ev = collisions[static_cast<std::size_t>(stamp.index)];
    // Room for a cut, a note-on and its scheduled off; otherwise skip the hit whole
    // (never reached with the bounds above).
    if (out.count + 2 > kMaxMidiEmitsPerBlock || st.pending_count >= kMaxPendingNoteOffs) {
      ++st.overflow;
      continue;
    }
    ActiveBallNote* slot = st.ensure_slot(ev.ball_id);
    if (slot == nullptr) {
      ++st.overflow;
      continue;
    }
    const int sample = sample_of(ev.t);

    if (slot->active) {
      MidiEmit cut{};
      cut.kind = MidiEmitKind::NoteOff;
      cut.pitch = slot->pitch;
      cut.channel = slot->channel;
      cut.sample_offset = sample;
      cut.ball_id = ev.ball_id;
      cut.t = ev.t;
      emit(cut);
      for (int pi = 0; pi < st.pending_count; ++pi) {
        if (st.pending[static_cast<std::size_t>(pi)].ball_id == ev.ball_id) {
          st.drop[static_cast<std::size_t>(pi)] = 1;
        }
      }
    }

    const int pitch = map_pitch(pitch_map, ev);
    const int vel = default_map_velocity(ev.impact_speed);
    MidiEmit on{};
    on.kind = MidiEmitKind::NoteOn;
    on.pitch = pitch;
    on.velocity = vel;
    on.channel = kDefaultMidiChannel;
    on.sample_offset = sample;
    on.ball_id = ev.ball_id;
    on.t = ev.t;
    emit(on);

    slot->active = true;
    slot->pitch = pitch;
    slot->channel = kDefaultMidiChannel;

    // Schedule gate off (may land in a later block).
    PendingNoteOff off{};
    off.t_off = ev.t + kNoteGateSeconds;
    off.pitch = pitch;
    off.channel = kDefaultMidiChannel;
    off.ball_id = ev.ball_id;
    st.pending[static_cast<std::size_t>(st.pending_count)] = off;
    st.drop[static_cast<std::size_t>(st.pending_count)] = 0;
    ++st.pending_count;
  }

  // Second pass: gate-offs scheduled during this block that land still in-block
  // (and were not cut). Chronological order vs already-emitted ons is preserved
  // because gate is always t_on+0.10 > t_on.
  for (int i = 0; i < st.pending_count; ++i) {
    if (st.drop[static_cast<std::size_t>(i)]) {
      continue;
    }
    const auto p = st.pending[static_cast<std::size_t>(i)];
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
      st.drop[static_cast<std::size_t>(i)] = 1;
      continue;
    }
    MidiEmit e{};
    e.kind = MidiEmitKind::NoteOff;
    e.pitch = p.pitch;
    e.channel = p.channel;
    e.sample_offset = sample_of(p.t_off);
    e.ball_id = p.ball_id;
    e.t = p.t_off;
    emit(e);
    if (auto* slot = st.find_slot(p.ball_id)) {
      if (slot->active && slot->pitch == p.pitch) {
        slot->active = false;
      }
    }
    st.drop[static_cast<std::size_t>(i)] = 1;
  }

  // Keep the offs still pending, in order.
  int kept = 0;
  for (int i = 0; i < st.pending_count; ++i) {
    if (st.drop[static_cast<std::size_t>(i)]) {
      continue;
    }
    st.pending[static_cast<std::size_t>(kept++)] = st.pending[static_cast<std::size_t>(i)];
  }
  st.pending_count = kept;

  // Stable sort (insertion sort: stable, allocation-free) by sample, offs first, ball.
  auto emit_less = [](const MidiEmit& a, const MidiEmit& b) {
    if (a.sample_offset != b.sample_offset) {
      return a.sample_offset < b.sample_offset;
    }
    // NoteOff before NoteOn at same sample when cutting.
    if (a.kind != b.kind) {
      return a.kind == MidiEmitKind::NoteOff;
    }
    return a.ball_id < b.ball_id;
  };
  for (int i = 1; i < out.count; ++i) {
    const auto key = out.items[static_cast<std::size_t>(i)];
    int j = i - 1;
    while (j >= 0 && emit_less(key, out.items[static_cast<std::size_t>(j)])) {
      out.items[static_cast<std::size_t>(j + 1)] = out.items[static_cast<std::size_t>(j)];
      --j;
    }
    out.items[static_cast<std::size_t>(j + 1)] = key;
  }
}

// The C-003-T1 form: the block's end is its start plus n_samples / sample_rate.
inline void emit_midi_for_block(double block_start_t, int n_samples, double sample_rate,
                                std::span<const bounce::core::events::CollisionEvent> collisions,
                                MidiNoteState& st, MidiEmitBuffer& out,
                                const PitchMap& pitch_map = kClassicPitchMap) {
  const double block_end_t =
      sample_rate > 0.0 ? block_start_t + static_cast<double>(n_samples) / sample_rate
                        : block_start_t;
  emit_midi_for_span(block_start_t, block_start_t, block_end_t, n_samples, sample_rate,
                     collisions, st, out, pitch_map);
}

// The host's MIDI buffer (B1.1). JUCE 8.0.4's VST3, AU and AUv3 wrappers reserve 2048 bytes
// for the plugin's MIDI before playback, and juce::MidiBuffer stores a 3-byte message in 9
// bytes (int32 sample position, uint16 size, data). Past 227 events in one block,
// MidiBuffer::addEvent would grow the host's buffer on the audio thread. A block needs
// more than 100 hits for that; when one comes, its note-offs are kept (no stuck notes)
// and its latest note-ons are dropped.
constexpr int kHostMidiReserveBytes = 2048;
constexpr int kHostMidiBytesPerEvent = 9;
constexpr int kMaxHostMidiEventsPerBlock = kHostMidiReserveBytes / kHostMidiBytesPerEvent;
static_assert(kMaxHostMidiEventsPerBlock == 227);

// Calls add(e) for the emits that fit in max_events, in output order: the note-offs first
// (as many as fit), then the note-ons while room is left. Returns how many were dropped.
// With count <= max_events, every emit is added in order.
template <class AddFn>
int for_each_emit_within(const MidiEmitBuffer& emits, int max_events, AddFn&& add) {
  if (emits.count <= max_events) {
    for (const auto& e : emits) {
      add(e);
    }
    return 0;
  }
  int n_off = 0;
  for (const auto& e : emits) {
    n_off += e.kind == MidiEmitKind::NoteOff ? 1 : 0;
  }
  const int offs_allowed = std::min(n_off, std::max(0, max_events));
  const int ons_allowed = std::max(0, max_events - offs_allowed);
  int offs = 0;
  int ons = 0;
  for (const auto& e : emits) {
    if (e.kind == MidiEmitKind::NoteOff) {
      if (offs < offs_allowed) {
        add(e);
        ++offs;
      }
    } else if (ons < ons_allowed) {
      add(e);
      ++ons;
    }
  }
  return emits.count - offs - ons;
}

} // namespace bounce::plugin
