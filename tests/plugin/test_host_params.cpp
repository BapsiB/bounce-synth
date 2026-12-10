// SPDX-License-Identifier: GPL-3.0-only
// B1.3: host parameters (Gravity, Balls, Run) as the audio thread applies them.
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <cmath>
#include <vector>

using bounce::plugin::DisplaySnapshot;
using bounce::plugin::LivePlayback;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::RtEngine;
using bounce::plugin::RtParamSource;
using bounce::plugin::RtParamValues;
using bounce::plugin::test::make_bowl;
using bounce::plugin::test::same_bits;
using bounce::plugin::test::same_event;

namespace {

struct TestParams final : RtParamSource {
  std::atomic<double> gravity{11.0};
  std::atomic<bool> run{false};
  std::atomic<int> balls{1};
  RtParamValues read() const noexcept override {
    RtParamValues v;
    v.gravity = gravity.load();
    v.run = run.load();
    v.ball_count = balls.load();
    return v;
  }
};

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

std::vector<MidiEmit> run_blocks(RtEngine& engine, int blocks, int n, double sr) {
  static MidiEmitBuffer out;
  std::vector<MidiEmit> all;
  for (int b = 0; b < blocks; ++b) {
    engine.process(n, sr, out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
}

std::vector<bounce::core::events::CollisionEvent> events_until(LivePlayback& pb, double t_end,
                                                               double dt) {
  std::vector<bounce::core::events::CollisionEvent> all;
  for (double t = pb.sim_time() + dt; t <= t_end; t += dt) {
    pb.clear_diag_events();
    pb.advance_to(t);
    for (const auto& e : pb.diag_events()) {
      all.push_back(e);
    }
  }
  return all;
}

// An automation script: Gravity changes and Run toggles at fixed blocks, as a host plays
// back automation (parameter values land between blocks).
std::vector<MidiEmit> automated_run(const bounce::plugin::LiveSetup& setup, bool automate) {
  TestParams params;
  params.gravity = setup.gravity;
  params.balls = static_cast<int>(setup.balls.size()); // B7.9: every ball (D60)
  RtEngine engine(setup);
  engine.bind_params(&params);
  static MidiEmitBuffer out;
  std::vector<MidiEmit> all;
  const double sr = 48000.0;
  const int n = 32;
  const int blocks = static_cast<int>(40.0 * sr / n);
  params.run = true;
  for (int b = 0; b < blocks; ++b) {
    if (automate) {
      if (b % 750 == 0) { // every 0.5 s: a gravity sweep 6 … 24
        params.gravity = 6.0 + static_cast<double>((b / 750) % 10) * 2.0;
      }
      if (b == 30000) { // 20 s: Run off for 1 s, then on again (restart from t = 0)
        params.run = false;
      }
      if (b == 31500) {
        params.run = true;
      }
    }
    engine.process(n, sr, out);
    for (auto e : out) {
      e.t += static_cast<double>(b); // tag the block, so a restart's events stay apart
      all.push_back(e);
    }
  }
  return all;
}

} // namespace

TEST_CASE("B1.3 restart_with places the balls as regenerate_line_balls does") {
  for (int n : {1, 2, 7, 100}) {
    const auto small = make_bowl(3, 9.0, 11.0);
    const auto wanted = make_bowl(n, 9.0, 9.5);
    LivePlayback a;
    a.reset(small);
    a.advance_to(1.25); // used, then restarted in place
    a.restart_with(9.5, n);
    LivePlayback b;
    b.reset(wanted);
    CHECK(a.ball_count() == n);
    CHECK(same_bits(a.start_gravity(), 9.5));
    const auto ea = events_until(a, 30.0, 0.01);
    const auto eb = events_until(b, 30.0, 0.01);
    REQUIRE(ea.size() == eb.size());
    bool same = ea.size() > 10;
    for (std::size_t i = 0; i < ea.size(); ++i) {
      same = same && same_event(ea[i], eb[i]);
    }
    MESSAGE("n=" << n << " events=" << ea.size());
    CHECK(same);
  }
}

TEST_CASE("B1.3 a gravity change reaches a flying ball at its next contact, never moves it") {
  const auto setup = make_bowl(1, 9.0, 11.0);
  LivePlayback ref;
  ref.reset(setup);
  LivePlayback pb;
  pb.reset(setup);

  // Into the second flight, then a little more: the ball is in the air.
  const auto first = events_until(pb, 0.0, 1.0); // nothing yet
  CHECK(first.empty());
  double t = 0.0;
  const double dt = 1.0 / 48000.0;
  int hits = 0;
  while (hits < 2) {
    t += dt;
    pb.clear_diag_events();
    hits += pb.advance_to(t);
    ref.advance_to(t);
  }
  t += 0.05;
  pb.advance_to(t);
  ref.advance_to(t);
  double t_next = 0.0;
  REQUIRE(pb.peek_next_event_time(t_next));
  REQUIRE(t_next > t);

  const auto before = pb.pose(0, t);
  pb.set_gravity(20.0);
  const auto after = pb.pose(0, t);
  CHECK(same_bits(before.pos.x, after.pos.x)); // no teleport at the change
  CHECK(same_bits(before.pos.y, after.pos.y));
  CHECK(same_bits(pb.debug_ball(0).init.g, 11.0)); // the arc in progress keeps its gravity

  // Sample the picture every 1/48000 s through the next contact and two more flights.
  double max_jump = 0.0;
  auto prev = after.pos;
  std::vector<bounce::core::events::CollisionEvent> ev_pb;
  std::vector<bounce::core::events::CollisionEvent> ev_ref;
  bool same_until_contact = true;
  bool checked_contact = false;
  for (double s = t + dt; s < t + 6.0; s += dt) {
    pb.clear_diag_events();
    ref.clear_diag_events();
    pb.advance_to(s);
    ref.advance_to(s);
    for (const auto& e : pb.diag_events()) {
      ev_pb.push_back(e);
    }
    for (const auto& e : ref.diag_events()) {
      ev_ref.push_back(e);
    }
    if (!checked_contact && !ev_pb.empty()) {
      // The contact the ball was flying to comes at the same time, from the same arc.
      REQUIRE(!ev_ref.empty());
      same_until_contact = same_event(ev_pb.front(), ev_ref.front()) &&
                           same_bits(ev_pb.front().t, t_next);
      CHECK(same_bits(pb.debug_ball(0).init.g, 20.0)); // and leaves with the new gravity
      checked_contact = true;
    }
    const auto p = pb.pose(0, s);
    max_jump = std::max(max_jump, std::hypot(p.pos.x - prev.x, p.pos.y - prev.y));
    prev = p.pos;
  }
  MESSAGE("contact after change at t=" << t_next << " s; largest move between 1/48000 s "
                                       << "samples: " << max_jump << " u");
  CHECK(checked_contact);
  CHECK(same_until_contact);
  CHECK(max_jump < 1e-3); // ≈ 20 u/s at most: 4e-4 u per sample; a jump would be far more
  // After it, the new gravity changes the pattern.
  REQUIRE(ev_pb.size() >= 2);
  REQUIRE(ev_ref.size() >= 2);
  CHECK(!same_bits(ev_pb[1].t, ev_ref[1].t));
}

TEST_CASE("B1.3 bound parameters: Run from the first block gives load(setup, true)'s MIDI") {
  const auto setup = make_bowl(40, 9.0, 11.0);
  RtEngine unbound(setup);
  unbound.load(setup, true);
  TestParams params;
  params.gravity = 11.0;
  params.balls = 40;
  params.run = true;
  RtEngine bound(setup);
  bound.bind_params(&params);
  const auto a = run_blocks(unbound, 15000, 64, 48000.0);
  const auto b = run_blocks(bound, 15000, 64, 48000.0);
  MESSAGE("20 s, 40 balls: emits=" << a.size());
  CHECK(a.size() > 500);
  CHECK(same_emits(a, b));
}

TEST_CASE("B1.3 Run: stopped emits nothing; on starts from t = 0; off stops; on restarts") {
  const auto setup = make_bowl(10, 9.0, 11.0);
  TestParams params;
  params.balls = 10;
  RtEngine engine(setup);
  engine.bind_params(&params);
  MidiEmitBuffer out;
  DisplaySnapshot d;
  for (int i = 0; i < 500; ++i) {
    engine.process(256, 48000.0, out);
    CHECK(out.size() == 0);
  }
  REQUIRE(engine.read_display(d));
  CHECK(!d.running);
  CHECK(d.play_time == 0.0);

  params.run = true;
  const auto first = run_blocks(engine, 1875, 256, 48000.0); // 10 s
  REQUIRE(engine.read_display(d));
  CHECK(d.running);
  CHECK(d.play_time == doctest::Approx(10.0));
  CHECK(first.size() > 50);

  params.run = false;
  const auto during_stop = run_blocks(engine, 400, 256, 48000.0);
  REQUIRE(engine.read_display(d));
  CHECK(!d.running);
  CHECK(d.play_time == doctest::Approx(10.0)); // stopped where it was
  // B1.4: the stop ends the notes sounding, at its first sample; nothing else follows.
  for (const auto& e : during_stop) {
    CHECK(e.kind == bounce::plugin::MidiEmitKind::NoteOff);
    CHECK(e.sample_offset == 0);
  }
  CHECK(during_stop.size() <= 10);

  params.run = true;
  const auto again = run_blocks(engine, 1875, 256, 48000.0);
  CHECK(same_emits(first, again)); // from t = 0 again, bit for bit
}

TEST_CASE("B1.3 gravity automation replays bit-identically and is heard") {
  const auto setup = make_bowl(20, 9.0, 11.0);
  const auto a = automated_run(setup, true);
  const auto b = automated_run(setup, true);
  const auto plain = automated_run(setup, false);
  MESSAGE("40 s, 20 balls, automated: emits=" << a.size() << ", plain: " << plain.size());
  CHECK(a.size() > 500);
  CHECK(same_emits(a, b));
  CHECK(!same_emits(a, plain));
}

TEST_CASE("B1.3 Balls: at once while stopped at t = 0, at the next start while running") {
  const auto setup = make_bowl(5, 9.0, 11.0);
  TestParams params;
  params.balls = 5;
  RtEngine engine(setup);
  engine.bind_params(&params);
  MidiEmitBuffer out;
  DisplaySnapshot d;
  engine.process(128, 48000.0, out);
  REQUIRE(engine.read_display(d));
  CHECK(d.ball_count == 5);

  params.balls = 12; // stopped at t = 0: shown at once
  engine.process(128, 48000.0, out);
  REQUIRE(engine.read_display(d));
  CHECK(d.ball_count == 12);
  const auto twelve = make_bowl(12, 9.0, 11.0);
  for (int i = 0; i < 12; ++i) {
    CHECK(same_bits(d.poses[static_cast<std::size_t>(i)].pos.x, twelve.balls[i].init.x0));
  }

  params.run = true;
  run_blocks(engine, 1000, 128, 48000.0);
  params.balls = 3; // running: the balls in play stay
  run_blocks(engine, 1000, 128, 48000.0);
  REQUIRE(engine.read_display(d));
  CHECK(d.ball_count == 12);
  CHECK(d.play_time > 5.0);

  params.run = false;
  engine.process(128, 48000.0, out);
  params.run = true;
  engine.process(128, 48000.0, out);
  REQUIRE(engine.read_display(d));
  CHECK(d.ball_count == 3);
  CHECK(d.play_time == doctest::Approx(128.0 / 48000.0));
}

TEST_CASE("B1.3 a setup staged while running waits for the next start") {
  const auto setup = make_bowl(8, 9.0, 11.0);
  auto other = make_bowl(8, 7.0, 11.0); // another line, same count
  TestParams params;
  params.balls = 8;
  params.run = true;

  RtEngine plain(setup);
  plain.bind_params(&params);
  const auto ref = run_blocks(plain, 4000, 128, 48000.0);

  TestParams params2;
  params2.balls = 8;
  params2.run = true;
  RtEngine engine(setup);
  engine.bind_params(&params2);
  auto a = run_blocks(engine, 1000, 128, 48000.0);
  engine.stage(other); // the running program plays on untouched
  auto b = run_blocks(engine, 3000, 128, 48000.0);
  a.insert(a.end(), b.begin(), b.end());
  CHECK(same_emits(a, ref));

  params2.run = false;
  run_blocks(engine, 10, 128, 48000.0);
  params2.run = true;
  const auto restarted = run_blocks(engine, 4000, 128, 48000.0);
  RtEngine fresh(other);
  TestParams params3;
  params3.balls = 8;
  params3.run = true;
  fresh.bind_params(&params3);
  const auto want = run_blocks(fresh, 4000, 128, 48000.0);
  CHECK(want.size() > 50);
  CHECK(same_emits(restarted, want)); // the start took the staged line
  CHECK(!same_emits(want, ref));
}

TEST_CASE("B1.3 staged programs are freed") {
  const int before = bounce::plugin::RtProgram::instances();
  {
    const auto setup = make_bowl(4, 9.0, 11.0);
    TestParams params;
    params.balls = 4;
    RtEngine engine(setup);
    engine.bind_params(&params);
    MidiEmitBuffer out;
    for (int i = 0; i < 300; ++i) {
      params.run = (i / 7) % 2 == 0;
      if (i % 3 == 0) {
        engine.stage(make_bowl(4, 8.0 + (i % 5) * 0.2, 11.0));
      }
      engine.process(64, 48000.0, out);
      engine.process(64, 48000.0, out);
    }
    engine.collect_garbage();
    CHECK(bounce::plugin::RtProgram::instances() - before <= 3); // live, staged, mailbox
  }
  CHECK(bounce::plugin::RtProgram::instances() == before);
}
