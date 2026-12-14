// SPDX-License-Identifier: GPL-3.0-only
// B6.1: presets — the factory presets (built in from assets/presets), the user's folder,
// saving and loading, files that are damaged or old. The processor and the editor's menu are
// checked in bounce-editor-check.
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"

#include "bounce/curve/bezier.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace bounce::plugin;
namespace fs = std::filesystem;

namespace {

// The setup's own settings as the host parameters (Run on), as the processor would hold them.
class SetupParams final : public RtParamSource {
public:
  explicit SetupParams(const LiveSetup& s) {
    v_.gravity = s.gravity;
    v_.run = true;
    v_.ball_count = static_cast<int>(s.balls.size()); // B7.9: every ball (D60)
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

// `seconds` of MIDI from t = 0, as processBlock would make it with no host (48 kHz × 512).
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
        !test::same_bits(x.t, y.t))
      return false;
  }
  return true;
}

// The line's lowest height at x (every crossing, from a dense sampling); NaN when none.
double lowest_line_at(const LiveSetup& s, double x) {
  double best = std::nan("");
  for (const auto& seg : s.curve.segments) {
    auto prev = bounce::core::curve::eval(seg, 0.0);
    for (int i = 1; i <= 2000; ++i) {
      const auto p = bounce::core::curve::eval(seg, i / 2000.0);
      if ((prev.x - x) * (p.x - x) <= 0.0 && prev.x != p.x) {
        const double y = prev.y + (p.y - prev.y) * (x - prev.x) / (p.x - prev.x);
        if (std::isnan(best) || y < best) best = y;
      }
      prev = p;
    }
  }
  return best;
}

struct TempDir {
  fs::path path;
  TempDir() {
    path = fs::temp_directory_path() /
           ("bounce-presets-test-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  void write(const std::string& name, const std::string& text) const {
    std::ofstream f(path / name, std::ios::binary);
    f << text;
  }
};

LiveSetup factory(int i) {
  LiveSetup s;
  SetupLoadReport r;
  REQUIRE(load_preset(factory_presets()[static_cast<std::size_t>(i)], s, r));
  return s;
}

} // namespace

TEST_CASE("B6.1 the factory presets: 6 to 24, each parses cleanly and starts every ball above the line") {
  const auto& list = factory_presets();
  REQUIRE(list.size() >= 6);
  REQUIRE(list.size() <= 24);
  // The presets whose balls are all single, placed or thrown by hand (the others have none).
  const std::map<std::string, int> singles{
      {"Mirrored run", 2}, {"Figures", 3},    {"Golden thread", 1}, {"Intervals", 3},
      {"Sunflower", 13},   {"Dandelion", 34}, {"Nautilus", 7},      {"Nine worlds", 9},
      {"Phase", 14},       {"Ducklings", 5},  {"Three ages", 3},    {"Murmuration", 24}};
  for (std::size_t i = 0; i < list.size(); ++i) {
    const auto& e = list[i];
    CAPTURE(e.name);
    CHECK(e.kind == PresetEntry::Kind::Factory);
    CHECK(!e.name.empty());
    CHECK(!e.about.empty());
    LiveSetup s;
    SetupLoadReport r;
    REQUIRE(load_preset(e, s, r));
    CHECK(r.notes.empty());
    CHECK(r.version == kSetupSchemaVersion);
    CHECK(s.preset.name == e.name);
    CHECK(s.preset.order == static_cast<int>(i) + 1);
    // Its file is "NN Name.bounce".
    const std::string file(factory_preset_texts()[i].file);
    CHECK(file == (i + 1 < 10 ? "0" : "") + std::to_string(i + 1) + " " + e.name + ".bounce");
    // B7.9: the line's balls, then the single balls; together 1 … 100.
    REQUIRE(static_cast<int>(s.balls.size()) == s.line_count + single_count(s));
    CHECK(static_cast<int>(s.balls.size()) >= kMinLiveBalls);
    CHECK(static_cast<int>(s.balls.size()) <= kMaxLiveBalls);
    CHECK(s.spare_singles.empty());
    if (const auto it = singles.find(e.name); it != singles.end()) {
      CHECK(s.line_count == 0);
      CHECK(single_count(s) == it->second);
    } else {
      CHECK(single_count(s) == 0);
    }
    for (const auto& b : s.balls) {
      const double low = lowest_line_at(s, b.init.x0);
      REQUIRE(!std::isnan(low));
      CHECK(b.init.y0 > low);
    }
  }
}

TEST_CASE("B6.1 each factory preset replays bit-identically twice (PROJECT success (a))") {
  for (int i = 0; i < static_cast<int>(factory_presets().size()); ++i) {
    const auto s = factory(i);
    CAPTURE(s.preset.name);
    const auto a = play(s, 30.0);
    const auto b = play(s, 30.0);
    CHECK(a.note_on > 20);
    CHECK(same_emits(a.emits, b.emits));
    std::string why;
    CHECK_MESSAGE(test::keys_balanced(a.emits, nullptr, &why), why);
  }
}

TEST_CASE("B6.1 a preset saved and loaded plays the same MIDI as the setup it came from") {
  TempDir dir;
  for (int i = 0; i < static_cast<int>(factory_presets().size()); ++i) {
    auto s = factory(i);
    // An edit, so the saved file is not a copy of the factory text.
    s.gravity = s.gravity * 1.25;
    for (auto& b : s.balls) b.init.g = s.gravity;
    const std::string name = "Mine " + std::to_string(i) + " \xc3\xa9t\xc3\xa9"; // UTF-8
    std::string error;
    const auto path = user_preset_path(dir.path, name);
    REQUIRE_MESSAGE(save_preset(path, s, name, error), error);
    const auto mine = user_presets(dir.path);
    REQUIRE(!mine.empty());
    PresetEntry entry;
    for (const auto& e : mine) {
      if (e.name == name) entry = e;
    }
    REQUIRE(entry.name == name);
    LiveSetup back;
    SetupLoadReport r;
    REQUIRE(load_preset(entry, back, r));
    CHECK(r.notes.empty());
    CHECK(back.preset.name == name);
    CHECK(back.preset.order == 0);
    CHECK(back.preset.sum == preset_sum(s));
    CHECK(preset_fingerprint(back) == preset_fingerprint(s));
    CHECK(same_emits(play(s, 20.0).emits, play(back, 20.0).emits));
  }
}

TEST_CASE("B6.1 damaged and old preset files load as far as they can, or are refused, never crash") {
  TempDir dir;
  const LiveSetup before = factory(0);
  auto try_load = [&](const std::string& file, const std::string& text, LiveSetup& s,
                      SetupLoadReport& r) {
    dir.write(file, text);
    PresetEntry e;
    e.kind = PresetEntry::Kind::User;
    e.name = fs::path(file).stem().string();
    e.path = dir.path / file;
    s = before;
    r = {};
    return load_preset(e, s, r);
  };
  LiveSetup s;
  SetupLoadReport r;
  SUBCASE("not a setup: refused, the setup untouched, a reason given") {
    for (const std::string text :
         {std::string(), std::string("garbage"), std::string("{\"schema\": \"bounce-plugin-setup\""),
          std::string("{\"schema\": \"something-else\", \"version\": 8}"), std::string("[1, 2, 3]"),
          std::string(1000, '['), std::string("\xff\xfe\x00\x01", 4)}) {
      CHECK_FALSE(try_load("bad.bounce", text, s, r));
      CHECK(!r.error.empty());
      CHECK(preset_fingerprint(s) == preset_fingerprint(before));
    }
  }
  SUBCASE("a file that is gone") {
    PresetEntry e;
    e.kind = PresetEntry::Kind::User;
    e.name = "gone";
    e.path = dir.path / "gone.bounce";
    CHECK_FALSE(load_preset(e, s, r));
    CHECK(!r.error.empty());
  }
  SUBCASE("unusable fields keep their defaults, each named") {
    const std::string text = R"({"schema": "bounce-plugin-setup", "version": 8,
      "preset": {"name": 3},
      "gravity": -4, "line": {"count": 1000, "p0": [-5, 7], "p1": [5, 7]},
      "tempo": {"lock": "yes", "quantize": "1/5", "bpm": 1e9},
      "pitch": {"scale": "lydian", "root": 300},
      "curve": {"family": "piecewise-bezier", "segments": [{"kind": "cubic", "controls": [[0,0],[1,1],[2,2],[3,3]]}]}})";
    REQUIRE(try_load("Odd one.bounce", text, s, r));
    CHECK(r.notes.size() >= 6);
    CHECK(s.preset.name == "Odd one"); // its file names it
    CHECK(s.gravity > 0.0);
    CHECK(s.line_count >= 1);
    CHECK(s.line_count <= kMaxLiveBalls);
    CHECK(!s.curve.segments.empty());
    for (const auto& n : r.notes) MESSAGE(n);
  }
  SUBCASE("an old version (C-003-T1, version 1) loads with what it has") {
    const std::string text = R"({"schema": "bounce-plugin-setup-v1", "gravity": 12,
      "line": {"count": 3, "p0": [-2, 7], "p1": [2, 7]},
      "curve": {"family": "piecewise-bezier", "segments": [
        {"kind": "quadratic", "controls": [[-6, 6], [-3, 0.5], [0, 0.5]]},
        {"kind": "quadratic", "controls": [[0, 0.5], [3, 0.5], [6, 6]]}]}})";
    REQUIRE(try_load("Old.bounce", text, s, r));
    CHECK(r.version == 1);
    CHECK(s.preset.name == "Old");
    CHECK(s.line_count == 3);
    CHECK(play(s, 10.0).note_on > 0);
  }
  SUBCASE("a later version's extra fields are skipped") {
    std::string text = setup_to_json(before);
    text.insert(text.find('{') + 1, "\n  \"from_the_future\": {\"a\": [1, 2, {\"b\": null}]},");
    REQUIRE(try_load("Future.bounce", text, s, r));
    CHECK(r.notes.empty());
    CHECK(preset_fingerprint(s) == preset_fingerprint(before));
  }
}

TEST_CASE("B6.1 the user's folder: *.bounce files only, by name, a missing folder gives none") {
  TempDir dir;
  dir.write("beta.bounce", "{}");
  dir.write("Alpha.bounce", "{}");
  dir.write("gamma.BOUNCE", "{}");
  dir.write("notes.txt", "x");
  dir.write(".hidden.bounce", "{}");
  fs::create_directories(dir.path / "folder.bounce");
  const auto mine = user_presets(dir.path);
  REQUIRE(mine.size() == 3);
  CHECK(mine[0].name == "Alpha");
  CHECK(mine[1].name == "beta");
  CHECK(mine[2].name == "gamma");
  for (const auto& e : mine) CHECK(e.kind == PresetEntry::Kind::User);
  CHECK(user_presets(dir.path / "nowhere").empty());
  CHECK(user_presets({}).empty());
  const auto all = all_presets(dir.path);
  CHECK(all.size() == factory_presets().size() + 3);
  CHECK(all.front().kind == PresetEntry::Kind::Factory);
  CHECK(all.back().kind == PresetEntry::Kind::User);
  // An empty file is listed (its name), and loading it says why it is refused.
  LiveSetup s;
  SetupLoadReport r;
  CHECK_FALSE(load_preset(mine[0], s, r));
  CHECK(!r.error.empty());
}

TEST_CASE("B6.1 a preset's name as a file name") {
  CHECK(preset_file_stem("Pendulum") == "Pendulum");
  CHECK(preset_file_stem("  ..a/b:c*d?  ") == "a b c d");
  CHECK(preset_file_stem("\x01tab\there") == "tabhere");
  CHECK(preset_file_stem("....") == "");
  CHECK(preset_file_stem("") == "");
  CHECK(preset_file_stem("\xc3\xa9t\xc3\xa9") == "\xc3\xa9t\xc3\xa9");
  const std::string long_name(70, 'x');
  CHECK(preset_file_stem(long_name).size() == 64);
  // Cut on a character, never inside one: 63 ASCII then "é" (2 bytes) → 63.
  CHECK(preset_file_stem(std::string(63, 'a') + "\xc3\xa9" + "zz").size() == 63);
  CHECK(user_preset_path("/tmp/p", "a/b").filename() == "a b.bounce");
}

TEST_CASE("B6.1 the preset block: names with quotes, backslashes and UTF-8 read back as written") {
  LiveSetup s = factory(1);
  s.preset.name = "Say \"hi\" \\ to \xe2\x80\x9cyou\xe2\x80\x9d\nnow";
  s.preset.about = "tab\there";
  s.preset.order = 0;
  s.preset.sum = 0x0123456789abcdefull;
  LiveSetup back;
  SetupLoadReport r;
  REQUIRE(parse_setup_json(setup_to_json(s), back, r));
  CHECK(r.notes.empty());
  CHECK(back.preset == s.preset);
  // No name: no block written, none read.
  s.preset = {};
  REQUIRE(parse_setup_json(setup_to_json(s), back, r));
  CHECK(back.preset == PresetTag{});
  CHECK(setup_to_json(s).find("\"preset\"") == std::string::npos);
}

TEST_CASE("B6.1 the fingerprint ignores the view and the name, and nothing else") {
  const LiveSetup a = factory(2);
  LiveSetup b = a;
  b.view.scale = 1.75;
  b.view.orbit_trace = !a.view.orbit_trace;
  b.preset.name = "other";
  CHECK(preset_fingerprint(a) == preset_fingerprint(b));
  CHECK(preset_sum(a) == preset_sum(b));
  b.tempo.swing = a.tempo.swing + 1.0;
  CHECK(preset_fingerprint(a) != preset_fingerprint(b));
  LiveSetup c = a;
  c.balls[0].init.x0 = std::nextafter(c.balls[0].init.x0, 100.0);
  CHECK(preset_sum(a) != preset_sum(c));
}
