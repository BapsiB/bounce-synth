// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B2.1: the pitch mapping, a contract (D32). Which note a collision plays.
//
// Two sources:
//   Position (the default, D32) — the note comes from where the hit lands, mirrored about
//     the fixed centre x = 0 (decision 26): it depends on |x| only, so a hit at −x and one
//     at +x play the same note, bit for bit. The centre is the Root, the lowest note; pitch
//     rises outward, one scale degree per zone, to Root + Range octaves at the field's edge.
//   Classic — the C-003-T1 rule: 60 + ball_id % 24, by ball, wherever it lands.
//
// The Position rule, in full (docs/02_PROGRAM/PITCH_MAP.md says the same in prose):
//   k  = the scale's notes per octave (the set bits of its 12-bit mask; the Root's bit,
//        bit 0, is always set)
//   N  = Range × k + 1 zones (degrees 0 … Range × k: the last one is the Root, Range
//        octaves up)
//   W  = field_half_width (world units, > 0): |x| from 0 to W is cut into N equal zones
//   a  = |x| (std::fabs: clears the sign bit only, so −x and +x give the same a)
//   q  = (a × N) / W, in IEEE double, rounded to nearest (the plugin's fp flags)
//   zone = floor(q), and N − 1 when q ≥ N (|x| at or past the edge plays the top zone)
//   A hit exactly on a boundary, q an integer i, plays zone i: **the boundary belongs to
//   the zone outward of it** (the higher note). zone_lower_bound() gives, for each zone, the
//   smallest |x| that plays it, so a drawing (B5.6) or a drop (B2.5) can use the same edges.
//   degree d = zone; octave = d / k, step = d % k; semitones = 12 × octave + (the step-th
//   set bit of the mask, counting from bit 0)
//   note = root + transpose + semitones, then moved by whole octaves into 0 … 127
//   A zone set by hand (zone_notes, asked by the user: "double click on a note (D3...) and set
//   that note manually") plays root + transpose + its own semitones instead, folded the same
//   way: it follows the key (Root, Transpose) as the scale's notes do, not the scale or Range.
//
// Nothing is invalid (AGENTS.md § 3): a non-finite x, or a W that is not finite and > 0,
// plays zone 0 (the Root); every field is clamped into its range by sanitized().
//
// Header-only and allocation-free: runs on the audio thread (B2.2: emit_midi_for_span()
// in collision_midi.hpp calls map_pitch() for every note-on processBlock sends).

#include "bounce/events/collision_event.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>

namespace bounce::plugin {

enum class PitchSource : std::uint8_t { Position, Classic };

// The C-003-T1 rule (the Classic source).
inline int default_map_pitch(int ball_id) {
  return 60 + (ball_id % 24); // C4=60 … 24 distinct pitches
}

enum class ScaleKind : std::uint8_t { Major, Minor, Pentatonic, Dorian, Chromatic, Custom };

inline constexpr int kScaleKindCount = 6;

// The saved names (setup JSON "pitch.scale") and the mask of each built-in scale.
// Bit i set = the note i semitones above the Root belongs to the scale.
struct ScaleInfo {
  ScaleKind kind;
  std::string_view name;
  std::uint16_t mask;
};

inline constexpr std::array<ScaleInfo, kScaleKindCount> kScales{{
    {ScaleKind::Major, "major", 0b1010'1011'0101},      // 0 2 4 5 7 9 11
    {ScaleKind::Minor, "minor", 0b0101'1010'1101},      // 0 2 3 5 7 8 10 (natural minor)
    {ScaleKind::Pentatonic, "pentatonic", 0b0010'1001'0101}, // 0 2 4 7 9 (major pentatonic)
    {ScaleKind::Dorian, "dorian", 0b0110'1010'1101},    // 0 2 3 5 7 9 10
    {ScaleKind::Chromatic, "chromatic", 0b1111'1111'1111},
    {ScaleKind::Custom, "custom", 0},                   // mask from PitchMap::custom_mask
}};

inline constexpr std::uint16_t kAllSemitones = 0x0FFF;

// Ranges and defaults of the fields (also the saved setup's).
inline constexpr int kMinRangeOctaves = 1;
inline constexpr int kMaxRangeOctaves = 4;
inline constexpr int kMinTranspose = -24;
inline constexpr int kMaxTranspose = 24;
inline constexpr int kDefaultPitchRoot = 48; // C3: the centre; 2 octaves up is C5 = 72
inline constexpr double kDefaultFieldHalfWidth = 6.0; // the default line's edge, |x| = 6
// B7.11: the narrowest field the editor sets (world units; a setup may hold any W > 0).
inline constexpr double kMinFieldHalfWidth = 0.25;

// The most zones a mapping has: Range 4 of the chromatic scale.
inline constexpr int kMaxZones = kMaxRangeOctaves * 12 + 1;
// A zone's note set by hand: semitones above the Root as it sounds (root + transpose), so it
// moves with the key; kZoneNoteAuto: the scale's note. Kept by zone, whatever the zone count:
// a zone past it is not played, and plays its note again when the Range or scale bring it back.
inline constexpr std::int16_t kZoneNoteAuto = std::numeric_limits<std::int16_t>::min();
inline constexpr int kMinZoneNoteOffset = -(127 + kMaxTranspose); // any note from any key
inline constexpr int kMaxZoneNoteOffset = 127 - kMinTranspose;
using ZoneNotes = std::array<std::int16_t, kMaxZones>;
inline constexpr ZoneNotes kNoZoneNotes = [] {
  ZoneNotes z{};
  z.fill(kZoneNoteAuto);
  return z;
}();

struct PitchMap {
  PitchSource source = PitchSource::Position;
  int root = kDefaultPitchRoot;  // MIDI note at the centre, 0 … 127
  ScaleKind scale = ScaleKind::Major;
  std::uint16_t custom_mask = kAllSemitones; // used when scale == Custom; bit 0 always on
  int range_octaves = 2;         // kMinRangeOctaves … kMaxRangeOctaves
  int transpose = 0;             // semitones, kMinTranspose … kMaxTranspose; Position only
  double field_half_width = kDefaultFieldHalfWidth; // world units, finite and > 0
  // B7.11: W follows the line's outermost reach (live_playback.hpp, fit_zones); when set,
  // field_half_width holds the reach of the setup's own line.
  bool field_fit = false;
  ZoneNotes zone_notes = kNoZoneNotes; // the zones set by hand (see kZoneNoteAuto)

  bool operator==(const PitchMap&) const = default;
};

// The C-003-T1 setup's mapping (states saved before B2.1 load with it, so they sound the
// same). Only `source` differs from the default; the other fields wait for the switch.
inline constexpr PitchMap kClassicPitchMap{PitchSource::Classic};

inline PitchMap classic_pitch_map() { return kClassicPitchMap; }

inline std::string_view scale_name(ScaleKind k) {
  return kScales[static_cast<std::size_t>(k)].name;
}

inline bool scale_from_name(std::string_view name, ScaleKind& out) {
  for (const auto& s : kScales) {
    if (s.name == name) {
      out = s.kind;
      return true;
    }
  }
  return false;
}

// The 12-bit mask in use, the Root's bit always set.
inline std::uint16_t scale_mask(const PitchMap& m) {
  const std::uint16_t raw = m.scale == ScaleKind::Custom
                                ? m.custom_mask
                                : kScales[static_cast<std::size_t>(m.scale)].mask;
  return static_cast<std::uint16_t>((raw & kAllSemitones) | 1u);
}

inline int notes_per_octave(std::uint16_t mask) {
  int k = 0;
  for (int b = 0; b < 12; ++b) {
    k += (mask >> b) & 1u;
  }
  return k;
}

// Every field moved into its range (what the setup reader and the audio thread rely on).
inline PitchMap sanitized(PitchMap m) {
  m.root = std::clamp(m.root, 0, 127);
  if (static_cast<int>(m.scale) < 0 || static_cast<int>(m.scale) >= kScaleKindCount) {
    m.scale = ScaleKind::Major;
  }
  m.custom_mask = static_cast<std::uint16_t>((m.custom_mask & kAllSemitones) | 1u);
  m.range_octaves = std::clamp(m.range_octaves, kMinRangeOctaves, kMaxRangeOctaves);
  m.transpose = std::clamp(m.transpose, kMinTranspose, kMaxTranspose);
  if (!(std::isfinite(m.field_half_width) && m.field_half_width > 0.0)) {
    m.field_half_width = kDefaultFieldHalfWidth;
  }
  for (auto& z : m.zone_notes) {
    if (z != kZoneNoteAuto) {
      z = static_cast<std::int16_t>(std::clamp<int>(z, kMinZoneNoteOffset, kMaxZoneNoteOffset));
    }
  }
  return m;
}

// B2.7: the part of the mapping the host parameters hold (Pitch source, Root, Scale, Range,
// Transpose). B7.3: and the custom scale's mask, which is no host parameter (the processor
// keeps it in an atomic, saved with the setup) but changes live the same way, from the next
// hit. B7.11: and the field's half-width W, no host parameter either (the processor keeps
// it in an atomic as well, saved with the setup): a change is heard from the next hits.
// Whether W fits the line stays in the setup (the message thread works W out from it).
struct PitchParams {
  PitchSource source = PitchSource::Position;
  int root = kDefaultPitchRoot;
  ScaleKind scale = ScaleKind::Major;
  int range_octaves = 2;
  int transpose = 0;
  std::uint16_t custom_mask = kAllSemitones; // B7.3
  double field_half_width = kDefaultFieldHalfWidth; // B7.11
  ZoneNotes zone_notes = kNoZoneNotes; // the zones set by hand, held like the Custom notes

  bool operator==(const PitchParams&) const = default;
};

inline PitchParams pitch_params_of(const PitchMap& m) {
  return {m.source, m.root, m.scale, m.range_octaves, m.transpose, m.custom_mask,
          m.field_half_width, m.zone_notes};
}

// `m` with the parameters' fields, sanitized. No allocation (the audio thread calls it).
inline PitchMap with_pitch_params(PitchMap m, const PitchParams& p) {
  m.source = p.source;
  m.root = p.root;
  m.scale = p.scale;
  m.range_octaves = p.range_octaves;
  m.transpose = p.transpose;
  m.custom_mask = p.custom_mask;
  m.field_half_width = p.field_half_width; // B7.11
  m.zone_notes = p.zone_notes;
  return sanitized(m);
}

// B7.3: the custom scale's semitone (0 … 11 above the Root, as the mask counts) that a key
// plays in, whatever its octave: the note's distance from Root + Transpose, modulo 12.
inline int custom_semitone_of_note(const PitchMap& m, int note) {
  const int base = std::clamp(m.root, 0, 127) + std::clamp(m.transpose, kMinTranspose, kMaxTranspose);
  return (((note - base) % 12) + 12) % 12;
}

// B7.3: the mask with semitone `s` turned on or off. The Root (s = 0) always stays on, so at
// least one note is always in the scale; an `s` outside 0 … 11 changes nothing.
inline std::uint16_t toggle_custom_semitone(std::uint16_t mask, int s) {
  mask = static_cast<std::uint16_t>((mask & kAllSemitones) | 1u);
  if (s <= 0 || s > 11) {
    return mask;
  }
  return static_cast<std::uint16_t>(mask ^ (1u << s));
}

// N: the number of zones from the centre to the edge.
inline int zone_count(const PitchMap& m) {
  const int range = std::clamp(m.range_octaves, kMinRangeOctaves, kMaxRangeOctaves);
  return range * notes_per_octave(scale_mask(m)) + 1;
}

// The zone of a hit at x (see the rule at the top). 0 … n_zones − 1.
inline int zone_of_x(double x, double half_width, int n_zones) {
  if (n_zones <= 1) {
    return 0;
  }
  const double a = std::fabs(x);
  if (!std::isfinite(a) || !(std::isfinite(half_width) && half_width > 0.0)) {
    return 0;
  }
  const double n = static_cast<double>(n_zones);
  const double q = (a * n) / half_width;
  if (!(q < n)) {
    return n_zones - 1;
  }
  return static_cast<int>(std::floor(q));
}

// The smallest |x| ≥ 0 that plays zone z (0 for zone 0): zone_of_x() gives z there and
// z − 1 just below it (the next double towards 0). The zones' edges, for drawing and tests.
inline double zone_lower_bound(double half_width, int n_zones, int z) {
  if (z <= 0 || n_zones <= 1 || !(std::isfinite(half_width) && half_width > 0.0)) {
    return 0.0;
  }
  z = std::min(z, n_zones - 1);
  double b = (static_cast<double>(z) * half_width) / static_cast<double>(n_zones);
  // The quotient above is within a few ulps of the edge; step to the exact one.
  while (b > 0.0 && zone_of_x(std::nextafter(b, 0.0), half_width, n_zones) >= z) {
    b = std::nextafter(b, 0.0);
  }
  while (zone_of_x(b, half_width, n_zones) < z) {
    b = std::nextafter(b, std::numeric_limits<double>::infinity());
  }
  return b;
}

// B7.4 (asked by the user: "tight snaps around the notes zones limits for the curve
// dots"): the zone edge nearest x within `thr` world units, signed (the zones are mirrored about
// the centre), each as zone_lower_bound() gives it, so a point snapped there lies exactly where
// the audio thread changes note; with `outer`, the field's edge ±W too. The centre is not one
// (the editor's centre snap has it). False when none is that near (or in Classic: no zones).
inline bool nearest_zone_edge(const PitchMap& m, double x, double thr, bool outer, double& out) {
  if (m.source != PitchSource::Position || !std::isfinite(x) || !(thr > 0.0)) {
    return false;
  }
  const double w = m.field_half_width;
  const int n = zone_count(m);
  bool found = false;
  double best = 0.0;
  const auto take = [&](double e) {
    for (const double sx : {-e, e}) {
      const double d = std::fabs(x - sx);
      if (e > 0.0 && d <= thr && (!found || d < best)) {
        found = true;
        best = d;
        out = sx;
      }
    }
  };
  for (int z = 1; z < n; ++z) {
    take(zone_lower_bound(w, n, z));
  }
  if (outer && std::isfinite(w) && w > 0.0) {
    take(w);
  }
  return found;
}

// Semitones above the Root of scale degree d ≥ 0.
inline int degree_semitones(std::uint16_t mask, int degree) {
  mask = static_cast<std::uint16_t>((mask & kAllSemitones) | 1u);
  const int k = notes_per_octave(mask);
  const int octave = degree / k;
  int step = degree % k;
  for (int b = 0; b < 12; ++b) {
    if ((mask >> b) & 1u) {
      if (step == 0) {
        return 12 * octave + b;
      }
      --step;
    }
  }
  return 12 * octave; // not reached: step < k set bits
}

// A note moved by whole octaves into 0 … 127 (keeps it in the key).
inline int fold_into_midi_range(int note) {
  while (note > 127) {
    note -= 12;
  }
  while (note < 0) {
    note += 12;
  }
  return note;
}

// The Root as it sounds before folding: root + transpose (each clamped into its range).
inline int sounding_root(const PitchMap& m) {
  return std::clamp(m.root, 0, 127) + std::clamp(m.transpose, kMinTranspose, kMaxTranspose);
}

// Whether zone z's note was set by hand.
inline bool zone_note_set(const PitchMap& m, int z) {
  return z >= 0 && z < kMaxZones && m.zone_notes[static_cast<std::size_t>(z)] != kZoneNoteAuto;
}

// The note for zone z: the one set by hand, else the scale's.
inline int zone_pitch(const PitchMap& m, int z) {
  z = std::max(z, 0);
  if (zone_note_set(m, z)) {
    const int off = std::clamp<int>(m.zone_notes[static_cast<std::size_t>(z)],
                                    kMinZoneNoteOffset, kMaxZoneNoteOffset);
    return fold_into_midi_range(sounding_root(m) + off);
  }
  return fold_into_midi_range(sounding_root(m) + degree_semitones(scale_mask(m), z));
}

// The scale's note for zone z, whether or not it was set by hand.
inline int zone_scale_pitch(const PitchMap& m, int z) {
  return fold_into_midi_range(sounding_root(m) + degree_semitones(scale_mask(m), std::max(z, 0)));
}

// `m` with zone z playing MIDI note `note` (0 … 127), or the scale's note again when `note` is
// negative or is the scale's own note (so a zone typed back to its note is no longer "set").
// A zone outside 0 … kMaxZones − 1 changes nothing. The note is kept as semitones above the
// sounding Root, so it moves with the key from then on.
inline PitchMap with_zone_note(PitchMap m, int z, int note) {
  if (z < 0 || z >= kMaxZones) {
    return m;
  }
  auto& slot = m.zone_notes[static_cast<std::size_t>(z)];
  if (note < 0 || note > 127 || note == zone_scale_pitch(m, z)) {
    slot = kZoneNoteAuto;
  } else {
    slot = static_cast<std::int16_t>(std::clamp(note - sounding_root(m), kMinZoneNoteOffset,
                                                kMaxZoneNoteOffset));
  }
  return m;
}

// Position source: the note of a hit at x.
inline int position_pitch(const PitchMap& m, double x) {
  return zone_pitch(m, zone_of_x(x, m.field_half_width, zone_count(m)));
}

// B2.2: a MIDI note's name, the Root's octave numbering (C3 = 48, middle C = C4 = 60, as
// Ableton and Logic show it): "C3", "F#4", "C-1" … "G9". Sharps only. No allocation.
struct NoteName {
  std::array<char, 5> text{}; // NUL-terminated
  const char* c_str() const { return text.data(); }
};

inline NoteName note_name(int note) {
  static constexpr std::array<const char*, 12> kNames{"C",  "C#", "D",  "D#", "E",  "F",
                                                      "F#", "G",  "G#", "A",  "A#", "B"};
  note = std::clamp(note, 0, 127);
  NoteName out{};
  std::size_t i = 0;
  for (const char* c = kNames[static_cast<std::size_t>(note % 12)]; *c != '\0'; ++c) {
    out.text[i++] = *c;
  }
  const int octave = note / 12 - 1;
  if (octave < 0) {
    out.text[i++] = '-';
  }
  out.text[i++] = static_cast<char>('0' + (octave < 0 ? -octave : octave));
  out.text[i] = '\0';
  return out;
}

// B2.7: a note typed as a number ("48") or a name in note_name's numbering ("C3", "f#4",
// "Bb2", "C-1"). Returns false for anything else. No allocation.
inline bool parse_note(std::string_view text, int& out) {
  while (!text.empty() && text.front() == ' ') {
    text.remove_prefix(1);
  }
  while (!text.empty() && text.back() == ' ') {
    text.remove_suffix(1);
  }
  if (text.empty()) {
    return false;
  }
  auto parse_int = [](std::string_view t, int& v) {
    bool neg = false;
    if (!t.empty() && (t.front() == '-' || t.front() == '+')) {
      neg = t.front() == '-';
      t.remove_prefix(1);
    }
    if (t.empty() || t.size() > 4) {
      return false;
    }
    int x = 0;
    for (const char c : t) {
      if (c < '0' || c > '9') {
        return false;
      }
      x = x * 10 + (c - '0');
    }
    v = neg ? -x : x;
    return true;
  };
  int v = 0;
  if (parse_int(text, v)) {
    if (v < 0 || v > 127) {
      return false;
    }
    out = v;
    return true;
  }
  static constexpr std::array<int, 7> kPc{9, 11, 0, 2, 4, 5, 7}; // A B C D E F G
  const char letter = static_cast<char>(text.front() | 0x20);
  if (letter < 'a' || letter > 'g') {
    return false;
  }
  int pc = kPc[static_cast<std::size_t>(letter - 'a')];
  text.remove_prefix(1);
  if (!text.empty() && text.front() == '#') {
    ++pc;
    text.remove_prefix(1);
  } else if (!text.empty() && text.front() == 'b') {
    --pc;
    text.remove_prefix(1);
  }
  int octave = 0;
  if (!parse_int(text, octave)) {
    return false;
  }
  const int note = (octave + 1) * 12 + pc;
  if (note < 0 || note > 127) {
    return false;
  }
  out = note;
  return true;
}

// The note a collision plays. In the live path (LivePlayback) `ev.s` is the contact's x.
inline int map_pitch(const PitchMap& m, const bounce::core::events::CollisionEvent& ev) {
  if (m.source == PitchSource::Classic) {
    return default_map_pitch(ev.ball_id);
  }
  return position_pitch(m, ev.s);
}

} // namespace bounce::plugin
