// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Locked default CollisionEvent → MIDI map (C-003-T1 / decision 27).
// Header-only so headless smoke and the AudioProcessor share one formula.
//
// B1.1: allocation-free. The note state and the output live in fixed-capacity
// buffers sized for the worst block, so emit_midi_for_block() can run on the audio
// thread. bounce-plugin-tests keeps the C-003-T1 emitter as a reference: with the C-003-T1
// note shape and no two balls on one key, the output is its own, event for event.
// B2.3: note length and velocity from the setup's NoteShape (note_shape.hpp), and one voice
// per key (D39).

#include "bounce/events/collision_event.hpp"
#include "note_shape.hpp"
#include "pitch_map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

namespace bounce::plugin {

constexpr int kDefaultMidiChannel = 0; // JUCE ch 0 = MIDI channel 1
// kNoteGateSeconds (the C-003-T1 gate, 100 ms) is in note_shape.hpp: the default Fixed length.

// Capacities (B1.1, B2.3). Bounds, with at most 100 balls (kMaxLiveBalls) and at most
// kMaxCollisionsPerBlock collisions per block (LivePlayback's kMaxStepsPerAdvance):
// - one voice per key (D39): at most 128 notes sounding per channel, 16 × 128 keys in all;
// - one note slot per ball id: ≤ 100;
// - emits per block ≤ 128 offs of notes sounding at its start + 3 × 256 (the ball's own
//   note ended, the key's note ended, the on) = 896 on one channel.
constexpr int kMaxCollisionsPerBlock = 256;
constexpr int kMaxNoteSlots = 128;
constexpr int kMidiChannels = 16;
constexpr int kMidiKeys = kMidiChannels * 128;
constexpr int kMaxMidiEmitsPerBlock = 1024;

// The C-003-T1 velocity (kClassicNoteShape's; note_shape.hpp has the general rule).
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

// The C-003-T1 emitter's carried state; only its copy in the tests (reference_emit_c003.hpp)
// still uses these two.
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

inline constexpr int midi_key_index(int channel, int pitch) {
  return std::clamp(channel, 0, kMidiChannels - 1) * 128 + std::clamp(pitch, 0, 127);
}

// B2.3: the notes sounding, one voice per key (D39), and which ball each sounds for.
struct MidiNoteState {
  struct KeyVoice {
    bool on = false;
    int ball_id = 0;   // the ball whose hit started it (the last one, after a retrigger)
    double t_on = 0.0; // its note-on's time
    double t_off = 0.0; // its scheduled note-off's time
  };

  std::array<KeyVoice, kMidiKeys> keys{};
  // The keys sounding (indices into `keys`, in no particular order).
  std::array<int, kMidiKeys> sounding{};
  int sounding_count = 0;
  // Per ball id: the key of the note it started, −1 for none (a ball is one voice).
  std::array<int, kMaxNoteSlots> slot_key{};
  std::array<int, kMaxNoteSlots> slot_ball_id{};
  int slot_count = 0;
  // Events not handled because a buffer above was full. Never expected (see the bounds
  // at the top); counted so a test can assert it stays 0.
  int overflow = 0;

  // Everything silent, without a note-off (RtEngine::end_notes sends them first).
  void reset() {
    for (int i = 0; i < sounding_count; ++i) {
      keys[static_cast<std::size_t>(sounding[static_cast<std::size_t>(i)])].on = false;
    }
    sounding_count = 0;
    slot_count = 0;
    overflow = 0;
  }

  int notes_sounding() const { return sounding_count; }

  int* find_slot(int ball_id) {
    for (int i = 0; i < slot_count; ++i) {
      if (slot_ball_id[static_cast<std::size_t>(i)] == ball_id) {
        return &slot_key[static_cast<std::size_t>(i)];
      }
    }
    return nullptr;
  }

  int* ensure_slot(int ball_id) {
    if (auto* s = find_slot(ball_id)) {
      return s;
    }
    if (slot_count >= kMaxNoteSlots) {
      return nullptr;
    }
    slot_ball_id[static_cast<std::size_t>(slot_count)] = ball_id;
    slot_key[static_cast<std::size_t>(slot_count)] = -1;
    return &slot_key[static_cast<std::size_t>(slot_count++)];
  }

  // Marks key `k` silent: off the sounding list, and its ball no longer holds it.
  void silence(int k) {
    auto& kv = keys[static_cast<std::size_t>(k)];
    kv.on = false;
    if (int* owned = find_slot(kv.ball_id); owned != nullptr && *owned == k) {
      *owned = -1;
    }
    for (int i = 0; i < sounding_count; ++i) {
      if (sounding[static_cast<std::size_t>(i)] == k) {
        sounding[static_cast<std::size_t>(i)] = sounding[static_cast<std::size_t>(--sounding_count)];
        break;
      }
    }
  }

  void sound(int k, int ball_id, double t_on, double t_off) {
    auto& kv = keys[static_cast<std::size_t>(k)];
    if (!kv.on) {
      sounding[static_cast<std::size_t>(sounding_count++)] = k; // ≤ kMidiKeys: one per key
    }
    kv = KeyVoice{true, ball_id, t_on, t_off};
  }
};

inline void reset_midi_note_state(MidiNoteState& state) { state.reset(); }

// Sample-accurate collision→MIDI for one audio block.
//
// Rules (B2.3; the C-003-T1 rule when `shape` is kClassicNoteShape and no two balls share
// a key):
//  - Note On at the hit's sample, its pitch map_pitch(pitch_map, hit) (pitch_map.hpp), its
//    velocity shape_velocity(shape, speed), its Note Off scheduled at
//    shape_off_time(shape, t, next hit of that ball) (note_shape.hpp).
//  - A ball is one voice: its new hit ends the note it started, if still sounding.
//  - A key is one voice (D39): a hit on a key already sounding ends that note and starts
//    its own (a retrigger: off then on, one sample); only the last note's off is sent.
//    Twins: a hit on a key whose note started on this very sample sends nothing more; the
//    note lasts until the later of the two offs. Likewise a ball's second hit on the
//    sample its note started leaves that note to its own off.
//  - Repeats: a ball back on the key of its own sounding note less than shape.repeat_ms after
//    that note started strikes nothing; the note lasts until the later of the two offs. The
//    time counts from the note's start, so a ball that rattles on strikes again every
//    repeat_ms or so. When the next hit is known to be such a repeat (`next_strikes`), the
//    note plays at the louder of the two velocities and is held until it.
//  - An off and a hit at one time: the off first.
// `collisions` come in time order (as LivePlayback reports them). `next_hits`, when given,
// holds for each collision the time of the same ball's next hit (kNoNextHit when unknown);
// without it every note plays the Fixed length. `next_strikes`, when given, holds for each
// collision where that next hit lands and how hard, when it is close. `velocity_caps`, when
// given, holds each ball's loudest velocity by ball id (note_shape.hpp, ball_velocity()).
// No allocation, no locks, no exceptions.
// B1.4: the general form. `origin_t` is the time of the block's sample 0; the block takes
// the collisions and note-offs with times in [block_start_t, block_end_t] (the window), each
// at the sample nearest its time (round((t − origin_t) × rate), kept inside the block).
// RtEngine passes the window [origin − ½ sample, origin + n − ½ sample], so every event goes
// to the block holding its nearest sample whatever the block sizes: the same MIDI however
// the host cuts its blocks. emit_midi_for_block() is the C-003-T1 form (window = block).
// Output order: by sample, offs before ons, then by ball id. No key's on is followed by its
// off on one sample (each note lasts ≥ kMinNoteSeconds, and the twin rule above), so the
// order never ends a note at the sample it starts.
inline void emit_midi_for_span(double origin_t, double block_start_t, double block_end_t,
                               int n_samples, double sample_rate,
                               std::span<const bounce::core::events::CollisionEvent> collisions,
                               MidiNoteState& st, MidiEmitBuffer& out,
                               const PitchMap& pitch_map = kClassicPitchMap,
                               const NoteShape& shape = kClassicNoteShape,
                               std::span<const double> next_hits = {},
                               std::span<const NextStrike> next_strikes = {},
                               std::span<const int> velocity_caps = {}) {
  out.clear();
  if (sample_rate <= 0.0 || n_samples <= 0) {
    return;
  }

  auto sample_of = [&](double t) -> int {
    const double raw = std::round((t - origin_t) * sample_rate);
    if (!(raw > 0.0)) {
      return 0;
    }
    if (raw >= static_cast<double>(n_samples - 1)) {
      return n_samples - 1;
    }
    return static_cast<int>(raw);
  };

  auto emit = [&](const MidiEmit& e) {
    if (!out.push(e)) {
      ++st.overflow;
    }
  };

  // Note-off of key k at `sample` (time t), and the key silent.
  auto end_key = [&](int k, int sample, double t) {
    const auto& kv = st.keys[static_cast<std::size_t>(k)];
    MidiEmit e{};
    e.kind = MidiEmitKind::NoteOff;
    e.pitch = k % 128;
    e.channel = k / 128;
    e.sample_offset = sample;
    e.ball_id = kv.ball_id;
    e.t = t;
    emit(e);
    st.silence(k);
  };

  // Sends the scheduled offs at or before `t_limit`, soonest first (ties: lower key).
  auto flush_offs = [&](double t_limit) {
    for (;;) {
      int best = -1;
      for (int i = 0; i < st.sounding_count; ++i) {
        const int k = st.sounding[static_cast<std::size_t>(i)];
        const double t = st.keys[static_cast<std::size_t>(k)].t_off;
        if (t > t_limit) {
          continue;
        }
        if (best < 0) {
          best = k;
          continue;
        }
        const double tb = st.keys[static_cast<std::size_t>(best)].t_off;
        if (t < tb || (t == tb && k < best)) {
          best = k;
        }
      }
      if (best < 0) {
        return;
      }
      const double t = st.keys[static_cast<std::size_t>(best)].t_off;
      end_key(best, sample_of(t), t);
    }
  };

  // True when key k's note started on `sample` of this block.
  auto started_here = [&](int k, int sample) {
    const auto& kv = st.keys[static_cast<std::size_t>(k)];
    return kv.t_on + 1e-15 >= block_start_t && sample_of(kv.t_on) == sample;
  };

  for (std::size_t i = 0; i < collisions.size(); ++i) {
    const auto& ev = collisions[i];
    if (!(ev.t + 1e-15 >= block_start_t && ev.t <= block_end_t + 1e-15)) {
      continue;
    }
    flush_offs(ev.t); // an off at the hit's time goes first
    // Room for two offs and the on (never short with the bounds above).
    if (out.count + 3 > kMaxMidiEmitsPerBlock) {
      ++st.overflow;
      continue;
    }
    int* owned = st.ensure_slot(ev.ball_id);
    if (owned == nullptr) {
      ++st.overflow;
      continue;
    }
    const int sample = sample_of(ev.t);
    const int pitch = map_pitch(pitch_map, ev);
    const int k = midi_key_index(kDefaultMidiChannel, pitch);
    const double next = i < next_hits.size() ? next_hits[i] : kNoNextHit;
    const NextStrike strike = i < next_strikes.size() ? next_strikes[i] : NextStrike{};
    double t_off = shape_off_time(shape, ev.t, next);

    // A ball back on its own note at once: that note goes on.
    auto& own = st.keys[static_cast<std::size_t>(k)];
    const bool repeat = *owned == k && own.on && own.ball_id == ev.ball_id &&
                        ev.t - own.t_on < shape.repeat_ms / 1000.0;
    // Whether the next hit will be a repeat too. It is struck by no note of its own, so this
    // one must still sound then.
    bool repeats_next = false;
    if (strike.known() && next - (repeat ? own.t_on : ev.t) < shape.repeat_ms / 1000.0) {
      auto then = ev;
      then.s = strike.s;
      repeats_next = map_pitch(pitch_map, then) == pitch;
    }
    if (repeats_next) {
      t_off = std::max(t_off, next + kMinNoteSeconds);
    }
    if (repeat) {
      own.t_off = std::max(own.t_off, t_off);
      continue;
    }

    // A ball is one voice: its previous note ends here.
    if (*owned >= 0 && *owned != k) {
      const int prev = *owned;
      const auto& pv = st.keys[static_cast<std::size_t>(prev)];
      if (pv.on && pv.ball_id == ev.ball_id && !started_here(prev, sample)) {
        end_key(prev, sample, ev.t);
      }
      *owned = -1;
    }

    // A key is one voice (D39).
    auto& kv = st.keys[static_cast<std::size_t>(k)];
    if (kv.on) {
      if (started_here(k, sample)) {
        kv.t_off = std::max(kv.t_off, t_off); // twins: one note, the later off
        continue;
      }
      end_key(k, sample, ev.t); // retrigger
    }

    MidiEmit on{};
    on.kind = MidiEmitKind::NoteOn;
    on.pitch = pitch;
    on.velocity = shape_velocity(shape, ev.impact_speed);
    if (repeats_next) {
      on.velocity = std::max(on.velocity, shape_velocity(shape, strike.impact_speed));
    }
    if (ev.ball_id >= 0 && static_cast<std::size_t>(ev.ball_id) < velocity_caps.size()) {
      on.velocity = ball_velocity(on.velocity, velocity_caps[static_cast<std::size_t>(ev.ball_id)]);
    }
    on.channel = kDefaultMidiChannel;
    on.sample_offset = sample;
    on.ball_id = ev.ball_id;
    on.t = ev.t;
    emit(on);
    st.sound(k, ev.ball_id, ev.t, t_off);
    *owned = k;
  }

  flush_offs(block_end_t + 1e-15);

  // Stable sort (insertion sort: stable, allocation-free) by sample, offs first, ball.
  auto emit_less = [](const MidiEmit& a, const MidiEmit& b) {
    if (a.sample_offset != b.sample_offset) {
      return a.sample_offset < b.sample_offset;
    }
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
                                const PitchMap& pitch_map = kClassicPitchMap,
                                const NoteShape& shape = kClassicNoteShape,
                                std::span<const double> next_hits = {},
                                std::span<const NextStrike> next_strikes = {}) {
  const double block_end_t =
      sample_rate > 0.0 ? block_start_t + static_cast<double>(n_samples) / sample_rate
                        : block_start_t;
  emit_midi_for_span(block_start_t, block_start_t, block_end_t, n_samples, sample_rate,
                     collisions, st, out, pitch_map, shape, next_hits, next_strikes);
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
