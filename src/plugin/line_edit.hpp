// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.4: adding and removing points on the line (JUCE-free, so the tests reach it).
//
// The line is a chain of quadratic pieces sharing their joints (piece i's control 2 is piece
// i + 1's control 0). Its points, numbered from 0 to n (n pieces): 0 the left end, n the right
// end, 1 … n − 1 the joints. A piece is split at its parameter t with de Casteljau (the two
// halves trace the same curve); a joint is removed by fitting its two pieces with one.

#include "bounce/curve/bezier.hpp"

namespace bounce::plugin {

inline constexpr int kMaxLinePieces = 64;
inline constexpr int kMinLinePieces = 1;
// A split leaves no piece whose ends lie closer than this (world units; ≈ 4 px at 1×).
inline constexpr double kMinPieceLength = 0.05;

// Where a point of the view lies nearest on the line, distances measured in the view's
// pixels: `kx`, `ky` are its pixels per world unit across and up.
struct LinePick {
  int segment = -1; // −1: the line is empty
  double t = 0.0;   // on that piece, 0 … 1
  double distance_px = 0.0;
};
LinePick nearest_on_line(const bounce::core::curve::CompiledPiecewiseBezier& line, double wx,
                         double wy, double kx, double ky);

// The number of points (pieces + 1; 0 for an empty line), and point p's place.
int line_point_count(const bounce::core::curve::CompiledPiecewiseBezier& line);
bounce::core::curve::Vec2 line_point(const bounce::core::curve::CompiledPiecewiseBezier& line,
                                     int p);
inline bool is_line_joint(const bounce::core::curve::CompiledPiecewiseBezier& line, int p) {
  return p > 0 && p < line_point_count(line) - 1;
}

enum class LineEditResult {
  Done,
  TooManyPieces, // a split at kMaxLinePieces
  TooShort,      // a split would leave a piece shorter than kMinPieceLength
  NotAJoint,     // a removal of an end (or of no point): the line keeps its ends
  NotQuadratic,  // the line holds a piece the editor does not shape
  Straight,      // B7.12: a handle deleted on a piece already straight
};

// Splits piece `segment` at t (0 < t < 1): the new joint is point segment + 1. The line is
// left as it was unless Done.
LineEditResult split_line_piece(bounce::core::curve::CompiledPiecewiseBezier& line, int segment,
                                double t);
// Removes joint p (1 … n − 1): pieces p − 1 and p become one, from the first's start to the
// second's end. Its middle control is where the two outer tangents meet, so a joint just added
// by a split is taken away again (the original piece back, up to rounding); where they do not
// meet ahead of both ends (an S, parallel ends), the middle control is fitted to the two
// pieces by least squares.
LineEditResult remove_line_joint(bounce::core::curve::CompiledPiecewiseBezier& line, int p);

// B7.12 (D59): a piece's middle control (its handle) deleted puts the piece straight. The
// chord's middle, a + ½(b − a): where a and b share a coordinate the middle has it exactly, so
// a flat (upright) piece is exactly flat (upright), as the Shapes' straight pieces are
// (line_shapes.cpp builds them with this).
bounce::core::curve::Vec2 chord_middle(bounce::core::curve::Vec2 a, bounce::core::curve::Vec2 b);
// A piece is straight when its handle lies on the chord's middle, within 1e-9 of the chord's
// length (a preset written as (a + b) / 2, or a straight piece split, lands an ulp or two off).
// The editor shows no handle on it.
bool piece_straight(const bounce::core::curve::CompiledBezierSegment& seg);
// Piece `segment`'s handle to its chord's middle; every other control stays bit for bit.
// Straight when it already is (nothing changed).
LineEditResult straighten_line_piece(bounce::core::curve::CompiledPiecewiseBezier& line,
                                     int segment);
// Moves the line's point p (0 … n, line_point()'s numbering) to `to`: both pieces' copies of a
// joint. B7.12: a piece straight before the move stays straight (its handle to its new chord's
// middle; it shows none, so nothing else would hold it); a bent piece keeps its handle where it
// is, bit for bit.
void move_line_point(bounce::core::curve::CompiledPiecewiseBezier& line, int p,
                     bounce::core::curve::Vec2 to);

// What the engine is given: 1 … kMaxLinePieces quadratic pieces, every control finite, each
// joint shared bit for bit.
bool line_valid(const bounce::core::curve::CompiledPiecewiseBezier& line);

} // namespace bounce::plugin
