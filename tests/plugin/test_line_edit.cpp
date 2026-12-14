// SPDX-License-Identifier: GPL-3.0-only
// B7.4: adding and removing points on the line. A split keeps the shape (de Casteljau) and
// changes no note; a joint removed and put back gives the piece it came from; the limits
// (64 pieces, the ends stay, no piece too short) hold; 1000 random adds and removes never give
// the engine an invalid line; an edited line replays the same MIDI twice.
#include "line_edit.hpp"
#include "line_shapes.hpp"
#include "live_playback.hpp"
#include "pitch_map.hpp"
#include "plugin_test_util.hpp"
#include "presets.hpp"
#include "rt_engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <tuple>
#include <vector>

using namespace bounce::plugin;
namespace curve = bounce::core::curve;

namespace {

double gap(curve::Vec2 a, curve::Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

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

// `seconds` of MIDI from t = 0, as processBlock makes it with no host (48 kHz × 512).
std::vector<MidiEmit> play(const LiveSetup& setup, double seconds) {
  static MidiEmitBuffer out;
  SetupParams params(setup);
  RtEngine engine(setup);
  engine.bind_params(&params);
  engine.load(setup, true);
  std::vector<MidiEmit> all;
  const long blocks = static_cast<long>(seconds * 48000.0 / 512.0);
  for (long b = 0; b < blocks; ++b) {
    engine.process(512, 48000.0, out);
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
        !test::same_bits(x.t, y.t)) {
      return false;
    }
  }
  return true;
}

// The same notes (kind and key, in the same order), each within one sample; `worst` the
// largest time apart (s), `first_off` the first note that differs (−1: none). The ball a note
// came from is not MIDI: mirrored twins striking one key on one sample send one note (D39),
// credited to whichever the search met first, and a split renumbers the pieces it orders by.
struct NotesApart {
  bool same = true;
  double worst = 0.0;
  long first_off = -1;
  double first_off_t = 0.0;
};
NotesApart compare_notes(const std::vector<MidiEmit>& a, const std::vector<MidiEmit>& b) {
  NotesApart r;
  const std::size_t n = std::min(a.size(), b.size());
  for (std::size_t i = 0; i < n; ++i) {
    const double dt = std::fabs(a[i].t - b[i].t);
    const bool ok = a[i].kind == b[i].kind && a[i].pitch == b[i].pitch &&
                    a[i].velocity == b[i].velocity && a[i].channel == b[i].channel &&
                    dt <= 1.0 / 48000.0;
    if (!ok) {
      r.same = false;
      r.first_off = static_cast<long>(i);
      r.first_off_t = std::min(a[i].t, b[i].t);
      return r;
    }
    r.worst = std::max(r.worst, dt);
  }
  if (a.size() != b.size()) {
    r.same = false;
    r.first_off = static_cast<long>(n);
    r.first_off_t = n < a.size() ? a[n].t : b[n].t;
  }
  return r;
}

// Notes struck at one instant (a chord: Nautilus) have no order of their own; rounding
// decides which is sent first. Put each such run in one order, so that two plays compare.
std::vector<MidiEmit> chords_in_order(std::vector<MidiEmit> e) {
  for (std::size_t i = 0; i < e.size();) {
    std::size_t j = i + 1;
    while (j < e.size() && e[j].t - e[i].t < 1e-9) {
      ++j;
    }
    std::stable_sort(e.begin() + static_cast<std::ptrdiff_t>(i),
                     e.begin() + static_cast<std::ptrdiff_t>(j),
                     [](const MidiEmit& a, const MidiEmit& b) {
                       return std::tie(a.pitch, a.kind, a.velocity) <
                              std::tie(b.pitch, b.kind, b.velocity);
                     });
    i = j;
  }
  return e;
}

void normalise_line(LiveSetup& s) {
  sync_shared_controls(s);
  recompute_domain(s);
  fit_zones(s);
}

} // namespace

TEST_CASE("B7.4 a split keeps the shape; the joint removed gives the piece back") {
  std::mt19937_64 rng(0xB74);
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  std::uniform_real_distribution<double> tt(0.05, 0.95);
  double worst_shape = 0.0;
  double worst_back = 0.0;
  int splits = 0;
  for (int i = 0; i < 2000; ++i) {
    curve::CompiledPiecewiseBezier line;
    line.segments.push_back(
        curve::compile_quadratic_bezier({u(rng), u(rng)}, {u(rng), u(rng)}, {u(rng), u(rng)}));
    const auto before = line;
    const double t = tt(rng);
    if (split_line_piece(line, 0, t) != LineEditResult::Done) {
      continue; // a piece too short there
    }
    ++splits;
    REQUIRE(line.segments.size() == 2);
    CHECK(line_valid(line));
    // Each half traces the original: half a at s is the original at s·t, half b at t + s(1 − t).
    for (int k = 0; k <= 50; ++k) {
      const double s = k / 50.0;
      worst_shape = std::max(worst_shape, gap(curve::eval(line.segments[0], s),
                                              curve::eval(before.segments[0], s * t)));
      worst_shape = std::max(worst_shape, gap(curve::eval(line.segments[1], s),
                                              curve::eval(before.segments[0], t + s * (1.0 - t))));
    }
    // The ends stay bit for bit; the joint lies on the curve at t.
    CHECK(test::same_bits(line.segments[0].control[0].x, before.segments[0].control[0].x));
    CHECK(test::same_bits(line.segments[1].control[2].y, before.segments[0].control[2].y));
    CHECK(gap(line.segments[0].control[2], curve::eval(before.segments[0], t)) < 1e-13);
    // Removed again: the tangents meet at the original middle control.
    REQUIRE(remove_line_joint(line, 1) == LineEditResult::Done);
    REQUIRE(line.segments.size() == 1);
    for (int c = 0; c < 3; ++c) {
      worst_back = std::max(worst_back, gap(line.segments[0].control[static_cast<std::size_t>(c)],
                                            before.segments[0].control[static_cast<std::size_t>(c)]));
    }
  }
  MESSAGE(splits << " random splits: halves off the original by at most " << worst_shape
                 << " world units; split then removed: controls back within " << worst_back);
  CHECK(splits > 1900);
  CHECK(worst_shape < 1e-12);
  CHECK(worst_back < 1e-9);
}

TEST_CASE("B7.4 a flat or upright piece splits into flat or upright halves, exactly") {
  std::mt19937_64 rng(0xF1A7);
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  std::uniform_real_distribution<double> tt(0.05, 0.95);
  int flat = 0, upright = 0;
  for (int i = 0; i < 1000; ++i) {
    const double y = u(rng), x = u(rng);
    curve::CompiledPiecewiseBezier a, b;
    a.segments.push_back(curve::compile_quadratic_bezier({u(rng), y}, {u(rng), y}, {u(rng), y}));
    b.segments.push_back(curve::compile_quadratic_bezier({x, u(rng)}, {x, u(rng)}, {x, u(rng)}));
    const double t = tt(rng);
    if (split_line_piece(a, 0, t) == LineEditResult::Done) {
      bool same = true;
      for (const auto& seg : a.segments) {
        for (int c = 0; c < 3; ++c) {
          same = same && test::same_bits(seg.control[static_cast<std::size_t>(c)].y, y);
        }
      }
      CHECK(same);
      ++flat;
    }
    if (split_line_piece(b, 0, t) == LineEditResult::Done) {
      bool same = true;
      for (const auto& seg : b.segments) {
        for (int c = 0; c < 3; ++c) {
          same = same && test::same_bits(seg.control[static_cast<std::size_t>(c)].x, x);
        }
      }
      CHECK(same);
      ++upright;
    }
  }
  CHECK(flat > 900);
  CHECK(upright > 900);
}

TEST_CASE("B7.4 the limits: 64 pieces at most, the ends stay, no piece too short") {
  LiveSetup s = make_default_live_setup();
  auto& line = s.curve;
  // The ends and the middle controls are no joints.
  CHECK(remove_line_joint(line, 0) == LineEditResult::NotAJoint);
  CHECK(remove_line_joint(line, 2) == LineEditResult::NotAJoint);
  CHECK(remove_line_joint(line, -1) == LineEditResult::NotAJoint);
  CHECK(line.segments.size() == 2);
  // Too near an end: refused, the line unchanged.
  const auto kept = line;
  CHECK(split_line_piece(line, 0, 1e-4) == LineEditResult::TooShort);
  CHECK(split_line_piece(line, 1, 1.0 - 1e-4) == LineEditResult::TooShort);
  CHECK(split_line_piece(line, 0, 0.0) == LineEditResult::TooShort);
  CHECK(split_line_piece(line, 5, 0.5) == LineEditResult::TooShort);
  CHECK(line.segments.size() == kept.segments.size());
  // Up to 64 pieces, splitting the longest each time; the 65th refused.
  while (static_cast<int>(line.segments.size()) < kMaxLinePieces) {
    int longest = 0;
    double len = -1.0;
    for (int i = 0; i < static_cast<int>(line.segments.size()); ++i) {
      const auto& c = line.segments[static_cast<std::size_t>(i)].control;
      const double l = gap(c[0], c[2]);
      if (l > len) {
        len = l;
        longest = i;
      }
    }
    REQUIRE(split_line_piece(line, longest, 0.5) == LineEditResult::Done);
  }
  CHECK(line.segments.size() == 64);
  CHECK(line_valid(line));
  CHECK(split_line_piece(line, 10, 0.5) == LineEditResult::TooManyPieces);
  CHECK(line.segments.size() == 64);
  // Down to one piece: no joint left to remove.
  while (line.segments.size() > 1) {
    REQUIRE(remove_line_joint(line, static_cast<int>(line.segments.size()) / 2) ==
            LineEditResult::Done);
    CHECK(line_valid(line));
  }
  CHECK(remove_line_joint(line, 1) == LineEditResult::NotAJoint);
  CHECK(line_point_count(line) == 2);
  // Back to one piece from the default bowl: its ends are the bowl's rims.
  CHECK(line.segments[0].control[0].x == -6.0);
  CHECK(line.segments[0].control[2].x == 6.0);
}

TEST_CASE("B7.4 a removed joint of an S or of parallel ends: one finite piece between the ends") {
  // An S: the outer tangents do not meet ahead of both ends.
  curve::CompiledPiecewiseBezier s_line;
  s_line.segments.push_back(curve::compile_quadratic_bezier({-4, 0}, {-2, 3}, {0, 2}));
  s_line.segments.push_back(curve::compile_quadratic_bezier({0, 2}, {2, 1}, {4, 4}));
  REQUIRE(remove_line_joint(s_line, 1) == LineEditResult::Done);
  CHECK(line_valid(s_line));
  CHECK(s_line.segments[0].control[0].x == -4.0);
  CHECK(s_line.segments[0].control[2].y == 4.0);
  // Parallel ends (a step): fitted, finite.
  curve::CompiledPiecewiseBezier step;
  step.segments.push_back(curve::compile_quadratic_bezier({-4, 0}, {-2, 0}, {0, 1}));
  step.segments.push_back(curve::compile_quadratic_bezier({0, 1}, {2, 2}, {4, 2}));
  REQUIRE(remove_line_joint(step, 1) == LineEditResult::Done);
  CHECK(line_valid(step));
  // A piece shrunk to a point (all three controls together) next to a real one.
  curve::CompiledPiecewiseBezier dot;
  dot.segments.push_back(curve::compile_quadratic_bezier({1, 1}, {1, 1}, {1, 1}));
  dot.segments.push_back(curve::compile_quadratic_bezier({1, 1}, {2, 0}, {3, 1}));
  REQUIRE(remove_line_joint(dot, 1) == LineEditResult::Done);
  CHECK(line_valid(dot));
}

TEST_CASE("B7.4 the nearest point on the line, in the view's pixels") {
  const LiveSetup s = make_default_live_setup();
  const double kx = 88.0, ky = 42.0; // pixels per world unit across and up (any two)
  std::mt19937_64 rng(74);
  std::uniform_real_distribution<double> uu(0.02, 0.98);
  for (int i = 0; i < 200; ++i) {
    const int seg = i % 2;
    const double t = uu(rng);
    const auto& c = s.curve.segments[static_cast<std::size_t>(seg)];
    const auto p = curve::eval(c, t);
    const auto d = curve::deriv(c, t);
    // 3 px off the curve, square to it in the view.
    const double nx = -d.y * ky, ny = d.x * kx; // the normal in pixels
    const double nl = std::hypot(nx, ny);
    const double wx = p.x + 3.0 * (nx / nl) / kx;
    const double wy = p.y + 3.0 * (ny / nl) / ky;
    const auto pick = nearest_on_line(s.curve, wx, wy, kx, ky);
    CHECK(pick.segment == seg);
    CHECK(pick.t == doctest::Approx(t).epsilon(1e-6));
    CHECK(pick.distance_px == doctest::Approx(3.0).epsilon(1e-6));
  }
  CHECK(nearest_on_line(curve::CompiledPiecewiseBezier{}, 0, 0, 1, 1).segment == -1);
}

TEST_CASE("B7.4 1000 random adds and removes never give the engine an invalid line") {
  std::mt19937_64 rng(0xB7404);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  LiveSetup s = test::random_live_setup(rng, 3);
  int adds = 0, removes = 0, contacts = 0, max_pieces = 0;
  int refused[5] = {};
  bool all_valid = true;
  bool engine_ok = true;
  for (int op = 0; op < 1000; ++op) {
    if (op % 500 == 499) {
      s = test::random_live_setup(rng, 3); // a fresh line now and then
    }
    const int n = static_cast<int>(s.curve.segments.size());
    // Adds win more often until the line is long, so both ends of the range are reached.
    const bool add = u(rng) < (n < kMaxLinePieces ? 0.85 : 0.3);
    LineEditResult r;
    if (add) {
      const int seg = static_cast<int>(u(rng) * n);
      r = split_line_piece(s.curve, std::min(seg, n - 1), u(rng));
      adds += r == LineEditResult::Done ? 1 : 0;
    } else {
      // Any point, the ends included (they are refused).
      const int p = static_cast<int>(u(rng) * (n + 1));
      r = remove_line_joint(s.curve, std::min(p, n));
      removes += r == LineEditResult::Done ? 1 : 0;
    }
    ++refused[static_cast<int>(r)];
    normalise_line(s);
    max_pieces = std::max(max_pieces, static_cast<int>(s.curve.segments.size()));
    all_valid = all_valid && line_valid(s.curve);
    // The engine takes it: 3 balls for 1 s, every contact on a piece of the line, finite.
    LivePlayback pb;
    pb.reset(s);
    engine_ok = engine_ok && pb.ready();
    for (int k = 1; k <= 4 && engine_ok; ++k) {
      pb.clear_diag_events();
      pb.advance_to(0.25 * k);
      for (const auto& e : pb.diag_events()) {
        ++contacts;
        engine_ok = engine_ok && std::isfinite(e.t) && std::isfinite(e.s) &&
                    std::isfinite(e.impact_speed) && std::isfinite(e.normal_x) &&
                    std::isfinite(e.normal_y);
      }
      for (int b = 0; b < pb.ball_count(); ++b) {
        const auto pose = pb.pose(b, 0.25 * k);
        engine_ok = engine_ok && std::isfinite(pose.pos.x) && std::isfinite(pose.pos.y);
      }
    }
  }
  MESSAGE("1000 random edits: " << adds << " points added, " << removes << " removed; refused: "
                                << refused[static_cast<int>(LineEditResult::NotAJoint)]
                                << " ends, " << refused[static_cast<int>(LineEditResult::TooManyPieces)]
                                << " past 64 pieces, " << refused[static_cast<int>(LineEditResult::TooShort)]
                                << " too short; up to " << max_pieces << " pieces; " << contacts
                                << " contacts in all, played 1 s after each edit");
  CHECK(refused[static_cast<int>(LineEditResult::NotQuadratic)] == 0);
  CHECK(all_valid);
  CHECK(engine_ok);
  CHECK(max_pieces == kMaxLinePieces);
  CHECK(adds > 250);
  CHECK(removes > 150);
}

TEST_CASE("B7.4 an edited line replays the same MIDI twice") {
  LiveSetup s = make_default_live_setup();
  s.line_count = 7;
  regenerate_line_balls(s);
  REQUIRE(split_line_piece(s.curve, 0, 0.4) == LineEditResult::Done);
  // The new joint lifted into a step, then the bowl's bottom joint removed.
  s.curve.segments[0].control[2].y += 1.0;
  normalise_line(s);
  REQUIRE(remove_line_joint(s.curve, 2) == LineEditResult::Done);
  normalise_line(s);
  const auto a = play(s, 30.0);
  const auto b = play(s, 30.0);
  long ons = 0;
  for (const auto& e : a) {
    ons += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
  }
  MESSAGE("edited line, 7 balls, 30 s: " << ons << " note-ons, twice the same: "
                                         << std::string(same_emits(a, b) ? "yes" : "no"));
  CHECK(ons > 50);
  CHECK(same_emits(a, b));
}

// Split piece by piece (one at a time, at t = 0.37: no symmetric place), each 60 s against the
// line as it was. The halves trace the same curve to the last bit or two, not bit for bit, so a
// setup whose balls are chaotic (Weather, Groove, Chimes, Glass: the factory presets made of
// chaos) amplifies that rounding like any other: their notes stay the same for a while, then
// part. Every other setup keeps every note for the whole 60 s.
TEST_CASE("B7.4 a split changes no note over 60 s") {
  struct Case {
    std::string name;
    LiveSetup setup;
    bool chaotic = false;
  };
  std::vector<Case> cases;
  for (const int n : {1, 5, 20}) {
    LiveSetup s = make_default_live_setup();
    s.line_count = n;
    regenerate_line_balls(s);
    cases.push_back({"default line, " + std::to_string(n) + " balls", s, false});
  }
  for (const auto& p : factory_presets()) {
    LiveSetup s;
    SetupLoadReport r;
    REQUIRE(load_preset(p, s, r));
    const bool chaotic = s.preset.name == "Weather" || s.preset.name == "Groove" ||
                         s.preset.name == "Chimes" || s.preset.name == "Glass" ||
                         s.preset.name == "Ducklings" || s.preset.name == "Murmuration";
    cases.push_back({s.preset.name, s, chaotic});
  }
  constexpr double kSeconds = 60.0;
  constexpr double kChaoticSame = 15.0; // a chaotic setup keeps its notes at least this long
  for (const auto& c : cases) {
    CAPTURE(c.name);
    const auto notes = [&](const LiveSetup& s) { return chords_in_order(play(s, kSeconds)); };
    const auto before = notes(c.setup);
    long ons = 0;
    for (const auto& e : before) {
      ons += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
    }
    const int n = static_cast<int>(c.setup.curve.segments.size());
    int same = 0;
    double worst = 0.0;
    double parted = kSeconds; // the earliest note that differs, over every split
    for (int seg = 0; seg < n; ++seg) {
      LiveSetup split = c.setup;
      REQUIRE(split_line_piece(split.curve, seg, 0.37) == LineEditResult::Done);
      normalise_line(split);
      const auto d = compare_notes(before, notes(split));
      same += d.same ? 1 : 0;
      worst = std::max(worst, d.worst);
      if (!d.same) {
        parted = std::min(parted, d.first_off_t);
      }
      if (c.chaotic) {
        CHECK(d.first_off_t >= kChaoticSame);
      } else {
        CHECK(d.same);
      }
    }
    MESSAGE(c.name << ": " << ons << " note-ons in 60 s; " << n << " pieces split one at a time: "
                   << same << " keep every note"
                   << (same < n ? ", the others part from " + std::to_string(parted) + " s"
                                : std::string())
                   << "; worst time apart while the same: " << worst * 1e9 << " ns");
  }
}

TEST_CASE("B7.4 a line point snaps onto a note zone's edge exactly, both sides, within the threshold") {
  PitchMap m{};
  m.source = PitchSource::Position;
  m.field_half_width = 6.0;
  const int n = zone_count(m);
  REQUIRE(n > 2);
  int exact = 0;
  for (int z = 1; z < n; ++z) {
    const double e = zone_lower_bound(m.field_half_width, n, z);
    for (const double side : {-1.0, 1.0}) {
      double out = 0.0;
      // 0.04 world units off, threshold 0.05: lands on the edge, bit for bit, on its side.
      REQUIRE(nearest_zone_edge(m, side * e + 0.04, 0.05, true, out));
      CHECK(test::same_bits(out, side * e));
      // The audio thread's note changes right there (outward of the edge: the higher zone).
      CHECK(zone_of_x(out, m.field_half_width, n) == z);
      CHECK(zone_of_x(std::nextafter(out, 0.0), m.field_half_width, n) == z - 1);
      ++exact;
    }
  }
  double out = 0.0;
  // Halfway between two edges: none within a tight threshold.
  const double mid = 0.5 * (zone_lower_bound(6.0, n, 1) + zone_lower_bound(6.0, n, 2));
  CHECK_FALSE(nearest_zone_edge(m, mid, 0.01, true, out));
  // The outer edge only when asked (not while Fit makes W follow the line).
  CHECK(nearest_zone_edge(m, -5.99, 0.02, true, out));
  CHECK(out == -6.0);
  CHECK_FALSE(nearest_zone_edge(m, -5.99, 0.005, false, out));
  // The centre is not a zone edge; Classic has no zones.
  CHECK_FALSE(nearest_zone_edge(m, 0.001, 0.01, true, out));
  m.source = PitchSource::Classic;
  CHECK_FALSE(nearest_zone_edge(m, zone_lower_bound(6.0, n, 3), 0.05, true, out));
  MESSAGE(n << " zones, W 6: " << exact << " edges found exactly from 0.04 away");
}

// ---- B7.12 (D59): a handle deleted puts its piece straight --------------------------------

namespace {

bool same_vec(curve::Vec2 a, curve::Vec2 b) {
  return test::same_bits(a.x, b.x) && test::same_bits(a.y, b.y);
}

bool same_line(const curve::CompiledPiecewiseBezier& a, const curve::CompiledPiecewiseBezier& b) {
  if (a.segments.size() != b.segments.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.segments.size(); ++i) {
    for (std::size_t c = 0; c < 3; ++c) {
      if (!same_vec(a.segments[i].control[c], b.segments[i].control[c])) {
        return false;
      }
    }
  }
  return true;
}

// n pieces through random joints, each bent by a random handle.
curve::CompiledPiecewiseBezier random_line(std::mt19937_64& rng, int n) {
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  curve::CompiledPiecewiseBezier line;
  curve::Vec2 a{u(rng), u(rng)};
  for (int i = 0; i < n; ++i) {
    const curve::Vec2 b{u(rng), u(rng)};
    line.segments.push_back(curve::compile_quadratic_bezier(a, {u(rng), u(rng)}, b));
    a = b;
  }
  return line;
}

} // namespace

TEST_CASE("B7.12 a deleted handle puts its piece straight; every other control stays bit for bit") {
  std::mt19937_64 rng(0xB712);
  int straightened = 0;
  double worst_off_chord = 0.0;
  for (int i = 0; i < 1000; ++i) {
    const auto before = random_line(rng, 4);
    for (int k = 0; k < 4; ++k) {
      auto line = before;
      REQUIRE(!piece_straight(line.segments[static_cast<std::size_t>(k)]));
      REQUIRE(straighten_line_piece(line, k) == LineEditResult::Done);
      ++straightened;
      CHECK(line_valid(line));
      const auto& seg = line.segments[static_cast<std::size_t>(k)];
      const auto a = seg.control[0];
      const auto b = seg.control[2];
      // The handle at the chord's middle, as line_shapes.cpp's straight() puts it.
      CHECK(same_vec(seg.control[1], {a.x + 0.5 * (b.x - a.x), a.y + 0.5 * (b.y - a.y)}));
      CHECK(piece_straight(seg));
      // Every other control of the line, bit for bit.
      for (int j = 0; j < 4; ++j) {
        for (std::size_t c = 0; c < 3; ++c) {
          if (j != k || c != 1) {
            CHECK(same_vec(line.segments[static_cast<std::size_t>(j)].control[c],
                           before.segments[static_cast<std::size_t>(j)].control[c]));
          }
        }
      }
      // The piece is the chord itself, walked evenly.
      for (int s = 0; s <= 20; ++s) {
        const double t = s / 20.0;
        worst_off_chord = std::max(
            worst_off_chord, gap(curve::eval(seg, t), {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)}));
      }
      // Deleted again: nothing to do, and said so.
      const auto once = line;
      CHECK(straighten_line_piece(line, k) == LineEditResult::Straight);
      CHECK(same_line(line, once));
    }
  }
  auto line = random_line(rng, 2);
  const auto kept = line;
  CHECK(straighten_line_piece(line, -1) != LineEditResult::Done);
  CHECK(straighten_line_piece(line, 2) != LineEditResult::Done);
  CHECK(same_line(line, kept));
  MESSAGE(straightened << " handles deleted: each piece on its chord within " << worst_off_chord
                       << " world units, every other control bit for bit");
  CHECK(worst_off_chord < 1e-13);
}

TEST_CASE("B7.12 a flat or upright piece comes out exactly flat or upright, as the Shapes make it") {
  // The Steps shape is made of straight pieces, flat and upright: none shows a handle. Each one
  // bent, then its handle deleted, gives the shape back bit for bit.
  LiveSetup s = make_default_live_setup();
  REQUIRE(apply_line_shape(s, LineShape::Steps, 4) == ShapeResult::Done);
  const auto shape = s.curve;
  int flat = 0, upright = 0;
  for (std::size_t k = 0; k < shape.segments.size(); ++k) {
    const auto& seg = shape.segments[k];
    CHECK(piece_straight(seg));
    flat += test::same_bits(seg.control[0].y, seg.control[2].y) ? 1 : 0;
    upright += test::same_bits(seg.control[0].x, seg.control[2].x) ? 1 : 0;
    auto line = shape;
    line.segments[k].control[1].x += 0.37;
    line.segments[k].control[1].y += 0.71;
    REQUIRE(!piece_straight(line.segments[k]));
    REQUIRE(straighten_line_piece(line, static_cast<int>(k)) == LineEditResult::Done);
    CHECK(same_line(line, shape));
  }
  MESSAGE("4 steps: " << shape.segments.size() << " pieces (" << flat << " flat, " << upright
                      << " upright), each bent then straightened: the shape back bit for bit");
  CHECK(flat >= 5);
  CHECK(upright >= 6);
  // Random flat and upright pieces with any handle: straightened, every control shares the
  // ends' y (x) bit for bit.
  std::mt19937_64 rng(0xF1A712);
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  for (int i = 0; i < 1000; ++i) {
    const double y = u(rng), x = u(rng);
    curve::CompiledPiecewiseBezier a, b;
    a.segments.push_back(curve::compile_quadratic_bezier({u(rng), y}, {u(rng), u(rng)}, {u(rng), y}));
    b.segments.push_back(curve::compile_quadratic_bezier({x, u(rng)}, {u(rng), u(rng)}, {x, u(rng)}));
    REQUIRE(straighten_line_piece(a, 0) == LineEditResult::Done);
    REQUIRE(straighten_line_piece(b, 0) == LineEditResult::Done);
    CHECK(test::same_bits(a.segments[0].control[1].y, y));
    CHECK(test::same_bits(b.segments[0].control[1].x, x));
  }
}

TEST_CASE("B7.12 a straight piece split: both halves straight (no handle shown)") {
  std::mt19937_64 rng(0x5717);
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  std::uniform_real_distribution<double> tt(0.05, 0.95);
  int splits = 0;
  for (int i = 0; i < 2000; ++i) {
    const curve::Vec2 a{u(rng), u(rng)}, b{u(rng), u(rng)};
    curve::CompiledPiecewiseBezier line;
    line.segments.push_back(curve::compile_quadratic_bezier(a, chord_middle(a, b), b));
    REQUIRE(piece_straight(line.segments[0]));
    if (split_line_piece(line, 0, tt(rng)) != LineEditResult::Done) {
      continue;
    }
    ++splits;
    CHECK(piece_straight(line.segments[0]));
    CHECK(piece_straight(line.segments[1]));
  }
  CHECK(splits > 1900);
  // A preset writes a straight piece's handle as (a + b) / 2: straight too.
  int presets_straight = 0;
  for (const auto& p : factory_presets()) {
    LiveSetup s;
    SetupLoadReport r;
    REQUIRE(load_preset(p, s, r));
    for (const auto& seg : s.curve.segments) {
      presets_straight += piece_straight(seg) ? 1 : 0;
    }
  }
  MESSAGE(splits << " straight pieces split: every half straight; factory presets: "
                 << presets_straight << " straight pieces (no handle shown)");
  CHECK(presets_straight > 0);
}

TEST_CASE("B7.12 a line with handles deleted saves, restores bit for bit and replays the same MIDI") {
  LiveSetup s = make_default_live_setup();
  s.line_count = 7;
  regenerate_line_balls(s);
  REQUIRE(split_line_piece(s.curve, 0, 0.4) == LineEditResult::Done);
  normalise_line(s);
  REQUIRE(straighten_line_piece(s.curve, 1) == LineEditResult::Done);
  REQUIRE(straighten_line_piece(s.curve, 2) == LineEditResult::Done);
  normalise_line(s);
  const auto text = setup_to_json(s);
  LiveSetup back = make_default_live_setup();
  SetupLoadReport r;
  REQUIRE(parse_setup_json(text, back, r));
  CHECK(same_line(back.curve, s.curve));
  CHECK(piece_straight(back.curve.segments[1]));
  CHECK(piece_straight(back.curve.segments[2]));
  CHECK(setup_to_json(back) == text);
  const auto a = play(s, 30.0);
  const auto b = play(s, 30.0);
  const auto c = play(back, 30.0);
  long ons = 0;
  for (const auto& e : a) {
    ons += e.kind == MidiEmitKind::NoteOn ? 1 : 0;
  }
  MESSAGE("3 pieces, 2 straightened, 7 balls, 30 s: " << ons << " note-ons; twice the same: "
                                                       << std::string(same_emits(a, b) ? "yes" : "no")
                                                       << "; restored the same: "
                                                       << std::string(same_emits(a, c) ? "yes" : "no"));
  CHECK(ons > 50);
  CHECK(same_emits(a, b));
  CHECK(same_emits(a, c));
}

TEST_CASE("B7.12 a point moved: the straight pieces beside it stay straight, bent ones keep their handle") {
  // The user, after a split of a straight piece: "i move it and 2 anchors appear at its side".
  std::mt19937_64 rng(0x30E);
  std::uniform_real_distribution<double> u(-8.0, 8.0);
  int moved = 0;
  for (int i = 0; i < 1000; ++i) {
    auto line = random_line(rng, 3);
    // Piece 0 straight, piece 1 bent, piece 2 straight.
    REQUIRE(straighten_line_piece(line, 0) == LineEditResult::Done);
    REQUIRE(straighten_line_piece(line, 2) == LineEditResult::Done);
    const auto before = line;
    const curve::Vec2 to{u(rng), u(rng)};
    const int p = 1 + static_cast<int>(i % 2); // joint 1 (pieces 0, 1) or 2 (pieces 1, 2)
    move_line_point(line, p, to);
    ++moved;
    CHECK(line_valid(line));
    CHECK(same_vec(line_point(line, p), to));
    for (int k = 0; k < 3; ++k) {
      const auto& seg = line.segments[static_cast<std::size_t>(k)];
      if (k == 1) {
        CHECK(same_vec(seg.control[1], before.segments[1].control[1])); // bent: kept
      } else {
        CHECK(same_vec(seg.control[1], chord_middle(seg.control[0], seg.control[2])));
      }
    }
    // The points not moved, bit for bit.
    for (int q = 0; q < 4; ++q) {
      if (q != p) {
        CHECK(same_vec(line_point(line, q), line_point(before, q)));
      }
    }
  }
  // A split straight piece, its new point dragged anywhere: two straight pieces, no handle.
  curve::CompiledPiecewiseBezier line;
  line.segments.push_back(curve::compile_quadratic_bezier({-4.0, 1.0}, chord_middle({-4.0, 1.0}, {4.0, 1.0}), {4.0, 1.0}));
  REQUIRE(split_line_piece(line, 0, 0.5) == LineEditResult::Done);
  move_line_point(line, 1, {0.7, 3.2});
  CHECK(piece_straight(line.segments[0]));
  CHECK(piece_straight(line.segments[1]));
  MESSAGE(moved << " joints moved between a straight and a bent piece: straight ones straight, "
                   "bent handles bit for bit");
}
