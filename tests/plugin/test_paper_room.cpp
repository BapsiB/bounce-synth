// SPDX-License-Identifier: GPL-3.0-only
// B7.6: room beyond the paper — the paper's world, the drag's room, and where a point off the
// paper is pinned (D56). The editor's grabbing and
// dragging are checked in bounce-editor-check (check 15).
#include "paper_room.hpp"
#include "presets.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace bounce::plugin;
using bounce::core::curve::Vec2;

TEST_CASE("B7.6: the paper's world, and the drag's room round it") {
  const PaperWorld base = kDefaultPaperWorld;
  CHECK(base.y_min == kPaperWorldBottom);
  CHECK(base.y_max == kPaperWorldTop);
  CHECK(base.x_min == -base.x_max);
  const auto setup = make_default_live_setup();
  CHECK(setup.pitch.field_fit);
  CHECK(line_reach(setup.curve) / base.x_max == doctest::Approx(0.8));

  // Every factory preset but the two in the right-angled V reaches past the paper (rims at 9
  // or 9.5, handles down to −3), and every one of its points lies within the drag's room:
  // dragged, none is snatched elsewhere.
  const PaperWorld room = drag_room(base);
  CHECK(room.y_min == doctest::Approx(kPaperWorldBottom - 4.4));
  CHECK(room.y_max == doctest::Approx(kPaperWorldTop + 4.4));
  int off_paper = 0, presets_off = 0, total = 0;
  for (const auto& entry : factory_presets()) {
    LiveSetup s;
    SetupLoadReport report;
    REQUIRE(load_preset(entry, s, report));
    CHECK(s.pitch.field_fit);
    CHECK(s.pitch.field_half_width == line_reach(s.curve));
    CHECK(line_reach(s.curve) / base.x_max >= 0.74);
    CHECK(line_reach(s.curve) < base.x_max);
    const auto pts = grab_points(s.curve, s.line_p0, s.line_p1);
    int off = 0;
    for (const auto& p : pts) {
      CHECK(p.x >= room.x_min);
      CHECK(p.x <= room.x_max);
      CHECK(p.y >= room.y_min);
      CHECK(p.y <= room.y_max);
      off += (p.x < base.x_min || p.x > base.x_max || p.y < base.y_min || p.y > base.y_max) ? 1 : 0;
    }
    total += static_cast<int>(pts.size());
    off_paper += off;
    presets_off += off > 0 ? 1 : 0;
    const bool right_angle = entry.name == "Golden thread" || entry.name == "Intervals";
    CHECK_MESSAGE((off == 0) == right_angle, entry.name);
  }
  MESSAGE(presets_off << " of " << factory_presets().size() << " factory presets have points off "
                      "the paper: " << off_paper << " of " << total << " points");
}

TEST_CASE("B7.6: a point off the paper is pinned on its edge, the way it lies kept") {
  const double l = 15, t = 15, r = 1181, b = 355;
  const auto in = pin_to_area(600, 200, l, t, r, b);
  CHECK(!in.pinned());
  CHECK(in.x == 600);
  CHECK(in.y == 200);
  const auto below = pin_to_area(300, 500, l, t, r, b);
  CHECK(below.pinned());
  CHECK(below.out_y == -1);
  CHECK(below.out_x == 0);
  CHECK(below.y == b);
  CHECK(below.x == 300);
  const auto above_left = pin_to_area(-40, -90, l, t, r, b);
  CHECK(above_left.out_x == -1);
  CHECK(above_left.out_y == 1);
  CHECK(above_left.x == l);
  CHECK(above_left.y == t);
  const auto right = pin_to_area(2000, 100, l, t, r, b);
  CHECK(right.out_x == 1);
  CHECK(right.x == r);
  const auto nowhere = pin_to_area(NAN, INFINITY, l, t, r, b);
  CHECK(std::isfinite(nowhere.x));
  CHECK(std::isfinite(nowhere.y));
}
