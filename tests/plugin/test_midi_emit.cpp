// SPDX-License-Identifier: GPL-3.0-only
// B1.1: the allocation-free MIDI emitter must give the C-003-T1 emitter's MIDI, event for
// event, and carry the same note state from block to block.
#include "collision_midi.hpp"
#include "plugin_test_util.hpp"
#include "reference_emit_c003.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using bounce::core::events::CollisionEvent;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitKind;
using bounce::plugin::test::same_bits;

namespace {

bool same_emit(const MidiEmit& a, const MidiEmit& b) {
  return a.kind == b.kind && a.pitch == b.pitch && a.velocity == b.velocity &&
         a.channel == b.channel && a.sample_offset == b.sample_offset && a.ball_id == b.ball_id &&
         same_bits(a.t, b.t);
}

// Runs both emitters over the same blocks and compares output and carried state.
struct EmitPair {
  std::vector<bounce::plugin::PendingNoteOff> ref_pending;
  std::vector<bounce::plugin::ActiveBallNote> ref_active;
  std::vector<MidiEmit> ref_out;
  bounce::plugin::MidiNoteState state;
  bounce::plugin::MidiEmitBuffer out;
  long blocks = 0;
  long emits = 0;
  std::string first_diff;
  bool parted = false; // B2.3: the stream reached a case where one voice per key differs

  // B2.3: where the two emitters part by design (D39): C-003-T1 had two notes on one key
  // at once (two balls, or one ball hitting twice on one sample). Seen in its output: two
  // ons of one key on one sample, an on and another ball's off of one key on one sample, or
  // two offs of one key pending.
  bool reference_overlaps_a_key() const {
    for (std::size_t i = 0; i < ref_out.size(); ++i) {
      for (std::size_t j = i + 1; j < ref_out.size(); ++j) {
        const auto& a = ref_out[i];
        const auto& b = ref_out[j];
        if (a.pitch != b.pitch || a.sample_offset != b.sample_offset) {
          continue;
        }
        const bool two_ons = a.kind == MidiEmitKind::NoteOn && b.kind == MidiEmitKind::NoteOn;
        if (two_ons || (a.kind != b.kind && a.ball_id != b.ball_id)) {
          return true;
        }
      }
    }
    for (std::size_t i = 0; i < ref_pending.size(); ++i) {
      for (std::size_t j = i + 1; j < ref_pending.size(); ++j) {
        if (ref_pending[i].pitch == ref_pending[j].pitch) {
          return true;
        }
      }
    }
    return false;
  }

  bool block(double block_start, int n, double sr, const std::vector<CollisionEvent>& evs) {
    bounce::plugin::reference::emit_midi_for_block(block_start, n, sr, evs, ref_pending, ref_active,
                                                   ref_out);
    bounce::plugin::emit_midi_for_block(block_start, n, sr, evs, state, out);
    ++blocks;
    if (reference_overlaps_a_key()) {
      parted = true;
      return true;
    }
    if (static_cast<int>(ref_out.size()) != out.size()) {
      first_diff = "block " + std::to_string(blocks) + ": emit count " +
                   std::to_string(ref_out.size()) + " vs " + std::to_string(out.size());
      return false;
    }
    for (int i = 0; i < out.size(); ++i) {
      const auto idx = static_cast<std::size_t>(i);
      if (!same_emit(ref_out[idx], out.items[idx])) {
        first_diff = "block " + std::to_string(blocks) + ": emit " + std::to_string(i);
        return false;
      }
    }
    emits += out.size();
    // B2.3: the state is kept per key now. With no two balls on one key, each pending off
    // of the reference is a key sounding, owned by its ball, with the same off time.
    if (static_cast<int>(ref_pending.size()) != state.sounding_count) {
      first_diff = "block " + std::to_string(blocks) + ": pending count";
      return false;
    }
    for (const auto& a : ref_pending) {
      const auto& kv =
          state.keys[static_cast<std::size_t>(bounce::plugin::midi_key_index(a.channel, a.pitch))];
      if (!kv.on || !same_bits(a.t_off, kv.t_off) || a.ball_id != kv.ball_id) {
        first_diff = "block " + std::to_string(blocks) + ": pending off of key " +
                     std::to_string(a.pitch);
        return false;
      }
    }
    for (std::size_t id = 0; id < ref_active.size(); ++id) {
      const int* slot = state.find_slot(static_cast<int>(id));
      const bool ref_on = ref_active[id].active;
      const bool new_on = slot != nullptr && *slot >= 0 &&
                          state.keys[static_cast<std::size_t>(*slot)].on;
      if (ref_on != new_on || (ref_on && *slot % 128 != ref_active[id].pitch)) {
        first_diff =
            "block " + std::to_string(blocks) + ": note slot of ball " + std::to_string(id);
        return false;
      }
    }
    if (state.overflow != 0) {
      first_diff = "overflow";
      return false;
    }
    return true;
  }
};

} // namespace

TEST_CASE("B1.1 emitter equals C-003-T1 on live playback streams") {
  std::mt19937_64 rng(1209);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  static bounce::plugin::LivePlayback pb;
  const double rates[] = {22050.0, 44100.0, 48000.0, 96000.0};
  long total_emits = 0;
  double total_seconds = 0.0;
  int parted_runs = 0;
  for (int k = 0; k < 24; ++k) {
    // B2.3: at most 24 balls, so no two share a key under Classic pitch (60 + id % 24):
    // one voice per key (D39) is where the two emitters part.
    const int n_balls = k < 4 ? 24 : 1 + static_cast<int>(u(rng) * 23.0);
    const auto setup = k % 2 == 0 ? bounce::plugin::test::make_bowl(n_balls, 9.0)
                                  : bounce::plugin::test::random_live_setup(rng, n_balls);
    pb.reset(setup);
    const double sr = rates[k % 4];
    EmitPair pair;
    double block_start = 0.0;
    bool ok = true;
    // Block sizes vary inside a run, from 1 sample to 90 ms. B2.3: no longer than the
    // 100 ms gate: in a longer block, a ball's second hit made the C-003-T1 emitter drop
    // its first note's gate-off (due before that hit), so the note sounded until the hit.
    // The B2.3 emitter sends it on time.
    while (ok && !pair.parted && block_start < 15.0) {
      const int n = u(rng) < 0.1 ? 1 + static_cast<int>(u(rng) * 0.09 * sr)
                                 : 1 + static_cast<int>(u(rng) * 1024.0);
      const double block_end = block_start + static_cast<double>(n) / sr;
      pb.clear_diag_events();
      pb.advance_to(block_end);
      const auto span = pb.diag_events();
      const std::vector<CollisionEvent> evs(span.begin(), span.end());
      ok = pair.block(block_start, n, sr, evs);
      block_start = block_end;
    }
    if (!ok) {
      MESSAGE("run " << k << " (balls=" << n_balls << " sr=" << sr << ") differs at "
                     << pair.first_diff);
    }
    CHECK(ok);
    total_emits += pair.emits;
    total_seconds += block_start;
    parted_runs += pair.parted ? 1 : 0;
  }
  MESSAGE("compared emits=" << total_emits << " over " << total_seconds
                            << " s of play; runs stopped where D39 parts them: " << parted_runs
                            << " of 24");
  CHECK(total_emits > 5000);
}

TEST_CASE("B1.1 emitter equals C-003-T1 on hand-made edge streams") {
  // Re-hits inside the gate, simultaneous hits, hits on block edges, duplicate ball ids,
  // gate-offs landing in the same long block, high ball ids.
  auto ev = [](double t, int ball, double impact) {
    CollisionEvent e{};
    e.t = t;
    e.ball_id = ball;
    e.impact_speed = impact;
    return e;
  };
  const double sr = 48000.0;
  EmitPair pair;
  struct Block {
    double start;
    int n;
    std::vector<CollisionEvent> evs;
  };
  const double b = 64.0 / sr;
  const std::vector<Block> blocks = {
      // B2.3: no second hit of ball 0 on the sample of its first: C-003-T1 sent on, off, on
      // there, sorted to off, on, on (the key left sounding); test_note_shape.cpp has it.
      {0.0, 64, {ev(0.0, 0, 3.0), ev(0.0, 1, 3.0), ev(1.0 / sr, 0, 4.0)}},
      {b, 64, {ev(b, 2, 1.0), ev(2 * b, 2, 2.0)}},
      {2 * b, 64, {ev(2 * b + 1e-5, 0, 20.0)}},
      {3 * b, 9600, {ev(3 * b + 0.01, 3, 5.0), ev(3 * b + 0.05, 3, 6.0), ev(3 * b + 0.15, 4, 7.0),
                     ev(3 * b + 0.15, 98, 0.01)}},
      {3 * b + 0.2, 64, {}},
      {3 * b + 0.2 + b, 4800, {ev(3 * b + 0.2 + b + 0.1 - 1e-13, 4, 2.0)}},
      {3 * b + 0.3 + b, 1, {ev(3 * b + 0.3 + b, 99, 30.0)}},
      {3 * b + 0.3 + b + 1.0 / sr, 9600, {}},
  };
  bool ok = true;
  for (const auto& blk : blocks) {
    ok = ok && pair.block(blk.start, blk.n, sr, blk.evs);
  }
  if (!ok) {
    MESSAGE("edge stream differs at " << pair.first_diff);
  }
  CHECK(ok);
  CHECK(!pair.parted);
  CHECK(pair.emits > 10);
}

TEST_CASE("B1.1 emitter handles any ball id without growing") {
  // Negative and very large ids: the C-003-T1 emitter indexed a vector by ball id (a
  // negative id was undefined behaviour); the fixed table keys slots by id.
  bounce::plugin::MidiNoteState state;
  bounce::plugin::MidiEmitBuffer out;
  std::vector<CollisionEvent> evs(2);
  evs[0].t = 0.001;
  evs[0].ball_id = -7;
  evs[0].impact_speed = 3.0;
  evs[1].t = 0.002;
  evs[1].ball_id = 1'000'000;
  evs[1].impact_speed = 3.0;
  bounce::plugin::emit_midi_for_block(0.0, 480, 48000.0, evs, state, out);
  CHECK(out.size() == 2);
  CHECK(state.slot_count == 2);
  CHECK(state.sounding_count == 2);
  CHECK(state.overflow == 0);
}

TEST_CASE("B1.1 a block never hands the host more MIDI than its reserved buffer holds") {
  using bounce::plugin::kMaxHostMidiEventsPerBlock;
  using bounce::plugin::MidiEmitBuffer;
  using bounce::plugin::MidiEmitKind;

  auto make = [](int n, int every_nth_off) {
    MidiEmitBuffer b;
    for (int i = 0; i < n; ++i) {
      MidiEmit e{};
      e.kind = (i % every_nth_off == 0) ? MidiEmitKind::NoteOff : MidiEmitKind::NoteOn;
      e.sample_offset = i / 4;
      e.ball_id = i;
      b.push(e);
    }
    return b;
  };
  auto run = [](const MidiEmitBuffer& b, int max_events, std::vector<MidiEmit>& out) {
    out.clear();
    return bounce::plugin::for_each_emit_within(b, max_events,
                                                [&](const MidiEmit& e) { out.push_back(e); });
  };
  std::vector<MidiEmit> out;

  // Fits: everything, in order (the normal case).
  const auto small = make(kMaxHostMidiEventsPerBlock, 3);
  CHECK(run(small, kMaxHostMidiEventsPerBlock, out) == 0);
  REQUIRE(static_cast<int>(out.size()) == small.size());
  for (int i = 0; i < small.size(); ++i) {
    CHECK(same_emit(out[static_cast<std::size_t>(i)], small.items[static_cast<std::size_t>(i)]));
  }

  // Too many: every note-off kept, the earliest note-ons fill the rest, order kept.
  const auto big = make(400, 3); // 134 offs, 266 ons
  const int dropped = run(big, kMaxHostMidiEventsPerBlock, out);
  CHECK(static_cast<int>(out.size()) == kMaxHostMidiEventsPerBlock);
  CHECK(dropped == 400 - kMaxHostMidiEventsPerBlock);
  int offs = 0;
  int last_id = -1;
  int ons_kept = 0;
  for (const auto& e : out) {
    CHECK(e.ball_id > last_id); // output order preserved
    last_id = e.ball_id;
    offs += e.kind == MidiEmitKind::NoteOff ? 1 : 0;
    ons_kept += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
  }
  CHECK(offs == 134);
  CHECK(ons_kept == kMaxHostMidiEventsPerBlock - 134);
  int ons_seen = 0;
  for (const auto& e : big) { // the kept note-ons are the earliest ones
    if (e.kind == MidiEmitKind::NoteOn && ons_seen++ < ons_kept) {
      CHECK(std::any_of(out.begin(), out.end(),
                        [&](const MidiEmit& o) { return o.ball_id == e.ball_id; }));
    }
  }

  // More note-offs than room: the earliest note-offs, no note-ons.
  const auto offs_only = make(300, 1);
  CHECK(run(offs_only, kMaxHostMidiEventsPerBlock, out) == 300 - kMaxHostMidiEventsPerBlock);
  CHECK(static_cast<int>(out.size()) == kMaxHostMidiEventsPerBlock);
  CHECK(out.back().ball_id == kMaxHostMidiEventsPerBlock - 1);
}
