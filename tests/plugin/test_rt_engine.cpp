// SPDX-License-Identifier: GPL-3.0-only
// B1.1: the audio/message hand-over (RtEngine) and its buffers.
#include "bounce/live/fp_env.hpp"
#include "plugin_test_util.hpp"
#include "rt_buffers.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>
#include <thread>
#include <vector>

using bounce::plugin::DisplaySnapshot;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::RtEngine;
using bounce::plugin::RtProgram;
using bounce::plugin::test::same_bits;

namespace {

// Test helper: turn flush-to-zero on or off for the calling thread (as a host might).
void set_flush_to_zero_for_tests(bool on) noexcept {
#if defined(__aarch64__)
  std::uint64_t fpcr = 0;
  asm volatile("mrs %0, fpcr" : "=r"(fpcr));
  constexpr std::uint64_t kFZ = 1ull << 24;
  fpcr = on ? (fpcr | kFZ) : (fpcr & ~kFZ);
  asm volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__) || defined(__i386__)
  constexpr unsigned kFtzDaz = 0x8000u | 0x0040u;
  const unsigned csr = _mm_getcsr();
  _mm_setcsr(on ? (csr | kFtzDaz) : (csr & ~kFtzDaz));
#else
  (void)on;
#endif
}

std::vector<MidiEmit> run_engine(RtEngine& engine, int blocks, int n, double sr) {
  static MidiEmitBuffer out;
  std::vector<MidiEmit> all;
  for (int b = 0; b < blocks; ++b) {
    engine.process(n, sr, out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
}

bool same_emits(const std::vector<MidiEmit>& a, const std::vector<MidiEmit>& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto& x = a[i];
    const auto& y = b[i];
    if (x.kind != y.kind || x.pitch != y.pitch || x.velocity != y.velocity ||
        x.channel != y.channel || x.sample_offset != y.sample_offset || x.ball_id != y.ball_id ||
        !same_bits(x.t, y.t)) {
      return false;
    }
  }
  return true;
}

} // namespace

TEST_CASE("B1.1 RtEngine gives the MIDI of playback + emitter driven directly") {
  const auto setup = bounce::plugin::test::make_bowl(100, 9.0);
  const double sr = 48000.0;
  const int n = 64;
  const int blocks = static_cast<int>(20.0 * sr / n);

  // Direct: playback + emitter without the hand-over. B1.4: as RtEngine drives them, each
  // block takes the events whose nearest sample is in it (window [k − ½, k + n − ½) samples).
  static bounce::plugin::LivePlayback pb;
  pb.reset(setup);
  static bounce::plugin::MidiNoteState state;
  state.reset();
  static MidiEmitBuffer out;
  static std::array<double, bounce::plugin::kMaxStepsPerAdvance> next_hits{};
  static std::array<bounce::plugin::NextStrike, bounce::plugin::kMaxStepsPerAdvance> strikes{};
  const double within = pb.note_shape().repeat_ms / 1000.0;
  std::vector<MidiEmit> direct;
  double lo = -1.0;
  for (int b = 0; b < blocks; ++b) {
    const double first = static_cast<double>(b) * n;
    const double hi = (first + n - 0.5) / sr;
    pb.clear_diag_events();
    pb.advance_to(hi);
    // B2.2: the setup's mapping, as RtEngine. B2.3: its note shape and next hits too.
    pb.diag_next_hits(next_hits);
    pb.diag_next_strikes(next_hits, within, strikes);
    bounce::plugin::emit_midi_for_span(first / sr, lo, hi, n, sr, pb.diag_events(), state, out,
                                       pb.pitch_map(), pb.note_shape(),
                                       std::span<const double>(next_hits.data(),
                                                               pb.diag_events().size()),
                                       strikes);

    direct.insert(direct.end(), out.begin(), out.end());
    lo = hi;
  }

  RtEngine engine(setup);
  engine.load(setup, true);
  const auto via_engine = run_engine(engine, blocks, n, sr);
  MESSAGE("20 s, 100 balls: emits=" << direct.size());
  CHECK(direct.size() > 1000);
  CHECK(same_emits(direct, via_engine));

  // Against the C-003-T1 rule (window = the block, the nearest sample kept inside it): the
  // same events in the same order; only those in a block's last half-sample move, from its
  // last sample to the next block's first.
  pb.reset(setup);
  state.reset();
  std::vector<MidiEmit> c003;
  std::vector<long long> c003_abs;
  double t = 0.0;
  for (int b = 0; b < blocks; ++b) {
    const double end = t + static_cast<double>(n) / sr;
    pb.clear_diag_events();
    pb.advance_to(end);
    pb.diag_next_hits(next_hits); // B2.3: the same notes as RtEngine plays; only the window differs
    pb.diag_next_strikes(next_hits, within, strikes);
    bounce::plugin::emit_midi_for_block(t, n, sr, pb.diag_events(), state, out, pb.pitch_map(),
                                        pb.note_shape(),
                                        std::span<const double>(next_hits.data(),
                                                                pb.diag_events().size()),
                                        strikes);
    for (const auto& e : out) {
      c003.push_back(e);
      c003_abs.push_back(static_cast<long long>(b) * n + e.sample_offset);
    }
    t = end;
  }
  // Absolute samples of the engine's stream, in order.
  std::vector<long long> eng_abs;
  {
    RtEngine again(setup);
    again.load(setup, true);
    for (int b = 0; b < blocks; ++b) {
      again.process(n, sr, out);
      for (const auto& e : out) {
        eng_abs.push_back(static_cast<long long>(b) * n + e.sample_offset);
      }
    }
  }
  int moved = 0;
  int other = 0;
  const std::size_t common = std::min(c003.size(), via_engine.size());
  for (std::size_t i = 0; i < common; ++i) {
    const auto& a = c003[i];
    const auto& e = via_engine[i];
    if (a.kind != e.kind || a.ball_id != e.ball_id || !same_bits(a.t, e.t)) {
      ++other;
      continue;
    }
    const long long d = eng_abs[i] - c003_abs[i];
    if (d == 0) {
      continue;
    }
    if (d == 1 && a.sample_offset == n - 1 && e.sample_offset == 0) {
      ++moved;
    } else {
      ++other;
    }
  }
  MESSAGE("vs the C-003-T1 block rule: " << moved << " of " << common
                                         << " events one sample later (next block's first), "
                                         << other << " other differences");
  CHECK(c003.size() == via_engine.size());
  CHECK(other == 0);
}

TEST_CASE("B1.1 RtEngine replays bit-identically") {
  const auto setup = bounce::plugin::test::make_bowl(50, 9.0);
  RtEngine a(setup);
  RtEngine b(setup);
  a.load(setup, true);
  b.load(setup, true);
  const auto ea = run_engine(a, 20000, 48, 44100.0);
  const auto eb = run_engine(b, 20000, 48, 44100.0);
  CHECK(ea.size() > 100);
  CHECK(same_emits(ea, eb));
}

TEST_CASE("B1.1 RtEngine transport: stopped, play, pause, coalesced commands") {
  const auto setup = bounce::plugin::test::make_bowl(10, 9.0);
  RtEngine engine(setup);
  MidiEmitBuffer out;
  DisplaySnapshot d;

  // Idle until told to run.
  for (int i = 0; i < 1000; ++i) {
    engine.process(512, 48000.0, out);
    CHECK(out.size() == 0);
  }
  REQUIRE(engine.read_display(d));
  CHECK(!d.running);
  CHECK(d.play_time == 0.0);
  CHECK(d.ball_count == 10);

  // Play: time advances, notes come.
  const auto s_play = engine.load(setup, true);
  int notes = 0;
  for (int i = 0; i < 1000; ++i) {
    engine.process(512, 48000.0, out);
    notes += out.size();
  }
  REQUIRE(engine.read_display(d));
  CHECK(d.running);
  CHECK(d.serial == s_play);
  CHECK(d.play_time > 10.0);
  CHECK(notes > 0);

  // Pause: time stands still.
  const double t_paused = d.play_time;
  engine.pause();
  for (int i = 0; i < 100; ++i) {
    engine.process(512, 48000.0, out);
    CHECK(out.size() == 0);
  }
  REQUIRE(engine.read_display(d));
  CHECK(!d.running);
  CHECK(d.play_time == t_paused);

  // Several commands before the audio side looks: only the newest counts, and a pause
  // over an unread load leaves that load's program in place, stopped at t = 0.
  auto other = bounce::plugin::test::make_bowl(3, 9.0);
  engine.load(setup, true);
  engine.load(other, true);
  const auto s_last = engine.pause();
  engine.process(512, 48000.0, out);
  REQUIRE(engine.read_display(d));
  CHECK(d.serial == s_last);
  CHECK(!d.running);
  CHECK(d.play_time == 0.0);
  CHECK(d.ball_count == 3);
}

TEST_CASE("B1.1 RtEngine frees what the audio side retires") {
  const int before = RtProgram::instances();
  {
    const auto setup = bounce::plugin::test::make_bowl(5, 9.0);
    RtEngine engine(setup);
    MidiEmitBuffer out;
    for (int i = 0; i < 200; ++i) {
      engine.load(setup, i % 2 == 0);
      engine.process(256, 48000.0, out);
      if (i % 3 == 0) {
        engine.pause();
      }
    }
    engine.process(256, 48000.0, out);
    engine.collect_garbage();
    CHECK(RtProgram::instances() == before + 1); // only the live program
  }
  CHECK(RtProgram::instances() == before);
}

TEST_CASE("B1.1 RtEngine hand-over from another thread") {
  const int before = RtProgram::instances();
  {
    const auto setup = bounce::plugin::test::make_bowl(30, 9.0);
    RtEngine engine(setup);
    std::atomic<bool> stop{false};
    std::atomic<int> published{0};
    std::thread control([&] {
      auto variant = setup;
      DisplaySnapshot d;
      int i = 0;
      while (!stop.load()) {
        variant.line_count = 1 + (i * 13) % 30;
        bounce::plugin::regenerate_line_balls(variant);
        if (i % 3 == 1) {
          engine.pause();
        } else {
          engine.load(variant, i % 3 == 0);
        }
        engine.read_display(d);
        published.fetch_add(1);
        ++i;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
      }
    });
    MidiEmitBuffer out;
    long blocks = 0;
    const auto t_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (std::chrono::steady_clock::now() < t_end) {
      engine.process(32, 48000.0, out);
      ++blocks;
    }
    stop.store(true);
    control.join();
    engine.process(32, 48000.0, out); // take the last command
    engine.collect_garbage();
    MESSAGE("hand-over: published=" << published.load() << " blocks=" << blocks);
    CHECK(published.load() > 50);
    CHECK(RtProgram::instances() == before + 1);
  }
  CHECK(RtProgram::instances() == before);
}

TEST_CASE("B1.1 triple buffer hands over the newest snapshot") {
  bounce::plugin::TripleBuffer<int> tb;
  CHECK(!tb.fetch());
  tb.back() = 1;
  tb.publish();
  tb.back() = 2;
  tb.publish();
  REQUIRE(tb.fetch());
  CHECK(tb.front() == 2);
  CHECK(!tb.fetch());
  CHECK(tb.front() == 2);
  tb.back() = 3;
  tb.publish();
  REQUIRE(tb.fetch());
  CHECK(tb.front() == 3);
}

TEST_CASE("B1.1 SPSC ring keeps order and reports full") {
  bounce::plugin::SpscRing<int, 4> ring;
  for (int i = 0; i < 4; ++i) {
    CHECK(ring.push(i));
  }
  CHECK(ring.full());
  CHECK(!ring.push(9));
  int v = -1;
  for (int i = 0; i < 4; ++i) {
    REQUIRE(ring.pop(v));
    CHECK(v == i);
  }
  CHECK(!ring.pop(v));
  CHECK(!ring.full());
}

TEST_CASE("B1.1 the physics keeps subnormals even when the host flushes them") {
  volatile double tiny = std::numeric_limits<double>::denorm_min();
  volatile double one = 1.0;
  set_flush_to_zero_for_tests(true);
  const double flushed = tiny * one;
  double kept = 0.0;
  {
    const bounce::live::ScopedIeeeSubnormals ieee;
    kept = tiny * one;
  }
  const double flushed_again = tiny * one; // the host's mode is back
  set_flush_to_zero_for_tests(false);
  CHECK(flushed == 0.0);
  CHECK(kept == std::numeric_limits<double>::denorm_min());
  CHECK(flushed_again == 0.0);

  // RtEngine gives the same MIDI on a flushing thread as on an IEEE one.
  const auto setup = bounce::plugin::test::make_bowl(40, 9.0);
  RtEngine a(setup);
  RtEngine b(setup);
  a.load(setup, true);
  b.load(setup, true);
  const auto ea = run_engine(a, 20000, 64, 48000.0);
  set_flush_to_zero_for_tests(true);
  const auto eb = run_engine(b, 20000, 64, 48000.0);
  set_flush_to_zero_for_tests(false);
  CHECK(ea.size() > 100);
  CHECK(same_emits(ea, eb));
}

// B5.4: every hit reaches the editor once, where it struck (on the line, the normal turned
// to the ball's side) and how hard; handing them over changes nothing of the MIDI.
TEST_CASE("B5.4 RtEngine hands each hit to the editor: on the line, facing the ball") {
  using bounce::plugin::HitMark;
  using bounce::plugin::kHitRing;
  const auto setup = bounce::plugin::test::make_bowl(60, 9.0);
  RtEngine engine(setup);
  RtEngine quiet(setup); // its hits are never read
  const auto serial = engine.load(setup, true);
  quiet.load(setup, true);
  MidiEmitBuffer out;
  DisplaySnapshot d;
  std::vector<HitMark> hits;
  std::vector<MidiEmit> ea, eb;
  std::array<HitMark, 64> got{};
  for (int i = 0; i < 2000; ++i) { // ≈ 21 s
    engine.process(512, 48000.0, out);
    ea.insert(ea.end(), out.begin(), out.end());
    quiet.process(512, 48000.0, out);
    eb.insert(eb.end(), out.begin(), out.end());
    for (int n; (n = engine.read_hits(got.data(), static_cast<int>(got.size()))) > 0;) {
      hits.insert(hits.end(), got.begin(), got.begin() + n);
    }
  }
  REQUIRE(engine.read_display(d));
  MESSAGE(hits.size() << " hits handed over; " << quiet.hits_dropped()
                      << " dropped by the engine nobody read");
  CHECK(hits.size() > kHitRing);
  CHECK(static_cast<int>(hits.size()) == d.collision_count);
  CHECK(engine.hits_dropped() == 0);
  CHECK(quiet.hits_dropped() == static_cast<std::uint64_t>(d.collision_count) - kHitRing);
  CHECK(same_emits(ea, eb)); // read or not, the same MIDI

  const auto& segs = setup.curve.segments;
  for (std::size_t i = 0; i < hits.size(); ++i) {
    const HitMark& h = hits[i];
    CHECK(h.serial == serial);
    CHECK(h.seq == static_cast<int>(i));
    CHECK(h.t <= d.play_time);
    if (i > 0) {
      CHECK(h.t >= hits[i - 1].t);
    }
    CHECK(h.speed > 0.0f);
    CHECK(std::hypot(h.nx, h.ny) == doctest::Approx(1.0).epsilon(1e-5));
    CHECK(h.ny > 0.0f); // a bowl is struck from above
    // On the line: find the point of the segment at the hit's x (x runs one way along each).
    bool on = false;
    for (const auto& seg : segs) {
      double lo = 0.0, hi = 1.0;
      const double xa = bounce::core::curve::eval(seg, 0.0).x;
      const double xb = bounce::core::curve::eval(seg, 1.0).x;
      if (h.x < std::min(xa, xb) - 1e-9 || h.x > std::max(xa, xb) + 1e-9) {
        continue;
      }
      for (int it = 0; it < 80; ++it) {
        const double mid = 0.5 * (lo + hi);
        ((bounce::core::curve::eval(seg, mid).x < h.x) == (xa < xb) ? lo : hi) = mid;
      }
      on = on || std::abs(bounce::core::curve::eval(seg, lo).y - h.y) < 1e-5;
    }
    CHECK(on);
  }
}
