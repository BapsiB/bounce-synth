// SPDX-License-Identifier: GPL-3.0-only
// B1.2: the saved setup (host state) — round trip bit for bit, versions, defaults, refusals.
// The processor-level round trip (save → new instance → restore → MIDI over 60 s) runs in
// bounce-plugin-rt-check, which links the real BounceAudioProcessor.
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <clocale>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

using bounce::plugin::LiveSetup;
using bounce::plugin::MidiEmit;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::RtEngine;
using bounce::plugin::SetupLoadReport;
using bounce::plugin::parse_setup_json;
using bounce::plugin::setup_to_json;
using bounce::plugin::test::same_bits;

namespace {

bool same_vec(const bounce::core::curve::Vec2& a, const bounce::core::curve::Vec2& b) {
  return same_bits(a.x, b.x) && same_bits(a.y, b.y);
}

// Every field the live path reads, bit for bit.
std::string first_difference(const LiveSetup& a, const LiveSetup& b) {
  if (!same_bits(a.gravity, b.gravity)) return "gravity";
  if (!same_bits(a.domain_min, b.domain_min) || !same_bits(a.domain_max, b.domain_max))
    return "domain";
  if (!same_vec(a.line_p0, b.line_p0) || !same_vec(a.line_p1, b.line_p1)) return "line ends";
  if (a.line_count != b.line_count) return "line count";
  if (a.curve.segments.size() != b.curve.segments.size()) return "segment count";
  for (std::size_t i = 0; i < a.curve.segments.size(); ++i) {
    const auto& sa = a.curve.segments[i];
    const auto& sb = b.curve.segments[i];
    if (sa.kind != sb.kind) return "segment kind " + std::to_string(i);
    for (std::size_t c = 0; c < 3; ++c) {
      if (!same_vec(sa.control[c], sb.control[c])) return "segment control " + std::to_string(i);
    }
  }
  if (a.balls.size() != b.balls.size()) return "ball count";
  for (std::size_t i = 0; i < a.balls.size(); ++i) {
    const auto& x = a.balls[i];
    const auto& y = b.balls[i];
    if (x.ball_id != y.ball_id || !same_bits(x.init.x0, y.init.x0) ||
        !same_bits(x.init.y0, y.init.y0) || !same_bits(x.init.vx, y.init.vx) ||
        !same_bits(x.init.vy, y.init.vy) || !same_bits(x.init.g, y.init.g) ||
        !same_bits(x.restitution, y.restitution))
      return "ball " + std::to_string(i);
  }
  const auto& pa = a.pitch;
  const auto& pb = b.pitch;
  if (pa.source != pb.source || pa.root != pb.root || pa.scale != pb.scale ||
      pa.custom_mask != pb.custom_mask || pa.range_octaves != pb.range_octaves ||
      pa.transpose != pb.transpose || !same_bits(pa.field_half_width, pb.field_half_width))
    return "pitch";
  if (!(a.view == b.view) || !same_bits(a.view.scale, b.view.scale)) return "view"; // B5.7
  return {};
}

LiveSetup restore(const std::string& text) {
  LiveSetup out;
  SetupLoadReport report;
  REQUIRE_MESSAGE(parse_setup_json(text, out, report), report.error);
  return out;
}

// A setup as the editor makes it, with awkward doubles: shared junctions, quadratic
// segments, n balls on a random line (some with velocities, as a fixture may have).
LiveSetup random_setup(std::mt19937_64& rng) {
  std::uniform_real_distribution<double> u(-1.0, 1.0);
  std::uniform_int_distribution<int> nseg_d(1, 5);
  std::uniform_int_distribution<int> nball_d(1, bounce::plugin::kMaxLiveBalls);
  auto setup = bounce::plugin::make_default_live_setup();
  const int nseg = nseg_d(rng);
  setup.curve.segments.clear();
  bounce::core::curve::Vec2 start{-6.0 + u(rng) * 1e-3, 5.0 + u(rng)};
  for (int i = 0; i < nseg; ++i) {
    bounce::core::curve::CompiledBezierSegment seg{};
    seg.kind = bounce::core::curve::BezierKind::Quadratic;
    seg.control[0] = start;
    seg.control[1] = {start.x + 1.0 + u(rng) / 3.0, 3.0 * u(rng) + 1.0 / 3.0};
    seg.control[2] = {-6.0 + 12.0 * (i + 1) / nseg + u(rng) * 1e-9, 4.0 + 2.0 * u(rng)};
    start = seg.control[2];
    setup.curve.segments.push_back(seg);
  }
  setup.gravity = 11.0 + 5.0 * u(rng);
  setup.line_p0 = {-5.0 + u(rng), 7.0 + u(rng) / 7.0};
  setup.line_p1 = {5.0 + u(rng), 7.0 + u(rng) / 7.0};
  setup.line_count = nball_d(rng);
  // B5.7: the editor's view, an awkward scale within its range.
  setup.view.orbit_trace = u(rng) > 0.0;
  setup.view.scale = 1.375 + 0.625 * u(rng);
  bounce::plugin::regenerate_line_balls(setup);
  for (auto& b : setup.balls) {
    if (u(rng) > 0.5) {
      b.init.vx = u(rng) * 1e-7;
      b.init.vy = std::ldexp(u(rng), -1060); // subnormal
    }
  }
  bounce::plugin::sync_shared_controls(setup);
  bounce::plugin::recompute_domain(setup);
  bounce::plugin::fit_zones(setup);
  for (auto& b : setup.balls) b.init.g = setup.gravity;
  return setup;
}

std::vector<MidiEmit> midi_over(const LiveSetup& setup, double seconds, int n, double sr) {
  static MidiEmitBuffer out;
  RtEngine engine(setup);
  engine.load(setup, true);
  std::vector<MidiEmit> all;
  const long blocks = static_cast<long>(seconds * sr / n);
  for (long b = 0; b < blocks; ++b) {
    engine.process(n, sr, out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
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

} // namespace

TEST_CASE("B1.2 setup round trip is bit for bit (random setups)") {
  std::mt19937_64 rng(0xB12);
  int checked = 0;
  for (int i = 0; i < 500; ++i) {
    const auto setup = random_setup(rng);
    const auto text = setup_to_json(setup);
    const auto back = restore(text);
    const auto diff = first_difference(setup, back);
    CHECK(back.pitch.field_fit == setup.pitch.field_fit);
    CHECK_MESSAGE(diff.empty(), "setup " << i << " differs at " << diff);
    CHECK(setup_to_json(back) == text); // stable: saving again writes the same bytes
    ++checked;
  }
  MESSAGE("round trips: " << checked);
}

TEST_CASE("B1.2 written state carries the schema version") {
  const auto text = setup_to_json(bounce::plugin::make_default_live_setup());
  CHECK(text.find("\"schema\": \"bounce-plugin-setup\"") != std::string::npos);
  CHECK(text.find("\"version\": " + std::to_string(bounce::plugin::kSetupSchemaVersion)) !=
        std::string::npos);
  LiveSetup out;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(text, out, report));
  CHECK(report.version == bounce::plugin::kSetupSchemaVersion);
  CHECK(report.notes.empty());
}

TEST_CASE("B1.2 restored setup plays the same MIDI over 60 s") {
  for (const auto& [name, setup] :
       std::vector<std::pair<std::string, LiveSetup>>{
           {"default N=10", [] {
              auto s = bounce::plugin::make_default_live_setup();
              s.line_count = 10;
              bounce::plugin::regenerate_line_balls(s);
              return s;
            }()},
           {"bowl N=100", bounce::plugin::test::make_bowl(100, 9.0, 13.7)}}) {
    const auto restored = restore(setup_to_json(setup));
    const auto a = midi_over(setup, 60.0, 64, 48000.0);
    const auto b = midi_over(restored, 60.0, 64, 48000.0);
    MESSAGE(name << ": 60 s emits=" << a.size() << std::string(same_emits(a, b) ? " identical" : " DIFFER"));
    CHECK(a.size() > 10);
    CHECK(same_emits(a, b));
  }
}

TEST_CASE("B1.2 version 1 states (C-003/C-004) load as before") {
  const std::string path =
      std::string(BOUNCE_SOURCE_DIR) + "/tests/fixtures/bug001.json";
  LiveSetup setup;
  std::string err;
  REQUIRE_MESSAGE(bounce::plugin::load_setup_json(path, setup, err), err);
  CHECK(setup.balls.size() == 9);
  CHECK(setup.line_count == 9);
  CHECK(setup.gravity == 11.0);
  CHECK(setup.curve.segments.size() == 2);
  CHECK(setup.balls[3].init.x0 == 4.75);
  CHECK(setup.domain_min == 0.0);
  CHECK(setup.domain_max == 12.0);

  // The exact text C-003-T1's getStateInformation wrote (v1, default setup).
  const std::string v1 = R"({
  "schema": "bounce-plugin-setup-v1",
  "gravity": 11,
  "domain_min": -6,
  "domain_max": 6,
  "line": {
    "count": 1,
    "p0": [-5, 7],
    "p1": [5, 7]
  },
  "curve": {
    "family": "piecewise-bezier",
    "segments": [
      {"kind": "quadratic", "controls": [[-6, 6], [-3, 0.5], [0, 0.5]]},
      {"kind": "quadratic", "controls": [[0, 0.5], [3, 0.5], [6, 6]]}
    ]
  },
  "balls": [
    {"ball_id": 0, "x": 0, "y": 7, "vx": 0, "vy": 0, "restitution": 1}
  ]
}
)";
  LiveSetup out;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(v1, out, report));
  CHECK(report.version == 1);
  CHECK(report.notes.empty());
  // B2.1: a state from before the pitch mapping keeps the Classic rule it played with.
  auto expected = bounce::plugin::make_default_live_setup();
  expected.pitch = bounce::plugin::classic_pitch_map();
  CHECK(first_difference(out, expected).empty());
}

TEST_CASE("B1.2 missing fields take the defaults") {
  const auto defaults = bounce::plugin::make_default_live_setup();
  SUBCASE("schema and version only") {
    const auto out = restore(R"({"schema": "bounce-plugin-setup", "version": 2})");
    auto expected = defaults;
    expected.pitch = bounce::plugin::classic_pitch_map(); // B2.1: version < 4
    CHECK(first_difference(out, expected).empty());
    const auto v4 = restore(R"({"schema": "bounce-plugin-setup", "version": 4})");
    CHECK(first_difference(v4, defaults).empty());
  }
  SUBCASE("no balls: placed on the saved line") {
    const auto out = restore(R"({"schema": "bounce-plugin-setup", "version": 2,
      "gravity": 20, "line": {"count": 4, "p0": [-4, 8], "p1": [4, 8]}})");
    CHECK(out.gravity == 20.0);
    REQUIRE(out.balls.size() == 4);
    CHECK(out.balls[0].init.x0 == -4.0);
    CHECK(out.balls[3].init.x0 == 4.0);
    CHECK(out.balls[2].init.g == 20.0);
    CHECK(out.curve.segments.size() == defaults.curve.segments.size());
  }
  SUBCASE("ball without velocity or restitution") {
    const auto out = restore(R"({"schema": "bounce-plugin-setup-v1",
      "balls": [{"x": 1.5, "y": 8}, {"x": -1.5, "y": 8, "ball_id": 7}]})");
    REQUIRE(out.balls.size() == 2);
    // B7.9: not where the line puts its balls: placed by hand, single, the line empty.
    CHECK(out.line_count == 0);
    CHECK(out.balls[0].single);
    CHECK(out.balls[1].single);
    CHECK(out.balls[0].ball_id == 0);
    CHECK(out.balls[1].ball_id == 7);
    CHECK(out.balls[0].init.vx == 0.0);
    CHECK(out.balls[0].restitution == 1.0);
  }
}

TEST_CASE("B1.2 unusable values fall back, with a note") {
  LiveSetup out;
  SetupLoadReport report;
  std::string many = R"({"schema": "bounce-plugin-setup", "version": 2, "balls": [)";
  for (int i = 0; i < 150; ++i) {
    many += (i ? "," : "") + std::string(R"({"x": 0, "y": 7, "restitution": 2.5})");
  }
  many += "]}";
  REQUIRE(parse_setup_json(many, out, report));
  CHECK(out.balls.size() == static_cast<std::size_t>(bounce::plugin::kMaxLiveBalls));
  CHECK(out.line_count == 0); // B7.9: all at (0, 7), not where the line puts them: single
  CHECK(out.balls[99].single);
  CHECK(out.balls[0].restitution == 1.0);
  CHECK(report.notes.size() == 1);

  REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 2,
    "gravity": -3, "line": {"count": 1000, "p0": [1e999, 0]},
    "curve": {"family": "piecewise-bezier", "segments": [{"kind": "cubic",
      "controls": [[0,0],[1,1],[2,1],[3,0]]}]}})",
                           out, report));
  const auto defaults = bounce::plugin::make_default_live_setup();
  CHECK(out.gravity == defaults.gravity);
  CHECK(out.line_count == bounce::plugin::kMaxLiveBalls); // clamped, then balls on the line
  CHECK(out.balls.size() == static_cast<std::size_t>(bounce::plugin::kMaxLiveBalls));
  CHECK(same_vec(out.line_p0, defaults.line_p0));
  CHECK(out.curve.segments.size() == defaults.curve.segments.size());
  for (const auto& n : report.notes) MESSAGE("note: " << n);
  CHECK(report.notes.size() == 3);
}

TEST_CASE("B1.2 a later version's extra fields are skipped") {
  LiveSetup out;
  SetupLoadReport report;
  // (A version above this build's: 7 was "later" until B5.7 wrote it; 99 stays later.)
  REQUIRE(parse_setup_json(R"({"schema": "bounce-plugin-setup", "version": 99,
    "mapping": {"root": 60, "scale": "dorian", "zones": [1, 2, {"deep": [null, true, false]}]},
    "gravity": 9.5, "line": {"count": 3, "spawn": "every bar"}, "lines": [{"x": "y"}]})",
                           out, report));
  CHECK(report.version == 99);
  CHECK(out.gravity == 9.5);
  CHECK(out.balls.size() == 3);
  CHECK(report.notes.size() == 1);
}

TEST_CASE("B1.2 text that is not a setup is refused and changes nothing") {
  const auto before = bounce::plugin::test::make_bowl(5, 9.0);
  for (const char* bad : {
           "",
           "not json",
           "[]",
           "{}",
           R"({"schema": "something-else"})",
           R"({"schema": "bounce-plugin-setup"})",
           R"({"schema": "bounce-plugin-setup", "version": 0})",
           R"({"schema": "bounce-plugin-setup", "version": 2, "gravity": nan})",
           R"({"schema": "bounce-plugin-setup", "version": 2, "gravity": 1,})",
           R"({"schema": "bounce-plugin-setup", "version": 2} trailing)",
           R"({"schema": "bounce-plugin-setup-v1", "balls": [{"x": 1, "y": )",
       }) {
    LiveSetup out = before;
    SetupLoadReport report;
    CHECK_MESSAGE(!parse_setup_json(bad, out, report), std::string(bad));
    CHECK(!report.error.empty());
    CHECK(first_difference(out, before).empty());
  }
  std::string deep(10000, '[');
  LiveSetup out = before;
  SetupLoadReport report;
  CHECK(!parse_setup_json(deep, out, report));
  LiveSetup blob_out = before;
  CHECK(!bounce::plugin::parse_state_blob(nullptr, 0, blob_out, report));
  CHECK(first_difference(blob_out, before).empty());
}

TEST_CASE("B1.2 numbers do not depend on the host's locale") {
  const char* locales[] = {"fr_FR.UTF-8", "de_DE.UTF-8", "fr_FR", "de_DE"};
  const char* set = nullptr;
  for (const char* l : locales) {
    if (std::setlocale(LC_NUMERIC, l) != nullptr) {
      set = l;
      break;
    }
  }
  std::mt19937_64 rng(7);
  const auto setup = random_setup(rng);
  const auto text = setup_to_json(setup);
  const auto back = restore(text);
  std::setlocale(LC_NUMERIC, "C");
  MESSAGE("locale tried: " << std::string(set ? set : "(none available)"));
  CHECK(first_difference(setup, back).empty());
  CHECK(text == setup_to_json(setup)); // same bytes as in the C locale
}

TEST_CASE("B5.7 the view (trace, size) is saved and read back; older states open plain") {
  using bounce::plugin::ViewPrefs;
  LiveSetup s = bounce::plugin::make_default_live_setup();
  CHECK(s.view == ViewPrefs{});
  CHECK(s.view.orbit_trace);
  CHECK(s.view.scale == 1.0);
  s.view = {false, 1.5};
  const auto text = setup_to_json(s);
  CHECK(text.find(R"("view": {"orbit_trace": false, "scale": 1.5})") !=
        std::string::npos);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(text, back, report));
  CHECK(report.notes.empty());
  CHECK(back.view == s.view);

  // A version-6 state (B2.6, before the view was saved): the trace, base size.
  std::string v6 = text;
  const std::string version = "\"version\": " + std::to_string(bounce::plugin::kSetupSchemaVersion);
  v6.replace(v6.find(version), version.size(), "\"version\": 6");
  const auto at = v6.find("  \"view\"");
  v6.erase(at, v6.find('\n', at) - at + 1);
  REQUIRE(parse_setup_json(v6, back, report));
  CHECK(report.version == 6);
  CHECK(report.notes.empty());
  CHECK(back.view == ViewPrefs{});

  // Unusable fields fall back one by one, each with a note; nothing is refused.
  for (const auto& [bad, field] : std::vector<std::pair<std::string, std::string>>{
           {R"("orbit_trace": 1)", "orbit_trace"},
           {R"("scale": 2.5)", "scale"},
           {R"("scale": 0.5)", "scale"},
           {R"("scale": "big")", "scale"}}) {
    std::string t = text;
    const auto key = "\"" + field + "\": ";
    const auto from = t.find(key, t.find("\"view\""));
    const auto to = t.find_first_of(",}", from);
    t.replace(from, to - from, bad);
    REQUIRE(parse_setup_json(t, back, report));
    CHECK_MESSAGE(report.notes.size() == 1, bad);
    ViewPrefs want = s.view;
    if (field == "orbit_trace") want.orbit_trace = true;
    if (field == "scale") want.scale = 1.0;
    CHECK_MESSAGE(back.view == want, bad);
  }
  REQUIRE(parse_setup_json(text.substr(0, text.find("  \"view\"")) + "  \"view\": 3,\n" +
                               text.substr(text.find('\n', text.find("  \"view\"")) + 1),
                           back, report));
  CHECK(report.notes.size() == 1);
  CHECK(back.view == ViewPrefs{});

  // A "paper" field (B5.7's first build had a dark paper, dropped before it was committed) is
  // skipped, as any unknown field.
  std::string with_paper = text;
  with_paper.replace(with_paper.find(R"("view": {)"), 9, R"("view": {"paper": "dark", )");
  REQUIRE(parse_setup_json(with_paper, back, report));
  CHECK(report.notes.empty());
  CHECK(back.view == s.view);
}
