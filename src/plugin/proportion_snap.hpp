// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.8: proportion helpers (JUCE-free, so the tests reach it). D58.
//
// While a point of the line is dragged, it is drawn to a few simple proportions of what lies
// next to it, and the paper says which and how much. Only proportions that pass four filters
// are offered (D58, so that not every pixel is one):
//   - nameable: the label says both lengths in plain words;
//   - local: the dragged point's own two pieces, the pieces next to them, the note zone it is
//     in, a middle handle's own piece (never two far-away things, never the paper's edges);
//   - room: a span offers its ticks only when they lie at least `room_px` apart on screen
//     (½ on a short span, thirds only on a long one);
//   - quiet: at most one per axis, the nearest within `catch_px`; the editor lets an exact
//     snap (same height, mirror, centre, a zone's edge, the time grid) win when it is nearer.
// The list (D58): a joint's two pieces in width and in height, 1 : 1, 1 : 2, 2 : 1; a piece
// as wide (or as tall) as the piece before or after it (past one upright, or flat, piece: "the
// step before"); the middle of a note zone; a piece's middle handle centred on its piece. Not
// offered: the depth from the ball line in ½, ⅓ … (B7.7's time grid gives that depth its
// musical meaning: ¼ of the centre's drop is already "2x the centre", ½ of it a √2 rhythm);
// the golden ratio. Measured on the setup as the drag started, so the dragged point never
// measures itself. A target lands exactly: its ratio holds within 1e-12.

#include "live_playback.hpp"
#include "paper_room.hpp"

#include <string>

namespace bounce::plugin {

enum class ProportionKind {
  None,
  Pieces,      // a joint between its two neighbours: its pieces a : b wide (x) or tall (y)
  Repeat,      // a piece as wide (x) or as tall (y) as the piece before or after it
  ZoneMiddle,  // x: the middle of a note zone
  PieceMiddle, // x: a piece's middle handle centred on its piece
  Height,      // y: a ball straight over or under another, its height over the line under
               // them a simple share of the other's (find_height_share())
};

// A length along one axis, from `from` to `to` (world units).
struct AxisSpan {
  double from = 0.0;
  double to = 0.0;
};

struct ProportionSnap {
  ProportionKind kind = ProportionKind::None;
  int axis = 0;          // 0: across (widths), 1: up (heights)
  double value = 0.0;    // where the point lands on that axis
  double distance = 0.0; // from where the hand asked, world units
  // The two lengths compared, in the ratio a : b. Pieces: the left piece and the right one
  // (x, and y too: ordered by where they lie across); Repeat: the piece compared with, then
  // the moved one; ZoneMiddle, PieceMiddle: the two halves, left first. Height, from the line
  // up: the line to the lower ball, then that ball to the higher.
  AxisSpan first, second;
  int a = 1, b = 1;
  int note = -1;       // ZoneMiddle: the zone's note
  bool before = true;  // Repeat: the piece compared with lies before the point on the line
  bool step = false;   // Repeat: one upright (x) or flat (y) piece lies between the two
  bool higher = false; // Height: the moved ball is the higher of the two
  bool found() const noexcept { return kind != ProportionKind::None; }
};

struct ProportionView {
  double px_per_x = 1.0; // the view's pixels per world unit, across
  double px_per_y = 1.0; // and up
  double catch_px = 4.0; // a target this near the hand catches it
  double room_px = 12.0; // ticks closer than this on screen are not offered
};

// What is dragged: the line's point `point` (0 … n, line_edit.hpp's numbering) or piece
// `middle`'s middle handle; the other −1. Both −1 (the ball line's ends): nothing is offered.
struct ProportionDrag {
  int point = -1;
  int middle = -1;
};

struct Proportions {
  ProportionSnap x, y;
};

// The nearest proportion within reach on each axis for the handle `drag` asked at (x, y),
// measured on `start` (the setup as the drag started). Targets outside `room` are not
// offered; nor, with Fit, a zone's middle that would move the zones (the point is the line's
// outermost reach).
Proportions find_proportions(const LiveSetup& start, ProportionDrag drag, double x, double y,
                             const ProportionView& view, const PaperWorld& room);

// A ball dragged straight over or under another ball (the same x): its height over the line
// under them (`floor`: line_height_below() at the other's height) drawn to a simple share of
// the other's height `other`, so that one ball bounces from half, a third … as high. Under the
// other: ½, ⅓, ⅔, ¼, ¾ of its height; over it: 3/2, 2, 3 times it (the other then at ⅔, ½, ⅓
// of this one). With D58's filters: the ticks (the line, the other ball, the targets) at least
// `room_px` apart on screen, the nearest within `catch_px` of `y`, inside [y_min, y_max]. A
// target lands exactly: its ratio holds within 1e-12. None when `floor` is not under `other`.
ProportionSnap find_height_share(double floor, double other, double y, const ProportionView& view,
                                 double y_min, double y_max);

// What the paper says, in UTF-8: "its pieces 1 : 2 wide", "as tall as the step before",
// "middle of E4", "centred on its piece", "1/3 as high as the ball above", "twice as high as
// the ball below". Empty when none.
std::string proportion_label(const ProportionSnap& s);

// |first| / |second| as `s` holds them: a / b when the snap landed exactly.
double proportion_ratio(const ProportionSnap& s);

} // namespace bounce::plugin
