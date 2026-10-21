// SPDX-License-Identifier: GPL-3.0-only
// B2.2: the Position pitch (D32, PITCH_MAP.md) played by the audio thread (RtEngine, which
// processBlock calls), not only computed.
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

using bounce::plugin::LiveSetup;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::MidiEmitKind;
using bounce::plugin::PitchSource;
using bounce::plugin::RtEngine;
using bounce::plugin::test::same_bits;

namespace {

std::vector<MidiEmit> play(const LiveSetup& setup, double seconds, int n, double sr) {
  static MidiEmitBuffer out;
  RtEngine engine(setup);
  engine.load(setup, true);
  std::vector<MidiEmit> all;
  const int blocks = static_cast<int>(seconds * sr / n);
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

// Note-ons per ball id, in order.
std::map<int, std::vector<MidiEmit>> ons_by_ball(const std::vector<MidiEmit>& emits) {
  std::map<int, std::vector<MidiEmit>> by;
  for (const auto& e : emits) {
    if (e.kind == MidiEmitKind::NoteOn) {
      by[e.ball_id].push_back(e);
    }
  }
  return by;
}

// Every note-off follows a note-on of the same ball and pitch (none stuck, none stray).
bool offs_match_ons(const std::vector<MidiEmit>& emits) {
  std::map<int, int> sounding; // ball → pitch, −1 when silent
  for (const auto& e : emits) {
    auto it = sounding.find(e.ball_id);
    if (e.kind == MidiEmitKind::NoteOn) {
      if (it != sounding.end() && it->second >= 0) {
        return false; // the previous note was not ended first
      }
      sounding[e.ball_id] = e.pitch;
    } else {
      if (it == sounding.end() || it->second != e.pitch) {
        return false;
      }
      it->second = -1;
    }
  }
  return true;
}

// A flat line at y = 0 over [−7, 7] (two quadratics, symmetric about x = 0).
LiveSetup flat_line() {
  LiveSetup s = bounce::plugin::make_default_live_setup();
  s.curve.segments[0].control[0] = {-7.0, 0.0};
  s.curve.segments[0].control[1] = {-3.5, 0.0};
  s.curve.segments[0].control[2] = {0.0, 0.0};
  s.curve.segments[1].control[1] = {3.5, 0.0};
  s.curve.segments[1].control[2] = {7.0, 0.0};
  bounce::plugin::sync_shared_controls(s);
  bounce::plugin::recompute_domain(s);
  return s;
}

} // namespace

TEST_CASE("B2.2 a C-major Range of 2 octaves sounds as written") {
  // One ball dropped straight onto each zone's middle, on both sides: every hit lands at the
  // ball's x, so each ball plays its zone's note at every bounce.
  LiveSetup s = flat_line();
  const auto& m = s.pitch; // the default: Position, C3 major, 2 octaves, W = 6
  REQUIRE(m.source == PitchSource::Position);
  const int n_zones = bounce::plugin::zone_count(m);
  REQUIRE(n_zones == 15);
  const std::vector<int> written{48, 50, 52, 53, 55, 57, 59, 60, 62, 64, 65, 67, 69, 71, 72};
  s.balls.clear();
  for (int z = 0; z < n_zones; ++z) {
    for (int side = 0; side < 2; ++side) {
      bounce::plugin::LiveBallSpec b{};
      b.ball_id = static_cast<int>(s.balls.size());
      const double x = (static_cast<double>(z) + 0.5) * m.field_half_width / n_zones;
      b.init.x0 = side == 0 ? x : -x;
      b.init.y0 = 3.0;
      b.init.g = s.gravity;
      s.balls.push_back(b);
    }
  }
  s.line_count = static_cast<int>(s.balls.size());

  const auto emits = play(s, 6.0, 64, 48000.0);
  const auto by = ons_by_ball(emits);
  REQUIRE(by.size() == s.balls.size());
  int hits = 0;
  for (const auto& [id, ons] : by) {
    const int z = id / 2;
    for (const auto& e : ons) {
      CHECK(e.pitch == written[static_cast<std::size_t>(z)]);
      ++hits;
    }
  }
  CHECK(offs_match_ons(emits));
  MESSAGE("30 balls on zone middles, 6 s: " << hits << " note-ons, each its zone's note");

  // Classic still plays 60 + ball_id % 24 wherever the ball lands.
  s.pitch = bounce::plugin::classic_pitch_map();
  for (const auto& [id, ons] : ons_by_ball(play(s, 2.0, 64, 48000.0))) {
    for (const auto& e : ons) {
      CHECK(e.pitch == 60 + id % 24);
    }
  }
}

TEST_CASE("B2.2 a symmetric line with two mirrored balls plays the same notes on both sides") {
  // The default bowl, as the mirror snap (C-004-T4) leaves it: every control at x has its
  // twin at −x. Two balls on the default ball line, at x = −5 and x = 5.
  for (const int n_balls : {2, 4, 10}) {
    LiveSetup s = bounce::plugin::test::make_bowl(n_balls, 6.0);
    // Thrown inward, so they cross the zones (a straight drop would stay in one).
    for (auto& b : s.balls) {
      b.init.vx = b.init.x0 < 0.0 ? 1.3 : (b.init.x0 > 0.0 ? -1.3 : 0.0);
    }
    const auto emits = play(s, 20.0, 64, 48000.0);
    const auto by = ons_by_ball(emits);
    int pairs = 0;
    int notes = 0;
    int max_dt_samples = 0;
    std::map<int, int> used;
    for (int i = 0; i < n_balls / 2; ++i) {
      const int j = n_balls - 1 - i; // the mirror twin on the ball line
      REQUIRE(by.count(i) == 1);
      REQUIRE(by.count(j) == 1);
      const auto& a = by.at(i);
      const auto& b = by.at(j);
      CHECK(a.size() == b.size());
      const std::size_t common = std::min(a.size(), b.size());
      for (std::size_t k = 0; k < common; ++k) {
        CHECK(a[k].pitch == b[k].pitch);
        const long long da = std::llround(a[k].t * 48000.0);
        const long long db = std::llround(b[k].t * 48000.0);
        max_dt_samples = std::max(max_dt_samples, static_cast<int>(std::llabs(da - db)));
        ++used[a[k].pitch];
        ++notes;
      }
      ++pairs;
    }
    CHECK(offs_match_ons(emits));
    CHECK(used.size() >= 3); // the balls really travel across zones
    MESSAGE(n_balls << " balls, 20 s: " << pairs << " mirrored pairs, " << notes
                    << " notes each side, " << used.size()
                    << " distinct pitches, largest time gap between twins " << max_dt_samples
                    << " samples");
  }
}

TEST_CASE("B2.2 Position pitch replays bit-identically, whatever the block size") {
  LiveSetup s = bounce::plugin::test::make_bowl(40, 9.0);
  s.pitch.scale = bounce::plugin::ScaleKind::Pentatonic;
  s.pitch.range_octaves = 3;
  s.pitch.transpose = -5;
  const auto a = play(s, 15.0, 64, 48000.0);
  const auto b = play(s, 15.0, 64, 48000.0);
  CHECK(a.size() > 1000);
  CHECK(same_emits(a, b));

  // Other block sizes: the same notes at the same absolute samples (B1.4's window rule).
  auto absolute = [](const LiveSetup& setup, int n) {
    static MidiEmitBuffer out;
    RtEngine engine(setup);
    engine.load(setup, true);
    std::vector<std::pair<long long, MidiEmit>> all;
    const int blocks = static_cast<int>(15.0 * 48000.0 / n);
    for (int k = 0; k < blocks; ++k) {
      engine.process(n, 48000.0, out);
      for (const auto& e : out) {
        all.emplace_back(static_cast<long long>(k) * n + e.sample_offset, e);
      }
    }
    return all;
  };
  const auto r64 = absolute(s, 64);
  const auto r480 = absolute(s, 480);
  std::size_t same = 0;
  const std::size_t common = std::min(r64.size(), r480.size());
  for (std::size_t i = 0; i < common; ++i) {
    same += (r64[i].first == r480[i].first && r64[i].second.pitch == r480[i].second.pitch &&
             r64[i].second.kind == r480[i].second.kind)
                ? 1
                : 0;
  }
  // 15 s at 48 kHz is 720 000 samples: both cut into whole blocks (11 250 × 64, 1 500 × 480).
  CHECK(r64.size() == r480.size());
  CHECK(same == common);
  MESSAGE("40 balls, pentatonic, 3 octaves, transpose −5, 15 s: " << a.size()
                                                                   << " emits, twice the same");
}

TEST_CASE("B2.2 note names") {
  using bounce::plugin::note_name;
  CHECK(std::string(note_name(48).c_str()) == "C3");
  CHECK(std::string(note_name(60).c_str()) == "C4");
  CHECK(std::string(note_name(61).c_str()) == "C#4");
  CHECK(std::string(note_name(0).c_str()) == "C-1");
  CHECK(std::string(note_name(13).c_str()) == "C#0");
  CHECK(std::string(note_name(127).c_str()) == "G9");
  CHECK(std::string(note_name(-5).c_str()) == "C-1");
  CHECK(std::string(note_name(200).c_str()) == "G9");
}
