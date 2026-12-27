// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B7.2: where each note is. Along the paper's foot a keyboard, lightly drawn, and faint lines
// from it up to the line, so the eye follows a note from its key to the place on the line
// that plays it (D32: mirrored about the centre). The user chose look A of two tried in the
// editor (tools/ui-mocks/notes.html, build/guide-a-vs-b.png): one key per zone, as
// wide as the stretch of |x| that plays it, mirrored about the centre (the Root's key
// straddles x = 0), sharp notes filled, the names inside the keys; a line rises from every
// zone edge. Not chosen: B, an even piano with threads fanning up to the zones.
// Classic (the note follows the ball): nothing (the user: "Nothing").
//
// Every line ends where the curve crosses its x lowest (the first place a line rising from
// the foot meets the line). Its x is a zone edge exactly as the audio thread draws it
// (zone_lower_bound, pitch_map.hpp), so the line meets the curve where that note sounds.
//
// JUCE-free; message thread only. build() reuses its vectors (no allocation once they are as
// long as any guide before).

#include "ink_scene.hpp"
#include "pitch_map.hpp"

#include "bounce/curve/bezier.hpp"

#include <cstdint>
#include <vector>

namespace bounce::plugin::guide {

// Off only for the bench's A/B (the editor draws Keys).
enum class Look : std::uint8_t { Off, Keys };

// The keyboard band's height along the paper's foot, canvas px.
inline constexpr double kKeysBand = 18.0;
// A line stops this many px below the curve (the sand bank's surface).
inline constexpr double kTopGap = 2.0;

struct Key {
  int note = 0;
  int zone = 0;     // the zone that plays it
  int side = 0;     // −1 left of the centre, +1 right, 0 across it (the Root's key)
  double x0 = 0.0;  // canvas px
  double x1 = 0.0;
  bool black = false;
  bool root = false; // an octave of the Root + Transpose
  bool manual = false; // its note set by hand (PitchMap::zone_notes)
};

struct Line {
  int edge = 0;       // the zone whose lower edge this is (zone_lower_bound(edge)); B7.11:
                      // edge == zones for the field's outer edge, x = ±W
  int lit_a = -1;     // the zones that light it: the two it parts (edge − 1 and edge)
  int lit_b = -1;
  bool octave = false; // the lower edge of an octave of the Root
  double x = 0.0;     // world: the edge, signed
  double y = 0.0;     // world: where the curve crosses x lowest (meets only)
  bool meets = false; // the curve crosses x
  double foot_x = 0.0; // canvas px: where it leaves the keyboard (straight under its top)
  double foot_y = 0.0;
  double top_x = 0.0;  // canvas px: where it stops, kTopGap under the curve
  double top_y = 0.0;
  // Drawn when it meets the curve above the keyboard.
  bool shown() const noexcept { return meets && top_y < foot_y - 1.0; }
};

struct NoteGuide {
  Look look = Look::Off;
  int zones = 0;
  int per_octave = 1;
  double band_top = 0.0; // canvas px
  double band_h = 0.0;
  std::vector<Key> keys;
  std::vector<Line> lines;
};

// The lowest y at which `line` crosses x (every segment, both kinds); false when it does not.
bool lowest_crossing(const bounce::core::curve::CompiledPiecewiseBezier& line, double x,
                     double& y);

// The guide for `look` over `view` (its width and height are the canvas's px). Empty (look
// Off, no keys) for the Classic source.
void build(NoteGuide& out, Look look, const PitchMap& pitch,
           const bounce::core::curve::CompiledPiecewiseBezier& line, const ink::View& view);

inline bool is_black(int note) {
  const int pc = ((note % 12) + 12) % 12;
  return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

} // namespace bounce::plugin::guide
