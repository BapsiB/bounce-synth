// SPDX-License-Identifier: GPL-3.0-only
// B7.11: the note zones' width W. Fit makes W the line's outermost reach, so the line's
// outermost point plays the top note and the guide's outer line meets it; W is saved with the
// setup (Fit too, written only when on), setups saved before keep W as saved; a change of W
// while running is heard from the next hits and replays the same.
#include "live_playback.hpp"
#include "note_guide.hpp"
#include "pitch_map.hpp"
#include "plugin_test_util.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace bounce::plugin;
namespace curve = bounce::core::curve;

namespace {

curve::CompiledPiecewiseBezier quads(const std::vector<std::array<curve::Vec2, 3>>& pieces) {
  curve::CompiledPiecewiseBezier c;
  for (const auto& p : pieces) {
    c.segments.push_back(curve::compile_quadratic_bezier(p[0], p[1], p[2]));
  }
  return c;
}

// max |x| over the curve by sampling (an independent check of line_reach).
double brute_reach(const curve::CompiledPiecewiseBezier& c) {
  double r = 0.0;
  for (const auto& seg : c.segments) {
    for (int i = 0; i <= 200000; ++i) {
      r = std::max(r, std::fabs(curve::eval(seg, i / 200000.0).x));
    }
  }
  return r;
}

ink::View paper_view() {
  ink::View v;
  v.width = 1196.0;
  v.height = 370.0;
  v.y_min = -0.8;
  v.y_max = 8.0;
  const double k = v.height / (v.y_max - v.y_min);
  v.x_min = -0.5 * v.width / k;
  v.x_max = 0.5 * v.width / k;
  return v;
}

} // namespace

TEST_CASE("B7.11 the line's reach") {
  // The default line's ends, ±6.
  const auto def = make_default_live_setup();
  CHECK(line_reach(def.curve) == 6.0);
  // A piece bulging outward past its ends: its turn, x = −7.5 at s = ½.
  const auto bulge = quads({{{{-6, 0}, {-9, 3}, {-6, 6}}}, {{{-6, 6}, {0, 6}, {5, 6}}}});
  CHECK(line_reach(bulge) == doctest::Approx(7.5).epsilon(1e-15));
  // Random quadratics and cubics: within sampling of brute force, never less.
  std::mt19937_64 rng(0xB711);
  std::uniform_real_distribution<double> u(-10.0, 10.0);
  for (int i = 0; i < 200; ++i) {
    curve::CompiledPiecewiseBezier c;
    c.segments.push_back(i % 2 == 0
                             ? curve::compile_quadratic_bezier({u(rng), u(rng)}, {u(rng), u(rng)},
                                                               {u(rng), u(rng)})
                             : curve::compile_cubic_bezier({u(rng), u(rng)}, {u(rng), u(rng)},
                                                           {u(rng), u(rng)}, {u(rng), u(rng)}));
    const double r = line_reach(c);
    const double b = brute_reach(c);
    CHECK(r >= b - 1e-12);
    CHECK(r - b < 1e-6);
  }
  CHECK(line_reach(curve::CompiledPiecewiseBezier{}) == 0.0);
}

TEST_CASE("B7.11 Fit: the outermost point plays the top note, the guide's outer line meets it") {
  const auto view = paper_view();
  guide::NoteGuide g;
  // The default line, then lopsided ones whose outermost end is left, right or past ±6.
  std::vector<curve::CompiledPiecewiseBezier> lines;
  lines.push_back(make_default_live_setup().curve);
  lines.push_back(quads({{{{-9.3, 7.5}, {-4, -1}, {0, 0.5}}}, {{{0, 0.5}, {3, 0.5}, {5.2, 6}}}}));
  lines.push_back(quads({{{{-4.1, 7.5}, {-3, -1}, {0, 0.5}}}, {{{0, 0.5}, {6, 0.5}, {11.7, 7.9}}}}));
  lines.push_back(quads({{{{-2.2, 3}, {-1, -0.5}, {0, 0.3}}}, {{{0, 0.3}, {1.4, 1}, {2.5, 4}}}}));
  int checked = 0;
  for (const auto& line : lines) {
    for (const ScaleKind scale : {ScaleKind::Major, ScaleKind::Chromatic, ScaleKind::Pentatonic}) {
      for (const int range : {1, 2, 4}) {
        LiveSetup s = make_default_live_setup();
        s.curve = line;
        s.pitch.scale = scale;
        s.pitch.range_octaves = range;
        s.pitch.field_fit = true;
        s.pitch.field_half_width = 6.0;
        fit_zones(s);
        const double w = s.pitch.field_half_width;
        CHECK(w == line_reach(line));
        const int n = zone_count(s.pitch);
        int top = 0;
        for (int z = 0; z < n; ++z) {
          top = std::max(top, zone_pitch(s.pitch, z));
        }
        // The outermost end (the first piece's start or the last's end).
        const auto a = line.segments.front().control[0];
        const auto b = line.segments.back().control[2];
        const auto end = std::fabs(a.x) >= std::fabs(b.x) ? a : b;
        CHECK(std::fabs(end.x) == w);
        CHECK(position_pitch(s.pitch, end.x) == top);
        // The guide's outer line on that side: at ±W, meeting the curve at the end.
        guide::build(g, guide::Look::Keys, s.pitch, line, view);
        bool found = false;
        for (const auto& l : g.lines) {
          if (l.edge == n && (l.x < 0.0) == (end.x < 0.0)) {
            found = true;
            CHECK(l.x == end.x);
            CHECK(l.meets);
            double y = 0.0;
            CHECK(guide::lowest_crossing(line, end.x, y));
            CHECK(l.y == y);
            CHECK(l.y <= end.y);
            ++checked;
          }
        }
        CHECK(found);
      }
    }
  }
  MESSAGE("fitted setups checked: " << checked);
  // Without Fit, nothing moves; a line with no reach keeps the narrowest W.
  LiveSetup s = make_default_live_setup();
  s.pitch.field_half_width = 4.0;
  fit_zones(s);
  CHECK(s.pitch.field_half_width == 4.0);
  s.pitch.field_fit = true;
  s.curve = quads({{{{0, 1}, {0, 2}, {0, 3}}}});
  fit_zones(s);
  CHECK(s.pitch.field_half_width == kMinFieldHalfWidth);
}

TEST_CASE("B7.11 W and Fit saved with the setup; setups saved before keep W") {
  // Fit off (every setup saved before B7.11): no "field_fit" in the text, W as saved.
  LiveSetup s = make_default_live_setup();
  s.pitch.field_half_width = 8.25;
  const auto fixed_text = setup_to_json(s);
  CHECK(fixed_text.find("field_fit") == std::string::npos);
  CHECK(fixed_text.find(R"("field_half_width": 8.25})") != std::string::npos);
  LiveSetup back;
  SetupLoadReport report;
  REQUIRE(parse_setup_json(fixed_text, back, report));
  CHECK(back.pitch.field_half_width == 8.25);
  CHECK_FALSE(back.pitch.field_fit);
  // Fit on: written, read back, W the line's reach.
  s.curve = quads({{{{-9.3, 7.5}, {-4, -1}, {0, 0.5}}}, {{{0, 0.5}, {3, 0.5}, {5.2, 6}}}});
  s.pitch.field_fit = true;
  recompute_domain(s);
  fit_zones(s);
  const auto fit_text = setup_to_json(s);
  CHECK(fit_text.find(R"(, "field_fit": true})") != std::string::npos);
  REQUIRE(parse_setup_json(fit_text, back, report));
  CHECK(report.notes.empty());
  CHECK(back.pitch.field_fit);
  CHECK(back.pitch.field_half_width == 9.3);
  CHECK(setup_to_json(back) == fit_text);
  // A wrong value is noted and changes nothing.
  std::string bad = fit_text;
  bad.replace(bad.find("\"field_fit\": true"), 17, "\"field_fit\": 3");
  REQUIRE(parse_setup_json(bad, back, report));
  CHECK_FALSE(back.pitch.field_fit);
  CHECK(back.pitch.field_half_width == 9.3);
  CHECK_FALSE(report.notes.empty());
}

namespace {

struct ParamsSource final : RtParamSource {
  RtParamValues v{};
  RtParamValues read() const noexcept override { return v; }
};

// `setup` from Run on, its W changed to `w_after` at `switch_s` (as the processor's atomic
// does: read at the next block).
std::vector<MidiEmit> play_switch(const LiveSetup& setup, double w_after, double switch_s,
                                  double seconds) {
  constexpr double kSr = 48000.0;
  constexpr int kN = 64;
  static MidiEmitBuffer out;
  ParamsSource src;
  src.v.has_pitch = true;
  src.v.pitch = pitch_params_of(setup.pitch);
  src.v.run = true;
  src.v.gravity = setup.gravity;
  src.v.ball_count = static_cast<int>(setup.balls.size()); // B7.9: every ball (D60)
  src.v.notes = setup.notes;
  RtEngine engine(setup);
  engine.load(setup, false);
  engine.bind_params(&src);
  std::vector<MidiEmit> all;
  const int blocks = static_cast<int>(seconds * kSr / kN);
  for (int b = 0; b < blocks; ++b) {
    if (static_cast<double>(b) * kN / kSr >= switch_s) {
      src.v.pitch.field_half_width = w_after;
    }
    engine.process(kN, kSr, out);
    all.insert(all.end(), out.begin(), out.end());
  }
  return all;
}

} // namespace

TEST_CASE("B7.11 W changed while running: heard from the next hits, replayed the same") {
  LiveSetup s = make_default_live_setup();
  // A flat line over [−7, 7], six balls across it.
  s.curve.segments[0].control[0] = {-7.0, 0.0};
  s.curve.segments[0].control[1] = {-3.5, 0.0};
  s.curve.segments[0].control[2] = {0.0, 0.0};
  s.curve.segments[1].control[1] = {3.5, 0.0};
  s.curve.segments[1].control[2] = {7.0, 0.0};
  sync_shared_controls(s);
  recompute_domain(s);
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
  LiveSetup wide = s;
  wide.pitch.field_half_width = 7.0; // Fit's W for this line
  const double sw = 1.5;
  const auto narrow_run = play_switch(s, 6.0, 1e9, 3.0);
  const auto wide_run = play_switch(wide, 7.0, 1e9, 3.0);
  const auto a = play_switch(s, 7.0, sw, 3.0);
  const auto b = play_switch(s, 7.0, sw, 3.0);
  REQUIRE(a.size() == b.size());
  bool same = true;
  for (std::size_t i = 0; i < a.size(); ++i) {
    same = same && a[i].kind == b[i].kind && a[i].pitch == b[i].pitch &&
           a[i].ball_id == b[i].ball_id && a[i].sample_offset == b[i].sample_offset &&
           test::same_bits(a[i].t, b[i].t);
  }
  CHECK(same); // the same edit replays bit for bit
  REQUIRE(a.size() == narrow_run.size());
  REQUIRE(a.size() == wide_run.size());
  int ons_after = 0, changed = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    CHECK(test::same_bits(a[i].t, narrow_run[i].t)); // the balls move as before
    if (a[i].kind != MidiEmitKind::NoteOn) {
      continue;
    }
    if (a[i].t >= sw) {
      ++ons_after;
      CHECK(a[i].pitch == wide_run[i].pitch); // cut as W = 7 cuts
      changed += a[i].pitch != narrow_run[i].pitch ? 1 : 0;
    } else {
      CHECK(a[i].pitch == narrow_run[i].pitch);
    }
  }
  CHECK(ons_after > 0);
  CHECK(changed > 0);
  MESSAGE("6 balls, 3 s, W 6 -> 7 at 1.5 s: " << ons_after << " note-ons after, " << changed
                                               << " of them another note");
}
