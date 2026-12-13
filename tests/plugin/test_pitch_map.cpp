// SPDX-License-Identifier: GPL-3.0-only
// B2.1: the pitch mapping as a contract (D32) — collision → note, −x and +x bit for bit,
// hits on zone boundaries, every scale, Classic, nothing invalid, the saved setup.
#include "plugin_test_util.hpp"

#include "live_playback.hpp"
#include "pitch_map.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

using bounce::core::events::CollisionEvent;
using bounce::plugin::PitchMap;
using bounce::plugin::PitchSource;
using bounce::plugin::ScaleKind;
using bounce::plugin::map_pitch;
using bounce::plugin::position_pitch;
using bounce::plugin::zone_count;
using bounce::plugin::zone_lower_bound;
using bounce::plugin::zone_of_x;

namespace {

CollisionEvent hit(double x, int ball_id = 0) {
  CollisionEvent ev{};
  ev.s = x;
  ev.ball_id = ball_id;
  ev.impact_speed = 10.0;
  return ev;
}

std::vector<int> scale_notes(ScaleKind k, int count) {
  PitchMap m{};
  m.scale = k;
  std::vector<int> out;
  for (int d = 0; d < count; ++d) {
    out.push_back(bounce::plugin::degree_semitones(bounce::plugin::scale_mask(m), d));
  }
  return out;
}

PitchMap random_map(std::mt19937_64& rng) {
  std::uniform_int_distribution<int> root(0, 127), scale(0, bounce::plugin::kScaleKindCount - 1),
      range(1, 4), transpose(-24, 24), mask(0, 0xFFF);
  std::uniform_real_distribution<double> lw(-3.0, 3.0);
  PitchMap m{};
  m.root = root(rng);
  m.scale = static_cast<ScaleKind>(scale(rng));
  m.custom_mask = static_cast<std::uint16_t>(mask(rng) | 1);
  m.range_octaves = range(rng);
  m.transpose = transpose(rng);
  m.field_half_width = std::pow(10.0, lw(rng)) * (1.0 + 1e-3 * lw(rng));
  if (rng() & 1) {
    m.source = PitchSource::Classic;
  }
  return m;
}

} // namespace

TEST_CASE("B2.1 scales: the semitones of each degree") {
  CHECK(scale_notes(ScaleKind::Major, 15) ==
        std::vector<int>{0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19, 21, 23, 24});
  CHECK(scale_notes(ScaleKind::Minor, 8) == std::vector<int>{0, 2, 3, 5, 7, 8, 10, 12});
  CHECK(scale_notes(ScaleKind::Pentatonic, 6) == std::vector<int>{0, 2, 4, 7, 9, 12});
  CHECK(scale_notes(ScaleKind::Dorian, 8) == std::vector<int>{0, 2, 3, 5, 7, 9, 10, 12});
  CHECK(scale_notes(ScaleKind::Chromatic, 13) ==
        std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
  PitchMap m{};
  m.scale = ScaleKind::Custom;
  m.custom_mask = (1u << 3) | (1u << 7); // the Root is added: 0 3 7
  CHECK(zone_count(m) == 2 * 3 + 1);
  CHECK(bounce::plugin::degree_semitones(bounce::plugin::scale_mask(m), 4) == 15);
  for (const auto& s : bounce::plugin::kScales) {
    ScaleKind k{};
    REQUIRE(bounce::plugin::scale_from_name(s.name, k));
    CHECK(k == s.kind);
  }
}

TEST_CASE("B2.1 collision -> note, default mapping (C3 major, 2 octaves, |x| to 6)") {
  const PitchMap m{}; // Position, root 48, major, 2 octaves, W = 6 → 15 zones of 0.4
  REQUIRE(zone_count(m) == 15);
  struct Row {
    double x;
    int note;
  };
  for (const Row r : {Row{0.0, 48}, Row{0.39, 48}, Row{0.41, 50}, Row{1.0, 52}, Row{2.5, 59},
                      Row{2.81, 60}, Row{5.61, 72}, Row{5.999, 72}, Row{6.0, 72}, Row{50.0, 72}}) {
    CAPTURE(r.x);
    CHECK(map_pitch(m, hit(r.x)) == r.note);
    CHECK(map_pitch(m, hit(-r.x)) == r.note);
  }
  // Pitch rises outward and never falls, from the Root at the centre to Root + 2 octaves.
  int last = -1;
  for (int i = 0; i <= 7000; ++i) {
    const int n = position_pitch(m, i * 1e-3);
    CHECK(n >= last);
    last = n;
  }
  CHECK(last == 72);
}

TEST_CASE("B2.1 -x and +x give the same note, bit for bit") {
  std::mt19937_64 rng(0xB21);
  std::uniform_real_distribution<double> u(-1.0, 1.0);
  long checked = 0;
  for (int mi = 0; mi < 200; ++mi) {
    const PitchMap m = bounce::plugin::sanitized(random_map(rng));
    const double w = m.field_half_width;
    for (int i = 0; i < 2000; ++i) {
      double x = u(rng) * w * 1.2;
      if (i % 7 == 0) {
        x = std::ldexp(u(rng), -1060); // subnormal
      }
      if (i == 0) {
        x = 0.0;
      }
      const int a = map_pitch(m, hit(x, i));
      const int b = map_pitch(m, hit(-x, i));
      REQUIRE(a == b);
      CHECK(zone_of_x(x, w, zone_count(m)) == zone_of_x(-x, w, zone_count(m)));
      ++checked;
    }
    CHECK(map_pitch(m, hit(0.0)) == map_pitch(m, hit(-0.0)));
  }
  MESSAGE("mirror pairs checked: " << checked);
}

TEST_CASE("B2.1 a hit on a zone boundary plays the zone outward of it") {
  SUBCASE("boundaries exact in binary: W = 15, 15 zones of width 1") {
    PitchMap m{};
    m.field_half_width = 15.0;
    REQUIRE(zone_count(m) == 15);
    for (int i = 1; i < 15; ++i) {
      const double b = static_cast<double>(i);
      CHECK(zone_of_x(b, 15.0, 15) == i);
      CHECK(zone_of_x(-b, 15.0, 15) == i);
      CHECK(zone_of_x(std::nextafter(b, 0.0), 15.0, 15) == i - 1);
      CHECK(zone_lower_bound(15.0, 15, i) == b);
      CHECK(position_pitch(m, b) > position_pitch(m, std::nextafter(b, 0.0)));
    }
    CHECK(zone_of_x(15.0, 15.0, 15) == 14); // the edge itself: top zone
  }
  SUBCASE("any width: the edge zone_lower_bound gives is the rule's own") {
    std::mt19937_64 rng(0xB0B);
    long edges = 0;
    for (int mi = 0; mi < 300; ++mi) {
      const PitchMap m = bounce::plugin::sanitized(random_map(rng));
      const int n = zone_count(m);
      const double w = m.field_half_width;
      double prev = 0.0;
      for (int z = 1; z < n; ++z) {
        const double b = zone_lower_bound(w, n, z);
        REQUIRE(b > prev);
        CHECK(zone_of_x(b, w, n) == z);
        CHECK(zone_of_x(-b, w, n) == z);
        CHECK(zone_of_x(std::nextafter(b, 0.0), w, n) == z - 1);
        CHECK(zone_of_x(-std::nextafter(b, 0.0), w, n) == z - 1);
        // Within a few ulps of z·W/N, the plain edge.
        CHECK(std::abs(b - z * w / n) <= 4.0 * std::numeric_limits<double>::epsilon() * w);
        prev = b;
        ++edges;
      }
    }
    MESSAGE("boundaries checked: " << edges);
  }
}

TEST_CASE("B2.1 Classic keeps the C-003-T1 rule, wherever the ball lands") {
  const auto m = bounce::plugin::classic_pitch_map();
  for (int id = 0; id < 100; ++id) {
    for (double x : {-5.0, 0.0, 0.4, 3.3}) {
      CHECK(map_pitch(m, hit(x, id)) == 60 + id % 24);
    }
  }
}

TEST_CASE("B2.1 nothing is invalid: every input gives a note in 0..127, in key") {
  std::mt19937_64 rng(0x127);
  const double nasty[] = {std::numeric_limits<double>::quiet_NaN(),
                          std::numeric_limits<double>::infinity(),
                          -std::numeric_limits<double>::infinity(),
                          std::numeric_limits<double>::max(),
                          std::numeric_limits<double>::denorm_min(),
                          1e300,
                          -0.0};
  for (int mi = 0; mi < 500; ++mi) {
    PitchMap m = bounce::plugin::sanitized(random_map(rng));
    m.source = PitchSource::Position;
    const auto mask = bounce::plugin::scale_mask(m);
    for (double x : nasty) {
      const int n = position_pitch(m, x);
      CHECK(n >= 0);
      CHECK(n <= 127);
      const int rel = ((n - m.root - m.transpose) % 12 + 12) % 12;
      CHECK(((mask >> rel) & 1u) == 1u);
    }
    // Non-finite x plays the Root (zone 0).
    CHECK(position_pitch(m, std::nan("")) == bounce::plugin::zone_pitch(m, 0));
  }
  // A width that is not finite and > 0 plays zone 0, and sanitized() restores the default.
  for (double w : {0.0, -1.0, std::nan(""), std::numeric_limits<double>::infinity()}) {
    CHECK(zone_of_x(3.0, w, 15) == 0);
    PitchMap m{};
    m.field_half_width = w;
    CHECK(bounce::plugin::sanitized(m).field_half_width == bounce::plugin::kDefaultFieldHalfWidth);
  }
  // Extremes fold by octaves: root 127, transpose +24, 4 octaves of chromatic.
  PitchMap hi{};
  hi.root = 127;
  hi.transpose = 24;
  hi.range_octaves = 4;
  hi.scale = ScaleKind::Chromatic;
  for (int z = 0; z < zone_count(hi); ++z) {
    const int n = bounce::plugin::zone_pitch(hi, z);
    CHECK(n <= 127);
    CHECK(n >= 116);
    CHECK((n - (127 + 24 + z)) % 12 == 0);
  }
  PitchMap lo{};
  lo.root = 0;
  lo.transpose = -24;
  CHECK(bounce::plugin::zone_pitch(lo, 0) == 0);
  CHECK(bounce::plugin::zone_pitch(lo, 1) == 2);
}

TEST_CASE("B2.1 the mapping is saved with the setup (version 4)") {
  using bounce::plugin::LiveSetup;
  using bounce::plugin::SetupLoadReport;
  using bounce::plugin::parse_setup_json;
  using bounce::plugin::setup_to_json;

  SUBCASE("round trip, random mappings") {
    std::mt19937_64 rng(0x5E7);
    for (int i = 0; i < 500; ++i) {
      auto setup = bounce::plugin::make_default_live_setup();
      setup.pitch = bounce::plugin::sanitized(random_map(rng));
      const auto text = setup_to_json(setup);
      LiveSetup back;
      SetupLoadReport report;
      REQUIRE_MESSAGE(parse_setup_json(text, back, report), report.error);
      CHECK(report.notes.empty());
      CHECK(back.pitch == setup.pitch);
      CHECK(bounce::plugin::test::same_bits(back.pitch.field_half_width,
                                            setup.pitch.field_half_width));
      CHECK(setup_to_json(back) == text);
    }
  }
  SUBCASE("the written block") {
    const auto text = setup_to_json(bounce::plugin::make_default_live_setup());
    MESSAGE(text);
    CHECK(text.find(R"("pitch": {"source": "position", "root": 48, "scale": "major", )"
                    R"("custom": [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11], "range_octaves": 2, )"
                    R"("transpose": 0, "field_half_width": 6, "field_fit": true})") != std::string::npos);
  }
  SUBCASE("versions 1-3 load as Classic; 4 without a block takes the default") {
    for (const char* text : {R"({"schema": "bounce-plugin-setup-v1"})",
                             R"({"schema": "bounce-plugin-setup", "version": 2})",
                             R"({"schema": "bounce-plugin-setup", "version": 3})"}) {
      LiveSetup out;
      SetupLoadReport report;
      REQUIRE(parse_setup_json(text, out, report));
      CHECK(out.pitch == bounce::plugin::classic_pitch_map());
      CHECK(report.notes.empty());
    }
    LiveSetup out;
    SetupLoadReport report;
    REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 4})", out, report));
    CHECK(out.pitch == PitchMap{});
  }
  SUBCASE("a pitch block in an older version is read too") {
    LiveSetup out;
    SetupLoadReport report;
    REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 3,
      "pitch": {"source": "position", "scale": "dorian"}})",
                             out, report));
    CHECK(out.pitch.source == PitchSource::Position);
    CHECK(out.pitch.scale == ScaleKind::Dorian);
  }
  SUBCASE("unusable fields fall back one by one, with a note each") {
    LiveSetup out;
    SetupLoadReport report;
    REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 4,
      "pitch": {"source": "sideways", "root": 60.5, "scale": "lydian", "custom": [0, 12],
                "range_octaves": 9, "transpose": "up", "field_half_width": 0}})",
                             out, report));
    for (const auto& n : report.notes) MESSAGE("note: " << n);
    CHECK(report.notes.size() == 6); // range_octaves 9 is clamped to 4, not refused
    PitchMap expected{};
    expected.range_octaves = 4;
    CHECK(out.pitch == expected);
    REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 4,
      "pitch": [1, 2]})",
                             out, report));
    CHECK(report.notes.size() == 1);
    CHECK(out.pitch == PitchMap{});
  }
}

TEST_CASE("B2.7 typed notes: numbers and names, in note_name's numbering") {
  using bounce::plugin::note_name;
  using bounce::plugin::parse_note;
  int n = -1;
  CHECK((parse_note("48", n) && n == 48));
  CHECK((parse_note(" 0 ", n) && n == 0));
  CHECK((parse_note("127", n) && n == 127));
  CHECK((parse_note("C3", n) && n == 48));
  CHECK((parse_note("c4", n) && n == 60));
  CHECK((parse_note("F#4", n) && n == 66));
  CHECK((parse_note("Bb2", n) && n == 46));
  CHECK((parse_note("C-1", n) && n == 0));
  CHECK((parse_note("G9", n) && n == 127));
  for (const char* bad : {"", "128", "-1", "H3", "C", "G#9", "C-2", "C3x", "12345", "#3"}) {
    CHECK_FALSE(parse_note(bad, n));
  }
  // Every name note_name writes reads back as its note.
  for (int k = 0; k < 128; ++k) {
    CHECK((parse_note(note_name(k).c_str(), n) && n == k));
  }
}

TEST_CASE("B2.7 the Pitch parameters over a setup's mapping") {
  using bounce::plugin::PitchParams;
  using bounce::plugin::pitch_params_of;
  using bounce::plugin::with_pitch_params;
  PitchMap m{};
  m.scale = ScaleKind::Custom;
  m.custom_mask = 0b0000'1001'0001; // 0 4 7
  m.field_half_width = 4.5;
  m.field_fit = true;
  const PitchParams p{PitchSource::Position, 60, ScaleKind::Minor, 3, -5, 0b0000'1001'0001, 7.25};
  const PitchMap r = with_pitch_params(m, p);
  CHECK(pitch_params_of(r) == p);
  CHECK(r.custom_mask == m.custom_mask);   // B7.3: carried by the live values too
  CHECK(r.field_half_width == 7.25);       // B7.11: so is W
  CHECK(r.field_fit);                      // whether it fits the line stays the setup's
  CHECK(pitch_params_of(m).field_half_width == 4.5);
  // B7.3: a mask without the Root's bit comes back with it.
  const PitchMap t = with_pitch_params(m, {PitchSource::Position, 60, ScaleKind::Custom, 1, 0, 0});
  CHECK(t.custom_mask == 1u);
  // Out-of-range values come back sanitized, as the setup reader does.
  const PitchMap s = with_pitch_params(m, {PitchSource::Classic, 300, ScaleKind::Major, 9, 99});
  CHECK(s.root == 127);
  CHECK(s.range_octaves == 4);
  CHECK(s.transpose == 24);
  CHECK(s.source == PitchSource::Classic);
}

TEST_CASE("B7.3 Custom notes: a key's semitone and turning it on and off") {
  using bounce::plugin::custom_semitone_of_note;
  using bounce::plugin::kAllSemitones;
  using bounce::plugin::toggle_custom_semitone;
  PitchMap m{};
  m.scale = ScaleKind::Custom;
  m.root = 48; // C3
  // Every octave of a key gives the same semitone above the Root.
  for (int note = 0; note < 128; ++note) {
    CHECK(custom_semitone_of_note(m, note) == note % 12);
  }
  m.transpose = -5; // the Root sounds at G2: G anywhere is 0, A is 2
  CHECK(custom_semitone_of_note(m, 43) == 0);
  CHECK(custom_semitone_of_note(m, 67) == 0);
  CHECK(custom_semitone_of_note(m, 45) == 2);
  CHECK(custom_semitone_of_note(m, 42) == 11);
  // On and off; the Root stays on, so at least one note is always in the scale.
  std::uint16_t mask = kAllSemitones;
  mask = toggle_custom_semitone(mask, 1);
  CHECK(mask == (kAllSemitones & ~(1u << 1)));
  mask = toggle_custom_semitone(mask, 1);
  CHECK(mask == kAllSemitones);
  CHECK(toggle_custom_semitone(mask, 0) == mask);
  CHECK(toggle_custom_semitone(mask, 12) == mask);
  CHECK(toggle_custom_semitone(mask, -3) == mask);
  for (int s = 1; s < 12; ++s) {
    mask = toggle_custom_semitone(mask, s);
  }
  CHECK(mask == 1u); // every note off but the Root
  m.custom_mask = mask;
  m.transpose = 0;
  CHECK(zone_count(m) == m.range_octaves * 1 + 1); // one zone an octave, plus the top Root
  for (int z = 0; z < zone_count(m); ++z) {
    CHECK(bounce::plugin::zone_pitch(m, z) == 48 + 12 * z);
  }
  // Toggling a sanitized mask keeps the high bits clear.
  CHECK((toggle_custom_semitone(0xF000u, 5) & 0xF000u) == 0u);
}
