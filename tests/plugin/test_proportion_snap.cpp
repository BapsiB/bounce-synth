// SPDX-License-Identifier: GPL-3.0-only
// B7.8: proportion helpers (D58). Each proportion found lands exactly (the two lengths, as the
// setup holds them after the snap, in their ratio within 1e-12); only targets that pass the
// filters are offered (room on screen, reach, local, nameable: the labels). The editor's drag,
// guides and ⌘ are checked in bounce-editor-check.
#include "line_edit.hpp"
#include "line_shapes.hpp"
#include "live_playback.hpp"
#include "paper_room.hpp"
#include "pitch_map.hpp"
#include "presets.hpp"
#include "proportion_snap.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

using namespace bounce::plugin;
using bounce::core::curve::Vec2;

namespace {

// The editor at 1× (its canvas), as B7.6's and B7.7's tests take it.
constexpr double kCanvasW = 1196.0;
constexpr double kCanvasH = 430.0;

PaperWorld paper() { return kDefaultPaperWorld; }
PaperWorld room() { return drag_room(paper()); }

ProportionView view() {
  const auto w = paper();
  ProportionView v;
  v.px_per_x = kCanvasW / (w.x_max - w.x_min);
  v.px_per_y = kCanvasH / (w.y_max - w.y_min);
  return v;
}

void normalise(LiveSetup& s) {
  sync_shared_controls(s);
  recompute_domain(s);
  fit_zones(s);
}

// A line through `pts`, each piece straight (its middle control half way).
LiveSetup polyline(const std::vector<Vec2>& pts) {
  LiveSetup s = make_default_live_setup();
  s.curve.segments.clear();
  for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
    bounce::core::curve::CompiledBezierSegment seg{};
    seg.kind = bounce::core::curve::BezierKind::Quadratic;
    seg.control[0] = pts[i];
    seg.control[1] = {0.5 * (pts[i].x + pts[i + 1].x), 0.5 * (pts[i].y + pts[i + 1].y)};
    seg.control[2] = pts[i + 1];
    s.curve.segments.push_back(seg);
  }
  normalise(s);
  return s;
}

// Point p (or piece m's middle) put at `value` on the snap's axis, as the editor's drag does.
LiveSetup applied(const LiveSetup& start, ProportionDrag d, const ProportionSnap& s) {
  LiveSetup out = start;
  auto& segs = out.curve.segments;
  const auto set = [&](Vec2& c) { (s.axis == 0 ? c.x : c.y) = s.value; };
  if (d.point >= 0) {
    if (d.point > 0) {
      set(segs[static_cast<std::size_t>(d.point - 1)].control[2]);
    }
    if (d.point < static_cast<int>(segs.size())) {
      set(segs[static_cast<std::size_t>(d.point)].control[0]);
    }
  } else {
    set(segs[static_cast<std::size_t>(d.middle)].control[1]);
  }
  normalise(out);
  return out;
}

double along(Vec2 p, int axis) { return axis == 0 ? p.x : p.y; }

// The two lengths the snap names, measured again on the setup after the snap (not taken from
// the snap's own spans), divided: a / b when it landed exactly.
double measured_ratio(const LiveSetup& start, ProportionDrag d, const ProportionSnap& s) {
  const auto after = applied(start, d, s);
  const auto& line = after.curve;
  const int ax = s.axis;
  const auto pt = [&](int i) { return along(line_point(line, i), ax); };
  switch (s.kind) {
  case ProportionKind::Pieces: {
    const int p = d.point;
    const double before = std::fabs(pt(p) - pt(p - 1));
    const double after_len = std::fabs(pt(p + 1) - pt(p));
    const bool before_is_left = line_point(line, p - 1).x <= line_point(line, p + 1).x;
    return before_is_left ? before / after_len : after_len / before;
  }
  case ProportionKind::Repeat: {
    const int p = d.point;
    const int k = s.step ? 1 : 0;
    const double ref = s.before ? std::fabs(pt(p - 1 - k) - pt(p - 2 - k))
                                : std::fabs(pt(p + 2 + k) - pt(p + 1 + k));
    const double moved = s.before ? std::fabs(pt(p) - pt(p - 1)) : std::fabs(pt(p + 1) - pt(p));
    return ref / moved;
  }
  case ProportionKind::ZoneMiddle: {
    const auto& m = after.pitch;
    const int n = zone_count(m);
    const double x = std::fabs(pt(d.point));
    const int z = zone_of_x(x, m.field_half_width, n);
    CHECK(zone_pitch(m, z) == s.note);
    const double lo = zone_lower_bound(m.field_half_width, n, z);
    const double hi = z + 1 < n ? zone_lower_bound(m.field_half_width, n, z + 1) : m.field_half_width;
    return (x - lo) / (hi - x);
  }
  case ProportionKind::PieceMiddle: {
    const auto& c = line.segments[static_cast<std::size_t>(d.middle)].control;
    return std::fabs(c[1].x - c[0].x) / std::fabs(c[2].x - c[1].x);
  }
  case ProportionKind::Height: // a ball's, not the line's (its own test case)
  case ProportionKind::None:
    break;
  }
  return -1.0;
}

std::vector<LiveSetup> test_setups() {
  std::vector<LiveSetup> out;
  out.push_back(make_default_live_setup());
  for (int k = 0; k < kLineShapeCount; ++k) {
    const auto shape = static_cast<LineShape>(k);
    for (int steps = kMinShapeSteps; steps <= (line_shape_has_steps(shape) ? kMaxShapeSteps : kMinShapeSteps);
         ++steps) {
      LiveSetup s = make_default_live_setup();
      if (apply_line_shape(s, shape, steps) == ShapeResult::Done) {
        out.push_back(s);
      }
    }
  }
  for (const auto& e : factory_presets()) {
    LiveSetup s;
    SetupLoadReport r;
    if (load_preset(e, s, r)) {
      out.push_back(s);
    }
  }
  // Wider zones (1 octave of Major: 8 zones, 60 px each at 1×), so their middles have room.
  LiveSetup wide = make_default_live_setup();
  wide.pitch.range_octaves = 1;
  out.push_back(wide);
  LiveSetup wide_steps = wide;
  apply_line_shape(wide_steps, LineShape::Steps, 3);
  out.push_back(wide_steps);
  return out;
}

} // namespace

TEST_CASE("B7.8: each proportion lands exactly, on the lengths it names") {
  const auto v = view();
  const auto r = room();
  std::mt19937_64 rng(0xB78);
  std::array<int, 5> by_kind{};
  int found = 0, asked = 0, setups = 0;
  double worst = 0.0;
  for (const auto& start : test_setups()) {
    ++setups;
    const int count = line_point_count(start.curve);
    const int pieces = static_cast<int>(start.curve.segments.size());
    std::vector<ProportionDrag> drags;
    for (int p = 0; p < count; ++p) {
      drags.push_back({p, -1});
    }
    for (int m = 0; m < pieces; ++m) {
      drags.push_back({-1, m});
    }
    for (const auto d : drags) {
      const Vec2 at = d.point >= 0 ? line_point(start.curve, d.point)
                                   : start.curve.segments[static_cast<std::size_t>(d.middle)].control[1];
      std::uniform_real_distribution<double> dx(-3.0, 3.0);
      for (int i = 0; i < 400; ++i) {
        const double x = std::clamp(at.x + dx(rng), r.x_min, r.x_max);
        const double y = std::clamp(at.y + dx(rng), r.y_min, r.y_max);
        ++asked;
        const auto got = find_proportions(start, d, x, y, v, r);
        for (const auto* s : {&got.x, &got.y}) {
          if (!s->found()) {
            continue;
          }
          ++found;
          ++by_kind[static_cast<std::size_t>(s->kind)];
          const double want = static_cast<double>(s->a) / static_cast<double>(s->b);
          const double own = proportion_ratio(*s);
          const double again = measured_ratio(start, d, *s);
          worst = std::max({worst, std::fabs(own - want), std::fabs(again - want)});
          CHECK(std::fabs(own - want) <= 1e-12);
          CHECK(std::fabs(again - want) <= 1e-12);
          // Within reach of the hand, inside the room, and said in words.
          const double px = s->axis == 0 ? v.px_per_x : v.px_per_y;
          CHECK(s->distance * px <= v.catch_px + 1e-9);
          CHECK(s->value >= (s->axis == 0 ? r.x_min : r.y_min));
          CHECK(s->value <= (s->axis == 0 ? r.x_max : r.y_max));
          CHECK_FALSE(proportion_label(*s).empty());
          // Its ticks at least room_px apart on screen.
          CHECK(std::fabs(s->first.to - s->first.from) * px >= v.room_px - 1e-9);
          CHECK(std::fabs(s->second.to - s->second.from) * px >= v.room_px - 1e-9);
        }
      }
    }
  }
  MESSAGE(found << " proportions found in " << asked << " drags asked (" << setups
                << " setups, every point and middle handle): pieces " << by_kind[1] << ", repeat "
                << by_kind[2] << ", zone middle " << by_kind[3] << ", piece middle "
                << by_kind[4] << "; worst ratio off " << worst);
  CHECK(by_kind[1] > 0);
  CHECK(by_kind[2] > 0);
  CHECK(by_kind[3] > 0);
  CHECK(by_kind[4] > 0);
}

TEST_CASE("B7.8: only what has room, within reach, and local") {
  const auto v = view();
  const auto r = room();
  // Test the display thresholds independently of the canvas magnification.
  for (const double pixels : {17.0, 42.0, 84.0}) {
    const double span = pixels / v.px_per_x;
    CAPTURE(span);
    const auto s = polyline({{-span / 2.0, 3.0}, {0.1, 1.0}, {span / 2.0, 5.0}});
    const double third = -span / 2.0 + span / 3.0;
    const auto half = find_proportions(s, {1, -1}, 0.001, 1.0, v, r).x;
    const auto at_third = find_proportions(s, {1, -1}, third + 0.01, 1.0, v, r).x;
    if (pixels < 24.0) {
      CHECK_FALSE(half.found());
      CHECK_FALSE(at_third.found());
    } else if (pixels < 72.0) {
      CHECK((half.found() && half.kind == ProportionKind::Pieces && half.a == 1 && half.b == 1));
      CHECK_FALSE(at_third.found());
    } else {
      CHECK(half.found());
      CHECK((at_third.found() && at_third.a == 1 && at_third.b == 2));
      CHECK(proportion_label(at_third) == "its pieces 1 : 2 wide");
    }
  }
  // Reach: 4 px. 2 px from ½ catches it; 8 px does not.
  {
    const auto s = polyline({{-3.0, 6.0}, {0.5, 1.0}, {3.0, 6.0}});
    CHECK(find_proportions(s, {1, -1}, 2.0 / v.px_per_x, 1.0, v, r).x.found());
    CHECK_FALSE(find_proportions(s, {1, -1}, 8.0 / v.px_per_x, 1.0, v, r).x.found());
    // Up: between its neighbours' heights (6 and 6): no span, nothing.
    CHECK_FALSE(find_proportions(s, {1, -1}, 0.5, 3.0, v, r).y.found());
  }
  // Up: neighbours at 2 and 6: ½ at 4, thirds at 3.333 and 4.667.
  {
    const auto s = polyline({{-3.0, 2.0}, {0.0, 3.0}, {3.0, 6.0}});
    const auto h = find_proportions(s, {1, -1}, 0.0, 4.02, v, r).y;
    CHECK((h.found() && h.value == 4.0 && proportion_label(h) == "its pieces 1 : 1 tall"));
    const auto t = find_proportions(s, {1, -1}, 0.0, 2.0 + 4.0 / 3.0, v, r).y;
    CHECK((t.found() && t.a == 1 && t.b == 2));
  }
  // Repeat: a piece as wide as the one before; past an upright riser, "the step before".
  {
    const auto s = polyline({{-5.0, 6.0}, {-3.0, 5.0}, {-1.0, 4.0}, {0.5, 3.0}});
    const auto w = find_proportions(s, {3, -1}, 1.02, 7.5, v, r).x; // asked near −1 + 2
    CHECK((w.found() && w.kind == ProportionKind::Repeat && w.before && !w.step &&
           w.value == 1.0 && proportion_label(w) == "as wide as the piece before"));
    // Stairs: tread (−4 … −2 at 2), riser (−2, 2 … 3), tread (−2 … 0 at 3), riser (0, 3 … 4).
    const auto st = polyline({{-4.0, 2.0}, {-2.0, 2.0}, {-2.0, 3.0}, {0.05, 3.0}, {0.0, 4.0}});
    const auto tread = find_proportions(st, {3, -1}, 0.01, 3.0, v, r).x; // tread 2 as tread 1
    CHECK((tread.found() && tread.kind == ProportionKind::Repeat && tread.step &&
           tread.value == 0.0 && proportion_label(tread) == "as wide as the step before"));
    const auto riser = find_proportions(st, {4, -1}, 0.0, 4.01, v, r).y; // riser 2 as riser 1
    CHECK((riser.found() && riser.step && riser.value == 4.0 &&
           proportion_label(riser) == "as tall as the step before"));
  }
  // The ball line's ends: nothing.
  {
    const auto s = make_default_live_setup();
    const auto none = find_proportions(s, {-1, -1}, 0.0, 7.0, v, r);
    CHECK_FALSE(none.x.found());
    CHECK_FALSE(none.y.found());
  }
  // A middle handle: centred on its piece (piece 0 of the default line: −6 … 0).
  {
    const auto s = make_default_live_setup();
    const auto m = find_proportions(s, {-1, 0}, -3.03, 0.5, v, r).x;
    CHECK((m.found() && m.kind == ProportionKind::PieceMiddle && m.value == -3.0 &&
           proportion_label(m) == "centred on its piece"));
  }
  // A target past the room is not offered.
  {
    // Repeating the next piece would land just inside or just outside the room.
    const double x = r.x_min + 0.02;
    const auto s = polyline({{x, 6}, {x + 4, 4}, {x + 8, 2}, {0, 1}});
    const auto far = polyline({{x, 6}, {x + 4, 4}, {x + 8.04, 2}, {0, 1}});
    CHECK(find_proportions(s, {0, -1}, x, 6.0, v, r).x.found());
    CHECK_FALSE(find_proportions(far, {0, -1}, r.x_min, 6.0, v, r).x.found());
  }
}

TEST_CASE("B7.8: the middle of a note zone, said by its note") {
  const auto v = view();
  const auto r = room();
  LiveSetup s = make_default_live_setup(); // C3, Major
  // The wider view now has room for a midpoint at two octaves but not four.
  CHECK(find_proportions(s, {0, -1}, -5.0, 6.0, v, r).x.kind == ProportionKind::ZoneMiddle);
  s.pitch.range_octaves = 4;
  CHECK_FALSE(find_proportions(s, {0, -1}, -3.0, 6.0, v, r).x.found());
  s.pitch.range_octaves = 1; // 8 zones of 0.75 (60 px)
  normalise(s);
  // x 2.6 lies in zone 3 (2.25 … 3): F3, middle 2.625.
  const auto m = find_proportions(s, {0, -1}, -2.6, 6.0, v, r).x;
  CHECK((m.found() && m.kind == ProportionKind::ZoneMiddle && m.value == -2.625 &&
         proportion_label(m) == "middle of F3"));
  // The centre's zone has none (the centre snap has it; there the joint's pieces 1 : 1 land).
  CHECK(find_proportions(s, {1, -1}, 0.0, 0.5, v, r).x.kind == ProportionKind::Pieces);
  // With Fit, the zones follow the line's reach: its outermost point gets no zone middle (it
  // would move the zones), an inner one does.
  LiveSetup fit = polyline({{-5.0, 6.0}, {-2.6, 3.0}, {0.0, 0.5}, {4.0, 6.0}});
  fit.pitch.range_octaves = 1;
  fit.pitch.field_fit = true;
  normalise(fit); // W = 5: zones 0.625 wide (50 px)
  CHECK(fit.pitch.field_half_width == 5.0);
  const double outer_mid = -0.5 * (zone_lower_bound(5.0, 8, 7) + 5.0);
  CHECK_FALSE(find_proportions(fit, {0, -1}, outer_mid, 6.0, v, r).x.found());
  const double inner_mid = -0.5 * (zone_lower_bound(5.0, 8, 4) + zone_lower_bound(5.0, 8, 5));
  const auto in = find_proportions(fit, {1, -1}, inner_mid + 0.02, 3.0, v, r).x;
  CHECK((in.found() && in.kind == ProportionKind::ZoneMiddle && in.value == inner_mid));
}

TEST_CASE("A ball over or under another: its height a simple share of the other's") {
  const auto v = view(); // about 49 px a world unit up
  const auto r = room();
  // The line under a point: the highest of the line at that x under the height asked.
  LiveSetup s = polyline({{-6.0, 1.0}, {0.0, 0.0}, {6.0, 1.0}});
  CHECK(line_height_below(s, -3.0, 5.0) == 0.5);
  CHECK(line_height_below(s, 0.0, 5.0) == 0.0);
  CHECK(line_height_below(s, -3.0, 0.25) == -std::numeric_limits<double>::infinity());
  CHECK(line_height_below(s, 7.0, 5.0) == -std::numeric_limits<double>::infinity());
  // A shelf over the floor: the ball over it measures from the shelf.
  LiveSetup shelf = polyline({{-6.0, 0.0}, {-1.0, 0.0}, {-1.0, 3.0}, {6.0, 3.0}});
  CHECK(line_height_below(shelf, 2.0, 7.0) == 3.0);
  CHECK(line_height_below(shelf, -3.0, 7.0) == 0.0);

  // The other ball 4.5 over the line (220 px): every share has room.
  const double floor = 0.5, other = 5.0, h = other - floor;
  struct Want {
    double share; // of the other's height
    const char* says;
    int a, b;
  };
  const Want wants[] = {
      {1.0 / 2.0, "1/2 as high as the ball above", 1, 1},
      {1.0 / 3.0, "1/3 as high as the ball above", 1, 2},
      {2.0 / 3.0, "2/3 as high as the ball above", 2, 1},
      {1.0 / 4.0, "1/4 as high as the ball above", 1, 3},
      {3.0 / 4.0, "3/4 as high as the ball above", 3, 1},
      {2.0, "twice as high as the ball below", 1, 1},
      {3.0, "3 times as high as the ball below", 1, 2},
      {1.5, "3/2 as high as the ball below", 2, 1},
  };
  for (const auto& w : wants) {
    CAPTURE(w.says);
    const double target = floor + h * w.share;
    if (target > r.y_max) {
      continue;
    }
    // Caught from 3 px either side, and landed exactly.
    for (const double off : {-0.06, 0.06}) {
      const auto snap = find_height_share(floor, other, target + off, v, r.y_min, r.y_max);
      REQUIRE(snap.found());
      CHECK(snap.kind == ProportionKind::Height);
      CHECK(snap.axis == 1);
      CHECK(std::fabs(snap.value - target) <= 1e-12);
      CHECK(proportion_label(snap) == w.says);
      CHECK((snap.a == w.a && snap.b == w.b));
      CHECK(std::fabs(proportion_ratio(snap) - static_cast<double>(w.a) / w.b) <= 1e-12);
      // The ball's own height over the line, against the other's, as asked.
      CHECK(std::fabs((snap.value - floor) / h - w.share) <= 1e-12);
    }
  }
  // Out of reach (6 px from ½): nothing.
  CHECK_FALSE(find_height_share(floor, other, floor + 0.5 * h + 0.12, v, r.y_min, r.y_max).found());
  // A short height offers only what has room: 0.4 over the line (20 px) gives 2 and 3 times
  // (ticks 20 px apart), not ½ or 3/2 (10 px), nor thirds.
  CHECK(find_height_share(0.0, 0.4, 0.8, v, r.y_min, r.y_max).found());
  CHECK(find_height_share(0.0, 0.4, 1.2, v, r.y_min, r.y_max).found());
  CHECK_FALSE(find_height_share(0.0, 0.4, 0.2, v, r.y_min, r.y_max).found());
  CHECK_FALSE(find_height_share(0.0, 0.4, 0.6, v, r.y_min, r.y_max).found());
  CHECK_FALSE(find_height_share(0.0, 0.4, 0.4 / 3.0, v, r.y_min, r.y_max).found());
  // 10 px over the line: nothing at all.
  CHECK_FALSE(find_height_share(0.0, 0.2, 0.4, v, r.y_min, r.y_max).found());
  // No line under the other ball, or the line over it: nothing.
  CHECK_FALSE(find_height_share(-std::numeric_limits<double>::infinity(), 5.0, 2.5, v, r.y_min,
                                r.y_max)
                  .found());
  CHECK_FALSE(find_height_share(5.0, 1.0, 3.0, v, r.y_min, r.y_max).found());
  // Not past the room the drag has.
  CHECK_FALSE(find_height_share(0.0, 5.0, 10.0, v, r.y_min, 9.0).found());
}
