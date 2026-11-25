// SPDX-License-Identifier: GPL-3.0-only
// B7.2: where each note is (note_guide.hpp). For every scale and range, each guide line rises
// at a zone edge exactly as the audio thread cuts the zones (zone_of_x: the note outward of
// the edge from x on, the one inward just below it), and ends on the curve where it crosses
// that x lowest; each key is the note its zone plays. Classic shows nothing; odd input does
// no harm.
#include "note_guide.hpp"
#include "pitch_map.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace bounce::plugin;
namespace curve = bounce::core::curve;

namespace {

// The editor's paper at its base size (PluginEditor.cpp: 1196 × 370 px, y −0.8 … 8, a unit
// as long across as up).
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

curve::CompiledPiecewiseBezier quads(const std::vector<std::array<curve::Vec2, 3>>& pts) {
  curve::CompiledPiecewiseBezier c;
  for (const auto& p : pts) {
    c.segments.push_back(curve::compile_quadratic_bezier(p[0], p[1], p[2]));
  }
  return c;
}

// Lines the presets and the default use (assets/presets, live_playback.cpp), and a cubic.
std::vector<curve::CompiledPiecewiseBezier> lines() {
  std::vector<curve::CompiledPiecewiseBezier> out;
  out.push_back(quads({{{{-6, 6}, {-3, 0.5}, {0, 0.5}}}, {{{0, 0.5}, {3, 0.5}, {6, 6}}}})); // default
  out.push_back(quads({{{{-6, 9.5}, {-1.2, -2.5}, {0, 0.4}}}, {{{0, 0.4}, {1.2, -2.5}, {6, 9.5}}}})); // Glass
  out.push_back(quads({{{{-6, 9.5}, {-2.5, -3}, {0, 0.3}}}, {{{0, 0.3}, {2.5, -3}, {6, 9.5}}}})); // Tide
  out.push_back(quads({{{{-5.6, 9.5}, {-5.6, 5}, {-5.6, 0.5}}},
                       {{{-5.6, 0.5}, {0, 0.5}, {5.6, 0.5}}},
                       {{{5.6, 0.5}, {5.6, 5}, {5.6, 9.5}}}})); // Mirrored run (a box)
  curve::CompiledPiecewiseBezier cubic;
  cubic.segments.push_back(curve::compile_cubic_bezier({-7, 7}, {-2, -4}, {2, 9}, {7, 1}));
  out.push_back(cubic);
  return out;
}

// The lowest y where `c` crosses x, found by brute force: every segment sampled finely, the
// chords crossing x interpolated (an independent check of lowest_crossing).
bool brute_lowest(const curve::CompiledPiecewiseBezier& c, double x, double& y) {
  bool found = false;
  constexpr int kSamples = 20000;
  for (const auto& seg : c.segments) {
    auto p0 = curve::eval(seg, 0.0);
    for (int i = 1; i <= kSamples; ++i) {
      const auto p1 = curve::eval(seg, static_cast<double>(i) / kSamples);
      const bool cross = (p0.x - x) * (p1.x - x) <= 0.0;
      if (cross) {
        const double t = p1.x == p0.x ? 0.0 : (x - p0.x) / (p1.x - p0.x);
        const double yy = p0.y + t * (p1.y - p0.y);
        if (!found || yy < y) {
          y = yy;
          found = true;
        }
      }
      p0 = p1;
    }
  }
  return found;
}

PitchMap pitch(ScaleKind scale, int range, int root = 48, int transpose = 0, double w = 6.0,
               std::uint16_t custom = kAllSemitones) {
  PitchMap m;
  m.scale = scale;
  m.range_octaves = range;
  m.root = root;
  m.transpose = transpose;
  m.field_half_width = w;
  m.custom_mask = custom;
  return m;
}

} // namespace

TEST_CASE("B7.2 the lowest crossing of the line at x") {
  const auto all = lines();
  double y = 0.0;
  REQUIRE(guide::lowest_crossing(all[0], 0.0, y));
  CHECK(y == doctest::Approx(0.5).epsilon(1e-12));
  REQUIRE(guide::lowest_crossing(all[0], 6.0, y));
  CHECK(y == doctest::Approx(6.0).epsilon(1e-12));
  CHECK_FALSE(guide::lowest_crossing(all[0], 6.5, y));
  // The box: at its wall's x the wall runs from 0.5 to 9.5; the lowest is the floor's corner.
  REQUIRE(guide::lowest_crossing(all[3], 5.6, y));
  CHECK(y == doctest::Approx(0.5).epsilon(1e-12));
  REQUIRE(guide::lowest_crossing(all[3], -2.0, y));
  CHECK(y == doctest::Approx(0.5).epsilon(1e-12));
  // Against brute force, across the paper, every line.
  int checked = 0;
  for (const auto& c : all) {
    for (double x = -7.5; x <= 7.5; x += 0.37) {
      double a = 0.0, b = 0.0;
      const bool fa = guide::lowest_crossing(c, x, a);
      const bool fb = brute_lowest(c, x, b);
      CHECK(fa == fb);
      if (fa && fb) {
        CHECK(std::abs(a - b) < 1e-6);
        ++checked;
      }
    }
  }
  MESSAGE("lowest crossings checked against brute force: " << checked);
  // Odd input: nothing found, nothing thrown.
  CHECK_FALSE(guide::lowest_crossing(all[0], std::numeric_limits<double>::quiet_NaN(), y));
  CHECK_FALSE(guide::lowest_crossing(curve::CompiledPiecewiseBezier{}, 0.0, y));
}

TEST_CASE("B7.2 each line meets the curve where its note sounds, every scale and range") {
  const auto view = paper_view();
  const auto all = lines();
  const std::uint16_t customs[] = {0x0001, 0x0189 /* Glass: 0 3 7 8 */, 0x0fff, 0x0a52};
  long lines_checked = 0, met = 0, setups = 0;
  guide::NoteGuide g;
  for (int s = 0; s < kScaleKindCount; ++s) {
    for (const std::uint16_t custom : customs) {
      if (static_cast<ScaleKind>(s) != ScaleKind::Custom && custom != customs[0]) {
        continue;
      }
      for (int range = kMinRangeOctaves; range <= kMaxRangeOctaves; ++range) {
        for (const int root : {0, 48, 61, 127}) {
          for (const int transpose : {-24, 0, 12}) {
            for (const double w : {6.0, 5.6, 3.1}) {
              const PitchMap m =
                  pitch(static_cast<ScaleKind>(s), range, root, transpose, w, custom);
              const int n = zone_count(m);
              for (const auto& c : all) {
                {
                  ++setups;
                  guide::build(g, guide::Look::Keys, m, c, view);
                  REQUIRE(g.look == guide::Look::Keys);
                  REQUIRE(g.zones == n);
                  // One key per zone and side, the Root's across the centre; each the note its
                  // zone plays, from its zone's edge to the next.
                  CHECK(static_cast<int>(g.keys.size()) == 2 * n - 1);
                  // B7.11: and the field's outer edge, ±W, on each side.
                  CHECK(static_cast<int>(g.lines.size()) == 2 * n);
                  for (const auto& k : g.keys) {
                    CHECK(k.note == zone_pitch(m, k.zone));
                    CHECK(k.x1 > k.x0);
                    CHECK(k.root == (k.zone % notes_per_octave(scale_mask(m)) == 0));
                    const double lo = zone_lower_bound(w, n, k.zone);
                    const double hi =
                        k.zone + 1 < n ? zone_lower_bound(w, n, k.zone + 1) : lo + w / n;
                    if (k.side == 0) {
                      CHECK(k.zone == 0);
                      CHECK(k.x0 == view.sx(-hi));
                      CHECK(k.x1 == view.sx(hi));
                    } else {
                      CHECK(k.x0 == view.sx(k.side > 0 ? lo : -hi));
                      CHECK(k.x1 == view.sx(k.side > 0 ? hi : -lo));
                    }
                  }
                  for (const auto& l : g.lines) {
                    ++lines_checked;
                    const double a = std::fabs(l.x);
                    // Its x is a zone edge, bit for bit as the audio thread cuts the zones:
                    // the note outward of it from x on, the one inward just below.
                    REQUIRE(l.edge >= 1);
                    REQUIRE(l.edge <= n);
                    if (l.edge == n) {
                      // B7.11: the outer edge, x = ±W: the top zone on both sides of it.
                      CHECK(a == w);
                      CHECK(zone_of_x(l.x, w, n) == n - 1);
                      CHECK(zone_of_x(std::nextafter(a, 0.0), w, n) == n - 1);
                      CHECK(l.lit_a == n - 1);
                      CHECK(l.lit_b == -1);
                    } else {
                      CHECK(a == zone_lower_bound(w, n, l.edge));
                      CHECK(zone_of_x(l.x, w, n) == l.edge);
                      CHECK(zone_of_x(std::nextafter(a, 0.0), w, n) == l.edge - 1);
                      // Lit by the two zones it parts.
                      CHECK(l.lit_a == l.edge - 1);
                      CHECK(l.lit_b == l.edge);
                    }
                    // Darker at an octave of the Root.
                    CHECK(l.octave == (l.edge % notes_per_octave(scale_mask(m)) == 0));
                    // It rises straight from the keyboard and ends on the curve, at its own x.
                    CHECK(l.foot_x == view.sx(l.x));
                    CHECK(l.top_x == view.sx(l.x));
                    CHECK(l.foot_y == g.band_top);
                    double y = 0.0;
                    const bool meets = guide::lowest_crossing(c, l.x, y);
                    CHECK(l.meets == meets);
                    if (meets) {
                      ++met;
                      CHECK(l.y == y);
                      CHECK(l.top_y == view.sy(y) + guide::kTopGap);
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
  MESSAGE("setups " << setups << ", lines " << lines_checked << ", meeting the curve " << met);
  CHECK(met > 0);
}

TEST_CASE("B7.2 the guide's tops against brute force, and what it shows") {
  const auto view = paper_view();
  const auto all = lines();
  guide::NoteGuide g;
  int checked = 0;
  for (const auto& c : all) {
    for (const int range : {1, 4}) {
      guide::build(g, guide::Look::Keys, pitch(ScaleKind::Major, range), c, view);
      for (const auto& l : g.lines) {
        double b = 0.0;
        CHECK(l.meets == brute_lowest(c, l.x, b));
        if (l.meets) {
          CHECK(std::abs(l.y - b) < 1e-6);
          ++checked;
        }
      }
    }
  }
  MESSAGE("guide tops checked against brute force: " << checked);

  // The default line, C major over 2 octaves: 15 zones; the keyboard along the foot.
  guide::build(g, guide::Look::Keys, pitch(ScaleKind::Major, 2), all[0], view);
  CHECK(g.zones == 15);
  CHECK(g.band_top == doctest::Approx(view.height - 1.0 - guide::kKeysBand));
  int shown = 0;
  for (const auto& l : g.lines) {
    shown += l.shown() ? 1 : 0;
  }
  CHECK(shown == 30); // every edge within |x| < 6 rises to the bowl, and ±6 meets its ends
  int octave_lines = 0;
  for (const auto& l : g.lines) {
    octave_lines += l.octave ? 1 : 0;
  }
  CHECK(octave_lines == 4); // C4's and C5's lower edges, on each side

  // Classic, Off, a zero-sized view: nothing.
  PitchMap classic = pitch(ScaleKind::Major, 2);
  classic.source = PitchSource::Classic;
  guide::build(g, guide::Look::Keys, classic, all[0], view);
  CHECK(g.look == guide::Look::Off);
  CHECK(g.keys.empty());
  CHECK(g.lines.empty());
  guide::build(g, guide::Look::Off, pitch(ScaleKind::Major, 2), all[0], view);
  CHECK(g.keys.empty());
  guide::build(g, guide::Look::Keys, pitch(ScaleKind::Major, 2), all[0], ink::View{});
  CHECK(g.keys.empty());
  // Odd pitch fields are sanitized, a line with no segments meets nothing.
  PitchMap odd = pitch(ScaleKind::Chromatic, 99, 300, 99, std::numeric_limits<double>::quiet_NaN());
  guide::build(g, guide::Look::Keys, odd, curve::CompiledPiecewiseBezier{}, view);
  CHECK(g.zones == zone_count(sanitized(odd)));
  for (const auto& l : g.lines) {
    CHECK_FALSE(l.meets);
    CHECK_FALSE(l.shown());
  }
}
