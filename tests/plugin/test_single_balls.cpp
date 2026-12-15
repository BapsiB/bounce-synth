// SPDX-License-Identifier: GPL-3.0-only
// B7.9: single balls and throws — a ball taken off the ball line and put back, moved, thrown,
// removed; the Balls parameter as every ball (D60), single balls out of play and back; saved
// and restored; replayed twice; setups of version 8 read as before. The editor's mouse and
// keys are checked in bounce-editor-check.
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"
#include "single_balls.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace bounce::plugin;
using bounce::core::curve::Vec2;
using test::same_bits;

namespace {

class SetupParams final : public RtParamSource {
public:
  explicit SetupParams(const LiveSetup& s) {
    v_.gravity = s.gravity;
    v_.run = true;
    v_.ball_count = static_cast<int>(s.balls.size()); // D60: every ball
    v_.follow_host = s.follow_host;
    v_.restart_bars = s.restart_bars;
    v_.notes = s.notes;
    v_.tempo = s.tempo;
  }
  RtParamValues read() const noexcept override { return v_; }

private:
  RtParamValues v_{};
};

struct Played {
  std::vector<MidiEmit> emits;
  long note_on = 0;
};

// `seconds` of MIDI from t = 0, as processBlock makes it with no host (48 kHz × 512).
Played play(const LiveSetup& setup, double seconds) {
  static MidiEmitBuffer out;
  SetupParams params(setup);
  RtEngine engine(setup);
  engine.bind_params(&params);
  engine.load(setup, true);
  Played r;
  const long blocks = static_cast<long>(seconds * 48000.0 / 512.0);
  for (long b = 0; b < blocks; ++b) {
    engine.process(512, 48000.0, out);
    for (const auto& e : out) {
      r.emits.push_back(e);
      r.note_on += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
    }
  }
  return r;
}

bool same_emits(const std::vector<MidiEmit>& a, const std::vector<MidiEmit>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto& x = a[i];
    const auto& y = b[i];
    if (x.kind != y.kind || x.pitch != y.pitch || x.velocity != y.velocity ||
        x.channel != y.channel || x.sample_offset != y.sample_offset || x.ball_id != y.ball_id ||
        !same_bits(x.t, y.t))
      return false;
  }
  return true;
}

bool same_ball(const LiveBallSpec& a, const LiveBallSpec& b) {
  return a.ball_id == b.ball_id && a.single == b.single && same_bits(a.init.x0, b.init.x0) &&
         same_bits(a.init.y0, b.init.y0) && same_bits(a.init.vx, b.init.vx) &&
         same_bits(a.init.vy, b.init.vy) && same_bits(a.init.g, b.init.g) &&
         same_bits(a.restitution, b.restitution);
}

// Place and throw, ignoring the id (a ball's id follows its rank).
bool same_place(const LiveBallSpec& a, const LiveBallSpec& b) {
  return a.single == b.single && same_bits(a.init.x0, b.init.x0) &&
         same_bits(a.init.y0, b.init.y0) && same_bits(a.init.vx, b.init.vx) &&
         same_bits(a.init.vy, b.init.vy);
}

bool same_balls(const std::vector<LiveBallSpec>& a, const std::vector<LiveBallSpec>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (!same_ball(a[i], b[i])) return false;
  }
  return true;
}

// Line ball i of the (one) ball line where the line puts it: at its own spot, else in its
// arranged slot.
LiveBallSpec expected_line_ball(const LiveSetup& s, int i) {
  auto e = line_ball(s, i, s.line_count);
  const double t = s.balls[static_cast<std::size_t>(i)].motion.line_t;
  if (t >= 0.0) {
    const auto p = BallLine{s.line_p0, s.line_p1, s.line_count}.at(t);
    e.init.x0 = p.x;
    e.init.y0 = p.y;
  }
  return e;
}

// What every setup holds: the line's balls first, where the line puts them (bit for bit:
// each at its spot or in its slot), then the single balls; ids in order; 1 … 100 in play;
// spare single balls only with the line empty.
void check_shape(const LiveSetup& s) {
  const int n = static_cast<int>(s.balls.size());
  REQUIRE(n >= kMinLiveBalls);
  REQUIRE(n <= kMaxLiveBalls);
  REQUIRE(s.line_count + single_count(s) == n);
  for (int i = 0; i < n; ++i) {
    const auto& b = s.balls[static_cast<std::size_t>(i)];
    REQUIRE(b.ball_id == i);
    if (i < s.line_count) {
      REQUIRE_FALSE(b.single);
      REQUIRE(same_ball(b, expected_line_ball(s, i)));
    } else {
      REQUIRE(b.single);
      REQUIRE(b.motion.line_t < 0.0);
    }
  }
  if (!s.spare_singles.empty()) {
    REQUIRE(s.line_count == 0);
  }
}

// A bowl with `line` balls on the line and `singles` single balls, placed and thrown at random.
LiveSetup with_singles(std::mt19937_64& rng, int line, int singles) {
  std::uniform_real_distribution<double> u(0.0, 1.0);
  auto s = test::make_bowl(line, 9.0);
  for (int j = 0; j < singles; ++j) {
    int ball = -1;
    if (s.line_count == 0) {
      s.line_count = 1; // one more on the line, to take off
      regenerate_line_balls(s);
    }
    REQUIRE(take_off_line(s, 0, {-5.0 + 10.0 * u(rng), 3.0 + 5.0 * u(rng)}, ball) ==
            BallEditResult::Done);
    if (u(rng) < 0.7) {
      REQUIRE(throw_single(s, ball, {(u(rng) - 0.5) * 8.0, (u(rng) - 0.3) * 6.0}) ==
              BallEditResult::Done);
    }
  }
  place_balls(s, line + singles);
  return s;
}

} // namespace

TEST_CASE("B7.9 a ball off the line and back: Balls the same, every other ball bit for bit") {
  auto s = test::make_bowl(5, 9.0);
  const auto before = s;
  int a = -1;
  REQUIRE(take_off_line(s, 2, {1.25, 6.0}, a) == BallEditResult::Done);
  check_shape(s);
  CHECK(s.balls.size() == 5);
  CHECK(s.line_count == 4);
  for (int i : {0, 1, 3, 4}) {
    CHECK(same_place(s.balls[i < 2 ? i : i - 1], before.balls[i])); // the others stay put
  }
  CHECK(a == 4);
  CHECK(same_bits(s.balls[4].init.x0, 1.25));
  CHECK(same_bits(s.balls[4].init.y0, 6.0));
  CHECK(s.balls[4].init.vx == 0.0);
  int b = -1;
  REQUIRE(take_off_line(s, 0, {-3.0, 7.5}, b) == BallEditResult::Done);
  check_shape(s);
  CHECK(b == 4); // the newest single ball is the last
  CHECK(same_bits(s.balls[3].init.x0, 1.25)); // the first one, moved up one rank, kept
  REQUIRE(throw_single(s, 3, {2.5, 1.0}) == BallEditResult::Done);
  const auto thrown = s;
  REQUIRE(move_single(s, 4, {-2.5, 7.0}) == BallEditResult::Done);
  for (int i = 0; i < 4; ++i) CHECK(same_ball(s.balls[i], thrown.balls[i]));
  CHECK(same_bits(s.balls[4].init.x0, -2.5));
  CHECK(move_single(s, 4, {-2.5, 7.0}) == BallEditResult::Unchanged);
  CHECK(move_single(s, 0, {0.0, 7.0}) == BallEditResult::NotSingle);
  CHECK(throw_single(s, 1, {1.0, 0.0}) == BallEditResult::NotSingle);
  int c = -1;
  CHECK(take_off_line(s, 3, {0.0, 7.0}, c) == BallEditResult::NotOnLine);
  // Back on the line where it came from: the line holds 4 again, the others where they were;
  // the thrown one keeps its place and throw.
  REQUIRE(return_to_line(s, 4, 0, 0.0) == BallEditResult::Done);
  check_shape(s);
  CHECK(s.line_count == 4);
  CHECK(same_place(s.balls[4], thrown.balls[3]));
  CHECK(return_arranged_spot(s, 0, 0.45) == 0.5); // its slot: where it was
  REQUIRE(return_to_line(s, 4, 0, 0.5) == BallEditResult::Done);
  check_shape(s);
  CHECK(same_balls(s.balls, before.balls)); // all five on the line, as at first
  for (const auto& ball : s.balls) CHECK(ball.motion.line_t < 0.0); // arranged again
  // Removing: Balls one fewer; never the last ball.
  REQUIRE(take_off_line(s, 4, {2.0, 7.0}, c) == BallEditResult::Done);
  REQUIRE(remove_single(s, 4) == BallEditResult::Done);
  check_shape(s);
  CHECK(s.balls.size() == 4);
  CHECK(s.line_count == 4);
  auto one = test::make_bowl(1, 9.0);
  REQUIRE(take_off_line(one, 0, {1.0, 7.0}, c) == BallEditResult::Done);
  CHECK(one.line_count == 0);
  CHECK(remove_single(one, 0) == BallEditResult::LastBall);
  check_shape(one);
  // Thrown: the arrow's tip and back.
  REQUIRE(throw_single(one, 0, {2.8, -1.5}) == BallEditResult::Done);
  const Vec2 tip = throw_tip(one.balls[0]);
  CHECK(same_bits(tip.x, 1.0 + 2.8 * kThrowArrowSeconds));
  const Vec2 v = throw_from_tip(one.balls[0], tip);
  CHECK(std::abs(v.x - 2.8) < 1e-12);
  CHECK(std::abs(v.y + 1.5) < 1e-12);

  // At random: 4000 edits, each keeping the shape and every ball it does not touch.
  std::mt19937_64 rng(97);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  auto r = test::make_bowl(10, 9.0);
  int edits = 0;
  for (int k = 0; k < 4000; ++k) {
    const auto was = r;
    const int n = static_cast<int>(r.balls.size());
    const int pick = static_cast<int>(u(rng) * n);
    const double what = u(rng);
    if (what < 0.25) {
      int out = -1;
      if (take_off_line(r, pick, {(u(rng) - 0.5) * 10.0, 2.0 + 6.0 * u(rng)}, out) ==
          BallEditResult::Done) {
        ++edits;
        CHECK(out == n - 1);
        for (int j = 0; j < was.line_count; ++j) {
          if (j != pick) REQUIRE(same_place(r.balls[j < pick ? j : j - 1], was.balls[j]));
        }
        for (int j = was.line_count; j < n; ++j) {
          REQUIRE(same_place(r.balls[j - 1], was.balls[j])); // the single balls, one rank down
        }
      }
    } else if (what < 0.45) {
      const double t = u(rng) < 0.2 ? return_arranged_spot(r, 0, 0.5) : u(rng);
      if (return_to_line(r, pick, 0, t) == BallEditResult::Done) {
        ++edits;
        REQUIRE(r.line_count == was.line_count + 1);
        const int k = return_slot(was, 0, t);
        CHECK(same_bits(line_spot(r, k), t));
        for (int j = 0; j < was.line_count; ++j) {
          REQUIRE(same_place(r.balls[j < k ? j : j + 1], was.balls[j])); // the others stay put
        }
      }
    } else if (what < 0.55) {
      if (remove_single(r, pick) == BallEditResult::Done) {
        ++edits;
        REQUIRE(r.balls.size() == was.balls.size() - 1);
        for (int j = 0; j < pick; ++j) REQUIRE(same_ball(r.balls[j], was.balls[j]));
      }
    } else if (what < 0.75) {
      if (move_single(r, pick, {(u(rng) - 0.5) * 10.0, 2.0 + 6.0 * u(rng)}) ==
          BallEditResult::Done) {
        ++edits;
        for (int j = 0; j < n; ++j) {
          if (j != pick) REQUIRE(same_ball(r.balls[j], was.balls[j]));
        }
      }
    } else if (what < 0.95) {
      if (throw_single(r, pick, {(u(rng) - 0.5) * 8.0, (u(rng) - 0.5) * 8.0}) ==
          BallEditResult::Done) {
        ++edits;
        for (int j = 0; j < n; ++j) {
          if (j != pick) REQUIRE(same_ball(r.balls[j], was.balls[j]));
        }
      }
    } else {
      place_balls(r, 1 + static_cast<int>(u(rng) * 30.0));
      ++edits;
    }
    check_shape(r);
  }
  MESSAGE(edits << " edits of 4000 applied (the rest refused, saying why); every setup kept its shape");
}

TEST_CASE("B7.9 Balls below the single balls takes the newest out of play and brings them back as placed") {
  std::mt19937_64 rng(11);
  auto s = with_singles(rng, 3, 4);
  check_shape(s);
  const auto all = s;
  place_balls(s, 2);
  check_shape(s);
  CHECK(s.line_count == 0);
  CHECK(s.balls.size() == 2);
  CHECK(s.spare_singles.size() == 2);
  CHECK(same_place(s.balls[0], all.balls[3])); // the oldest stay in play
  CHECK(same_place(s.balls[1], all.balls[4]));
  CHECK(same_place(s.spare_singles[0], all.balls[5]));
  place_balls(s, 5);
  check_shape(s);
  CHECK(s.line_count == 1);
  CHECK(s.spare_singles.empty());
  place_balls(s, 7);
  CHECK(same_balls(s.balls, all.balls)); // as it was, bit for bit
  // The line's ends moved while some are out of play: they stay out.
  place_balls(s, 3);
  s.line_p0 = {-4.0, 7.25};
  regenerate_line_balls(s);
  check_shape(s);
  CHECK(s.balls.size() == 3);
  CHECK(s.spare_singles.size() == 1);
  CHECK(return_to_line(s, 0, 0, 0.5) == BallEditResult::SparesWait);

  // Path-independent: any run of Balls values ends where the last value alone puts it, here
  // and on the audio thread (restart_with: the same arithmetic, the same MIDI).
  std::uniform_int_distribution<int> total_d(1, 40);
  int runs = 0;
  for (int k = 0; k < 40; ++k) {
    const auto start = with_singles(rng, total_d(rng) % 12, 1 + total_d(rng) % 9);
    auto walked = start;
    LivePlayback pb;
    pb.reset(start);
    int last = static_cast<int>(start.balls.size());
    for (int step = 0; step < 12; ++step) {
      last = total_d(rng);
      place_balls(walked, last);
      check_shape(walked);
      pb.restart_with(start.gravity, last);
    }
    auto direct = start;
    place_balls(direct, last);
    // The audio thread keeps every line slot's spot and settings from its start (as the
    // processor's getSetup() places from its whole setup); a walk of place_balls on one setup
    // forgets those of slots it drops, as it does a ball's gravity.
    for (int i = 0; i < pb.ball_count(); ++i) {
      REQUIRE(same_bits(pb.debug_ball(i).init.x0, direct.balls[static_cast<std::size_t>(i)].init.x0));
      REQUIRE(same_bits(pb.debug_ball(i).init.y0, direct.balls[static_cast<std::size_t>(i)].init.y0));
    }
    REQUIRE(walked.balls.size() == direct.balls.size());
    REQUIRE(walked.line_count == direct.line_count);
    REQUIRE(walked.spare_singles.size() == direct.spare_singles.size());
    LivePlayback ref;
    ref.reset(direct);
    REQUIRE(pb.ball_count() == ref.ball_count());
    const auto a = test::run_events(pb, 8.0, 0.01);
    const auto b = test::run_events(ref, 8.0, 0.01);
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) REQUIRE(test::same_event(a[i], b[i]));
    ++runs;
  }
  MESSAGE(runs << " runs of 12 Balls values: the same balls as the last value alone, and on "
                  "the audio thread the same events, bit for bit");
}

TEST_CASE("B7.9 placed and thrown balls saved and restored bit for bit, spare ones too") {
  std::mt19937_64 rng(5);
  std::uniform_int_distribution<int> d(0, 12);
  int with_spares = 0;
  for (int k = 0; k < 200; ++k) {
    auto s = with_singles(rng, d(rng), 1 + d(rng));
    if (k % 3 == 0) {
      place_balls(s, 1 + d(rng) % 4); // some out of play
    }
    with_spares += s.spare_singles.empty() ? 0 : 1;
    const std::string text = setup_to_json(s);
    LiveSetup back;
    SetupLoadReport report;
    REQUIRE(parse_setup_json(text, back, report));
    CHECK(report.notes.empty());
    CHECK(back.line_count == s.line_count);
    REQUIRE(same_balls(back.balls, s.balls));
    REQUIRE(back.spare_singles.size() == s.spare_singles.size());
    for (std::size_t i = 0; i < s.spare_singles.size(); ++i) {
      REQUIRE(same_place(back.spare_singles[i], s.spare_singles[i]));
    }
    CHECK(setup_to_json(back) == text);
  }
  MESSAGE("200 setups (" << with_spares << " with single balls out of play): read back bit for bit");
  // Restored, it plays the same MIDI.
  auto s = with_singles(rng, 4, 5);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(setup_to_json(s), back, report));
  const auto a = play(s, 30.0);
  const auto b = play(back, 30.0);
  CHECK(a.note_on > 30);
  CHECK(same_emits(a.emits, b.emits));
  MESSAGE("4 on the line + 5 single, 30 s: " << a.note_on << " note-ons; restored the same: "
                                             << std::string(same_emits(a.emits, b.emits) ? "yes" : "no"));
}

TEST_CASE("B7.9 thrown balls replayed twice give the same MIDI, bit for bit") {
  std::mt19937_64 rng(3);
  for (const bool lock : {false, true}) {
    auto s = with_singles(rng, 4, 6);
    s.tempo.lock = lock;
    s.tempo.fall_beats = 1.0;
    const auto a = play(s, 60.0);
    const auto b = play(s, 60.0);
    CHECK(a.note_on > 60);
    CHECK(same_emits(a.emits, b.emits));
    MESSAGE(std::string(lock ? "Tempo lock" : "Free") << ", 4 on the line + 6 single (thrown), 60 s: "
                                           << a.note_on << " note-ons; twice the same: "
                                           << std::string(same_emits(a.emits, b.emits) ? "yes" : "no"));
  }
}

TEST_CASE("B7.9 a version 8 setup reads hand-placed balls as single: Mirrored run as before") {
  const auto texts = factory_preset_texts();
  for (const char* name : {"Mirrored run", "Figures", "Pendulum"}) {
    const std::string shown(name);
    CAPTURE(shown);
    std::string v9;
    for (const auto& t : texts) {
      if (std::string(t.file).find(name) != std::string::npos) v9 = std::string(t.json);
    }
    REQUIRE(!v9.empty());
    // As written before B7.9: version 8, the line's count the balls', no flag.
    std::string v8 = v9;
    const auto swap = [&](const std::string& from, const std::string& to) {
      for (auto at = v8.find(from); at != std::string::npos; at = v8.find(from, at + to.size())) {
        v8.replace(at, from.size(), to);
      }
    };
    swap("\"version\": 9", "\"version\": 8");
    swap(",\n   \"single\": true", "");
    LiveSetup now, old;
    SetupLoadReport r9, r8;
    REQUIRE(parse_setup_json(v9, now, r9));
    swap("\"count\": 0", "\"count\": " + std::to_string(now.balls.size()));
    REQUIRE(v8.find("single") == std::string::npos);
    REQUIRE(parse_setup_json(v8, old, r8));
    CHECK(r8.version == 8);
    CHECK(old.line_count == now.line_count);
    REQUIRE(same_balls(old.balls, now.balls));
    const auto a = play(now, 30.0);
    const auto b = play(old, 30.0);
    CHECK(same_emits(a.emits, b.emits));
    MESSAGE(std::string(name) << ": version 8 reads " << old.line_count << " on the line, "
                 << single_count(old) << " single; 30 s the same MIDI: "
                 << std::string(same_emits(a.emits, b.emits) ? "yes" : "no") << " (" << a.note_on
                 << " note-ons)");
  }
}

TEST_CASE("B7.9 the first flight drawn while throwing ends where the ball first strikes") {
  std::mt19937_64 rng(8);
  int checked = 0;
  double worst_digits = 0.0;
  for (int k = 0; k < 50; ++k) {
    const auto s = with_singles(rng, 0, 3);
    const int ball = k % 3;
    const auto f = first_flight(s, ball, s.gravity);
    // The same ball alone, played: its first event.
    LiveSetup one = s;
    one.balls = {s.balls[static_cast<std::size_t>(ball)]};
    one.balls[0].ball_id = 0;
    one.line_count = 0;
    LivePlayback pb;
    pb.reset(one);
    const auto evs = test::run_events(pb, 20.0, 0.05);
    if (evs.empty()) {
      CHECK_FALSE(f.hit);
      continue;
    }
    REQUIRE(f.hit);
    CHECK(same_bits(f.t, evs.front().t));
    // The place: the flight's own arithmetic at that time (x0 + vx t, in doubles: the product
    // rounded, then the sum) against the hit's (the search works the same sum out with more
    // digits and rounds once). The two can differ by the rounding of the product and of the
    // sum: under two last digits of the largest of the terms and the place (measured on these
    // throws: 0.93 of one at most).
    const auto& init = s.balls[static_cast<std::size_t>(ball)].init;
    const double digit =
        std::numeric_limits<double>::epsilon() *
        std::max({std::abs(init.x0), std::abs(init.vx * f.t), std::abs(evs.front().s)});
    const double off = std::abs(f.at.x - evs.front().s);
    CHECK(off <= 2.0 * digit);
    worst_digits = std::max(worst_digits, digit > 0.0 ? off / digit : 0.0);
    ++checked;
  }
  MESSAGE(checked << " throws: the drawn flight ends at the first hit's time, bit for bit, and at "
                     "its place within "
                  << worst_digits << " of a last digit");
}

TEST_CASE("Independent ball lines keep their placement through edits, saves and live restarts") {
  auto s = make_default_live_setup();
  CHECK(change_line_balls(s, 0, -1) == BallEditResult::LastBall);
  REQUIRE(add_ball_line(s, {-3, 5}, {1, 4}) == BallEditResult::Done);
  REQUIRE(change_line_balls(s, 1, 1) == BallEditResult::Done);
  REQUIRE(add_ball_line(s, {2, 6}, {4, 6}) == BallEditResult::Done);
  REQUIRE(s.balls.size() == 4);
  CHECK(s.balls[0].init.x0 == 0.0);
  CHECK(s.balls[1].init.x0 == -3.0);
  CHECK(s.balls[2].init.y0 == 4.0);
  CHECK(s.balls[3].init.x0 == 3.0);
  int b = -1;
  REQUIRE(take_off_line(s, 2, {0, 3}, b) == BallEditResult::Done);
  CHECK(s.ballLine(1).count == 1);
  CHECK(s.balls[1].init.x0 == -3.0); // stays where it was, at line 1's start
  REQUIRE(return_to_line(s, b, 2, 1.0) == BallEditResult::Done);
  CHECK(s.ballLine(2).count == 2);
  CHECK(s.balls[2].init.x0 == 3.0); // stays in the middle
  CHECK(s.balls[3].init.x0 == 4.0);
  s.setLineEnd(1, 0, {-1, 6});
  CHECK(s.balls[1].init.x0 == -1.0); // moves with the line's end it sits on
  CHECK(s.balls[1].init.y0 == 6.0);
  CHECK(s.balls[2].init.y0 == 6.0);

  LivePlayback pb;
  pb.reset(s);
  const auto origin = s;
  for (int n : {1, 2, 3, 4, 100, 4}) {
    place_balls(s, n);
    pb.restart_with(s.gravity, n);
    REQUIRE(pb.ball_count() == n);
    auto at_n = origin; // as the processor places them: from the whole setup
    place_balls(at_n, n);
    for (int i = 0; i < n; ++i) {
      const auto init = pb.debug_ball(i).init;
      CHECK(same_bits(init.x0, at_n.balls[static_cast<std::size_t>(i)].init.x0));
      CHECK(same_bits(init.y0, at_n.balls[static_cast<std::size_t>(i)].init.y0));
    }
    const auto text = setup_to_json(s);
    SetupLoadReport report;
    LiveSetup back;
    REQUIRE(parse_setup_json(text, back, report));
    CHECK(report.notes.empty());
    CHECK(setup_to_json(back) == text);
    if (n == 100) {
      CHECK(change_line_balls(s, 0, 1) == BallEditResult::Full);
      CHECK(add_ball_line(s, {0, 0}, {1, 1}) == BallEditResult::Full);
    }
  }
  CHECK(s.ballLine(0).count == 1);
  CHECK(s.ballLine(2).count == 2);
  REQUIRE(change_line_balls(s, 1, -1) == BallEditResult::Done);
  REQUIRE(s.lineCount() == 2);
  CHECK(s.ballLine(1).count == 2);
  CHECK(s.balls[1].init.x0 == 2.0);
  REQUIRE(take_off_line(s, 0, {3, 4}, b) == BallEditResult::Done);
  REQUIRE(throw_single(s, b, {1, 2}) == BallEditResult::Done);
  reset_balls(s);
  REQUIRE(s.lineCount() == 1);
  CHECK(s.line_count == 3);
  CHECK(single_count(s) == 0);
  auto want = make_default_live_setup();
  place_balls(want, 3);
  CHECK(same_balls(s.balls, want.balls));
}

TEST_CASE("Ball gravity and shift follow the ball through line edits and saved state") {
  auto s = test::make_bowl(3, 10.0);
  const BallMotion motion{-0.375, 12.5};
  s.balls[1].motion = motion;
  s.setLineEnd(0, 0, {-4, 6});
  CHECK(s.balls[1].motion == motion);
  int b = -1;
  REQUIRE(take_off_line(s, 1, {1, 5}, b) == BallEditResult::Done);
  CHECK(s.balls[0].motion == BallMotion{});
  CHECK(s.balls[1].motion == BallMotion{});
  CHECK(s.balls[b].motion == motion);
  REQUIRE(add_ball_line(s, {-3, 4}, {3, 4}) == BallEditResult::Done);
  s.balls[2].motion.shift_beats = 0.25;
  REQUIRE(change_line_balls(s, 0, 1) == BallEditResult::Done);
  CHECK(s.balls[3].motion.shift_beats == 0.25);
  CHECK(s.balls[4].motion == motion);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(setup_to_json(s), back, report));
  CHECK(report.notes.empty());
  CHECK(back.balls[3].motion.shift_beats == 0.25);
  CHECK(back.balls[4].motion == motion);
  REQUIRE(return_to_line(back, 4, 0, 1.0) == BallEditResult::Done);
  CHECK(back.balls[3].motion == motion);
  CHECK(back.balls[4].motion.shift_beats == 0.25);
  reset_balls(back);
  for (const auto& ball : back.balls) CHECK(ball.motion == BallMotion{});
}

TEST_CASE("Ball max velocity follows the ball through line edits and saved state, no own clock") {
  auto s = test::make_bowl(3, 10.0);
  s.balls[1].motion.velocity_max = 40;
  CHECK_FALSE(s.balls[1].motion.own_clock());
  s.setLineEnd(0, 0, {-4, 6});
  CHECK(s.balls[1].motion.velocity_max == 40);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(setup_to_json(s), back, report));
  CHECK(report.notes.empty());
  CHECK(back.balls[1].motion.velocity_max == 40);
  CHECK(back.balls[0].motion.velocity_max == 127);
  int b = -1;
  REQUIRE(take_off_line(back, 1, {1, 5}, b) == BallEditResult::Done);
  CHECK(back.balls[b].motion.velocity_max == 40);
  LivePlayback pb;
  pb.reset(back);
  const auto caps = pb.velocity_caps();
  REQUIRE(static_cast<int>(caps.size()) == static_cast<int>(back.balls.size()));
  for (const auto& ball : back.balls) {
    CHECK(caps[static_cast<std::size_t>(ball.ball_id)] == ball.motion.velocity_max);
  }
  // A saved value out of range is brought into it (as notes.velocity_max); one that is not a
  // whole number is refused with a note.
  const auto with = [&](const std::string& value, LiveSetup& out, SetupLoadReport& rep) {
    auto json = setup_to_json(s);
    const auto at = json.find("\"velocity_max\": 40");
    REQUIRE(at != std::string::npos);
    json.replace(at, 18, "\"velocity_max\": " + value);
    REQUIRE(parse_setup_json(json, out, rep));
  };
  LiveSetup bad;
  SetupLoadReport bad_report;
  with("400", bad, bad_report);
  CHECK(bad.balls[1].motion.velocity_max == 127);
  with("0", bad, bad_report);
  CHECK(bad.balls[1].motion.velocity_max == 1);
  with("12.5", bad, bad_report);
  CHECK(bad.balls[1].motion.velocity_max == 127);
  CHECK_FALSE(bad_report.notes.empty());
}

TEST_CASE("Automated ball counts restore motion on each line") {
  auto s = test::make_bowl(2, 10.0);
  REQUIRE(add_ball_line(s, {-3, 5}, {3, 5}) == BallEditResult::Done);
  s.balls[0].motion.gravity = 7.0;
  s.balls[1].motion.gravity = 8.0;
  s.balls[2].motion.gravity = 9.0;
  LivePlayback pb;
  pb.reset(s);
  pb.restart_with(11.0, 1);
  CHECK(pb.motion(0, 0).gravity == 9.0);
  pb.restart_with(11.0, 4);
  CHECK(pb.motion(0, 0).gravity == 7.0);
  CHECK(pb.motion(1, 0).gravity == 8.0);
  CHECK(pb.motion(2, 0).gravity == 11.0);
  CHECK(pb.motion(3, 0).gravity == 9.0);
}

TEST_CASE("A line ball placed freely on its line: the others stay, the line's ends carry it, it snaps back to its slot") {
  auto s = test::make_bowl(5, 10.0); // a level line, -5 … 5: arranged at -5, -2.5, 0, 2.5, 5
  const auto before = s;
  const BallLine line{s.line_p0, s.line_p1, 5};
  // Ball 1 slid along its line to 0.4 (off and back on, as the editor's drag does).
  int b = -1;
  REQUIRE(take_off_line(s, 1, {0.0, 3.0}, b) == BallEditResult::Done);
  REQUIRE(return_to_line(s, b, 0, 0.4) == BallEditResult::Done);
  check_shape(s);
  CHECK(s.line_count == 5);
  CHECK(same_bits(s.balls[1].init.x0, line.at(0.4).x)); // its rank kept: between 0 and 0.5
  for (int i : {0, 2, 3, 4}) CHECK(same_place(s.balls[i], before.balls[i]));
  CHECK(same_bits(line_spot(s, 1), 0.4));
  // Moved past a neighbour: it takes its rank by spot, the others still where they were.
  REQUIRE(take_off_line(s, 1, {0.0, 3.0}, b) == BallEditResult::Done);
  REQUIRE(return_to_line(s, b, 0, 0.9) == BallEditResult::Done);
  check_shape(s);
  CHECK(same_bits(s.balls[3].init.x0, line.at(0.9).x));
  CHECK(same_place(s.balls[1], before.balls[2]));
  CHECK(same_place(s.balls[2], before.balls[3]));
  CHECK(same_place(s.balls[4], before.balls[4]));
  // The line's end moved: every ball keeps its fraction of the way.
  s.setLineEnd(0, 1, {7.0, 9.0});
  check_shape(s);
  const BallLine moved{s.line_p0, s.line_p1, 5};
  CHECK(same_bits(s.balls[3].init.x0, moved.at(0.9).x));
  CHECK(same_bits(s.balls[3].init.y0, moved.at(0.9).y));
  CHECK(same_bits(s.balls[1].init.x0, moved.at(0.5).x));
  // Saved and read back: each spot as it was.
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(setup_to_json(s), back, report));
  CHECK(report.notes.empty());
  CHECK(same_balls(back.balls, s.balls));
  for (std::size_t i = 0; i < s.balls.size(); ++i) {
    CHECK(same_bits(back.balls[i].motion.line_t, s.balls[i].motion.line_t));
  }
  // Back to where it came from (its slot, which the others leave it): the line arranged again,
  // every spot forgotten, so a count change spreads it evenly as before.
  s = before;
  REQUIRE(take_off_line(s, 1, {0.0, 3.0}, b) == BallEditResult::Done);
  const double slot = return_arranged_spot(s, 0, 0.27);
  CHECK(slot == 0.25);
  REQUIRE(return_to_line(s, b, 0, slot) == BallEditResult::Done);
  CHECK(same_balls(s.balls, before.balls));
  for (const auto& ball : s.balls) CHECK(ball.motion.line_t < 0.0);
  REQUIRE(change_line_balls(s, 0, 1) == BallEditResult::Done);
  auto six = test::make_bowl(6, 10.0);
  CHECK(same_balls(s.balls, six.balls));
  // A count change keeps a ball's own spot; the arranged ones spread around it.
  REQUIRE(take_off_line(s, 0, {0.0, 3.0}, b) == BallEditResult::Done);
  REQUIRE(return_to_line(s, b, 0, 0.1) == BallEditResult::Done);
  const auto spots = s;
  REQUIRE(change_line_balls(s, 0, -1) == BallEditResult::Done);
  CHECK(same_place(s.balls[0], spots.balls[0]));
  // Balls lowered and raised on the audio thread: the spot comes back with its slot.
  LivePlayback pb;
  pb.reset(spots);
  pb.restart_with(spots.gravity, 2);
  pb.restart_with(spots.gravity, 6);
  for (int i = 0; i < 6; ++i) {
    CHECK(same_bits(pb.debug_ball(i).init.x0, spots.balls[static_cast<std::size_t>(i)].init.x0));
  }
  // A spot that is no fraction of the line is refused with a note: the ball arranged.
  auto json = setup_to_json(spots);
  const auto at = json.find("\"line_t\": ");
  REQUIRE(at != std::string::npos);
  json.insert(at + 10, "4");
  LiveSetup bad;
  SetupLoadReport bad_report;
  REQUIRE(parse_setup_json(json, bad, bad_report));
  CHECK(bad.balls[0].motion.line_t < 0.0);
  CHECK_FALSE(bad_report.notes.empty());
}

TEST_CASE("A ball line removed takes its balls with it; single balls and other lines stay") {
  auto s = make_default_live_setup(); // line 0: one ball in the middle
  CHECK(remove_ball_line(s, 0) == BallEditResult::LastLine);
  CHECK(remove_ball_line(s, 3) == BallEditResult::Unchanged);
  REQUIRE(add_ball_line(s, {-3, 5}, {1, 4}) == BallEditResult::Done);
  REQUIRE(change_line_balls(s, 1, 2) == BallEditResult::Done); // line 1: 3 balls
  REQUIRE(add_ball_line(s, {2, 6}, {4, 6}) == BallEditResult::Done); // line 2: 1 ball
  int single = -1;
  REQUIRE(take_off_line(s, 0, {-2, 3}, single) == BallEditResult::Done);
  REQUIRE(throw_single(s, single, {1, 2}) == BallEditResult::Done);
  s.balls[1].motion.velocity_max = 40; // line 1's middle ball
  s.balls[3].motion.shift_beats = 0.5; // line 2's ball
  REQUIRE(s.lineCount() == 3);
  REQUIRE(s.ballLine(0).count == 0);
  REQUIRE(s.balls.size() == 5);
  const auto before = s;

  SUBCASE("an extra line: its balls go, the rest bit for bit") {
    REQUIRE(remove_ball_line(s, 1) == BallEditResult::Done);
    REQUIRE(s.lineCount() == 2);
    CHECK(s.line_count == 1);
    REQUIRE(s.balls.size() == 2);
    CHECK(s.ballLine(1).p0.x == 2.0);
    CHECK(same_bits(s.balls[0].init.x0, before.balls[3].init.x0));
    CHECK(s.balls[0].motion == before.balls[3].motion);
    CHECK(s.balls[1].single);
    CHECK(same_bits(s.balls[1].init.x0, -2.0));
    CHECK(same_bits(s.balls[1].init.vx, 1.0));
    CHECK(s.balls[1].ball_id == 1);
    CHECK(s.line_p0.x == before.line_p0.x); // the first line keeps its ends
  }
  SUBCASE("the first line: the next becomes first, with its ends and balls") {
    REQUIRE(change_line_balls(s, 0, 1) == BallEditResult::Done); // a ball on line 0 to remove
    const auto with = s;
    REQUIRE(with.balls.size() == 6);
    REQUIRE(remove_ball_line(s, 0) == BallEditResult::Done);
    REQUIRE(s.lineCount() == 2);
    CHECK(s.line_p0.x == -3.0);
    CHECK(s.line_p1.x == 1.0);
    CHECK(s.ballLine(0).count == 3);
    CHECK(s.ballLine(1).count == 1);
    REQUIRE(s.balls.size() == 5);
    for (int i = 0; i < 4; ++i) {
      CHECK(same_bits(s.balls[i].init.x0, with.balls[i + 1].init.x0));
      CHECK(same_bits(s.balls[i].init.y0, with.balls[i + 1].init.y0));
      CHECK(s.balls[i].motion == with.balls[i + 1].motion);
    }
    CHECK(s.balls[4].single);
    CHECK(same_bits(s.balls[4].init.y0, 3.0));
  }
  SUBCASE("every line but the last removed, then it stays") {
    REQUIRE(remove_ball_line(s, 2) == BallEditResult::Done);
    REQUIRE(remove_ball_line(s, 0) == BallEditResult::Done); // empty: no ball goes
    REQUIRE(s.lineCount() == 1);
    CHECK(s.ballLine(0).count == 3);
    CHECK(s.balls.size() == 4);
    CHECK(remove_ball_line(s, 0) == BallEditResult::LastLine);
  }
  SUBCASE("no ball would be left: the line stays") {
    auto t = make_default_live_setup();
    REQUIRE(add_ball_line(t, {-3, 5}, {1, 4}) == BallEditResult::Done);
    REQUIRE(change_line_balls(t, 0, -1) == BallEditResult::Done); // line 0 empty
    CHECK(remove_ball_line(t, 1) == BallEditResult::LastBall);
    CHECK(t.lineCount() == 2);
    CHECK(remove_ball_line(t, 0) == BallEditResult::Done);
    CHECK(t.lineCount() == 1);
    CHECK(t.balls.size() == 1);
  }

  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(setup_to_json(s), back, report));
  CHECK(report.notes.empty());
  CHECK(setup_to_json(back) == setup_to_json(s));
}
