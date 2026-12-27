// SPDX-License-Identifier: GPL-3.0-only
// A note zone's note set by hand (the user: "double click on a note (D3...) and set that note
// manually"): the zone plays the note typed, on both sides of the centre; it moves with the key
// (Root, Transpose) but not with the scale or Range; typed back to the scale's note it is the
// scale's again; it is saved with the setup (written only when some are set) and heard from the
// next hits when changed while running.
#include "live_playback.hpp"
#include "pitch_map.hpp"
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace bounce::plugin;

TEST_CASE("Zone notes: a zone plays the note set by hand, mirrored") {
  PitchMap m{}; // C3 major, 2 octaves: 15 zones, W = 6
  const int n = zone_count(m);
  REQUIRE(n == 15);
  CHECK(zone_pitch(m, 3) == 53); // F3
  const PitchMap d = with_zone_note(m, 3, 50); // D3
  CHECK(zone_note_set(d, 3));
  CHECK(zone_pitch(d, 3) == 50);
  CHECK(zone_scale_pitch(d, 3) == 53);
  for (int z = 0; z < n; ++z) {
    if (z != 3) {
      CHECK(zone_pitch(d, z) == zone_pitch(m, z)); // the others as they were
      CHECK_FALSE(zone_note_set(d, z));
    }
  }
  // Both sides of the centre play it (the note depends on |x| only).
  const double mid = 0.5 * (zone_lower_bound(m.field_half_width, n, 3) +
                            zone_lower_bound(m.field_half_width, n, 4));
  CHECK(position_pitch(d, mid) == 50);
  CHECK(position_pitch(d, -mid) == 50);
  // Typed back to the scale's note, or cleared: the scale's again.
  CHECK_FALSE(zone_note_set(with_zone_note(d, 3, 53), 3));
  CHECK(with_zone_note(d, 3, -1) == m);
  // A zone outside the table, or a note outside MIDI's: nothing set.
  CHECK(with_zone_note(m, -1, 50) == m);
  CHECK(with_zone_note(m, kMaxZones, 50) == m);
  CHECK(with_zone_note(m, 3, 128) == m);
}

TEST_CASE("Zone notes: they move with the key, not with the scale or Range") {
  PitchMap m{};
  m = with_zone_note(m, 2, 62); // zone 2 (E3 in C major) plays D4
  PitchMap up = m;
  up.root = 50; // D3
  CHECK(zone_pitch(up, 2) == 64);
  up.transpose = -3;
  CHECK(zone_pitch(up, 2) == 61);
  PitchMap minor = m;
  minor.scale = ScaleKind::Minor;
  minor.range_octaves = 1;
  CHECK(zone_pitch(minor, 2) == 62);
  // Kept by zone past the zone count: back when the Range brings the zone back.
  PitchMap top = with_zone_note(PitchMap{}, 14, 40);
  top.range_octaves = 1; // 8 zones
  CHECK(zone_count(top) == 8);
  top.range_octaves = 2;
  CHECK(zone_pitch(top, 14) == 40);
  // Folded into 0 … 127 by octaves, as the scale's notes are.
  PitchMap high = with_zone_note(PitchMap{}, 1, 120);
  high.transpose = 12; // 132: an octave down
  CHECK(zone_pitch(high, 1) == 120);
  // An offset out of range (a hand-written setup) is clamped by sanitized().
  PitchMap wild{};
  wild.zone_notes[5] = 30000;
  CHECK(sanitized(wild).zone_notes[5] == kMaxZoneNoteOffset);
}

TEST_CASE("Zone notes: the custom scale's keys still start on the Root") {
  // Zone 0 set by hand must not move the Root the scale is counted from.
  PitchMap m{};
  m.scale = ScaleKind::Custom;
  m = with_zone_note(m, 0, 55);
  CHECK(zone_pitch(m, 0) == 55);
  CHECK(fold_into_midi_range(sounding_root(m)) == 48);
  CHECK(zone_pitch(m, 1) == 49); // chromatic custom mask: C#3
}

TEST_CASE("Zone notes: carried by the live values") {
  PitchMap m = with_zone_note(PitchMap{}, 4, 70);
  const PitchParams p = pitch_params_of(m);
  CHECK(p.zone_notes == m.zone_notes);
  CHECK(with_pitch_params(PitchMap{}, p).zone_notes == m.zone_notes);
}

TEST_CASE("Zone notes: saved with the setup") {
  LiveSetup s = make_default_live_setup();
  const auto plain = setup_to_json(s);
  CHECK(plain.find("zone_notes") == std::string::npos); // none set: not written
  s.pitch = with_zone_note(s.pitch, 3, 50);
  s.pitch = with_zone_note(s.pitch, 9, 79);
  const auto text = setup_to_json(s);
  CHECK(text.find(R"(, "zone_notes": [[3, 2], [9, 31]]})") != std::string::npos);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(text, back, report));
  CHECK(report.notes.empty());
  CHECK(back.pitch.zone_notes == s.pitch.zone_notes);
  CHECK(zone_pitch(back.pitch, 3) == 50);
  CHECK(setup_to_json(back) == text);
  // Unusable: noted, none kept.
  for (const char* bad : {R"([[3, 2], [99, 1]])", R"([[3]])", R"([[3, 2.5]])", R"(3)",
                          R"([[-1, 0]])", R"([[3, 9999]])"}) {
    std::string t = text;
    const auto at = t.find("[[3, 2], [9, 31]]");
    t.replace(at, std::string("[[3, 2], [9, 31]]").size(), bad);
    REQUIRE(parse_setup_json(t, back, report));
    CHECK(back.pitch.zone_notes == kNoZoneNotes);
    CHECK_FALSE(report.notes.empty());
  }
}

namespace {

struct ParamsSource final : RtParamSource {
  RtParamValues v{};
  RtParamValues read() const noexcept override { return v; }
};

// `setup` from Run on, its pitch values changed to `after` at `switch_s` (as the processor's
// atomics are: read at the next block).
std::vector<MidiEmit> play_switch(const LiveSetup& setup, const PitchParams& after,
                                  double switch_s, double seconds) {
  constexpr double kSr = 48000.0;
  constexpr int kN = 64;
  static MidiEmitBuffer out;
  ParamsSource src;
  src.v.has_pitch = true;
  src.v.pitch = pitch_params_of(setup.pitch);
  src.v.run = true;
  src.v.gravity = setup.gravity;
  src.v.ball_count = static_cast<int>(setup.balls.size());
  src.v.notes = setup.notes;
  RtEngine engine(setup);
  engine.load(setup, false);
  engine.bind_params(&src);
  std::vector<MidiEmit> all;
  const int blocks = static_cast<int>(seconds * kSr / kN);
  for (int b = 0; b < blocks; ++b) {
    if (static_cast<double>(b) * kN / kSr >= switch_s) {
      src.v.pitch = after;
    }
    engine.process(kN, kSr, out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
}

} // namespace

TEST_CASE("Zone notes: set while running, heard from the next hits") {
  LiveSetup s = make_default_live_setup();
  s.curve.segments[0].control[0] = {-7.0, 0.0};
  s.curve.segments[0].control[1] = {-3.5, 0.0};
  s.curve.segments[0].control[2] = {0.0, 0.0};
  s.curve.segments[1].control[1] = {3.5, 0.0};
  s.curve.segments[1].control[2] = {7.0, 0.0};
  sync_shared_controls(s);
  recompute_domain(s);
  s.pitch.field_fit = false;
  s.pitch.field_half_width = 6.0;
  s.balls.clear();
  for (int i = 0; i < 6; ++i) {
    LiveBallSpec b{};
    b.ball_id = i;
    b.init.x0 = -5.0 + 2.0 * i;
    b.init.y0 = 2.0 + 0.4 * i;
    b.init.g = s.gravity;
    s.balls.push_back(b);
  }
  s.line_count = 6;
  const PitchMap m = sanitized(s.pitch);
  const int n = zone_count(m);
  // Every zone a ball lands in plays D#2 by hand: then every note after the switch is D#2.
  PitchMap all_hand = m;
  for (int z = 0; z < n; ++z) {
    all_hand = with_zone_note(all_hand, z, 39);
  }
  const double sw = 1.5;
  const auto before = play_switch(s, pitch_params_of(m), 1e9, 3.0);
  const auto run = play_switch(s, pitch_params_of(all_hand), sw, 3.0);
  REQUIRE(run.size() == before.size());
  int ons_after = 0;
  for (std::size_t i = 0; i < run.size(); ++i) {
    CHECK(test::same_bits(run[i].t, before[i].t)); // the balls move as before
    if (run[i].kind != MidiEmitKind::NoteOn) {
      continue;
    }
    if (run[i].t >= sw) {
      ++ons_after;
      CHECK(run[i].pitch == 39);
    } else {
      CHECK(run[i].pitch == before[i].pitch);
    }
  }
  CHECK(ons_after > 0);
}
