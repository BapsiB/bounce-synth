// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "bounce/live/live_playback.hpp"
#include "note_shape.hpp"
#include "pitch_map.hpp"
#include "tempo.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bounce::plugin {

using bounce::live::kMaxLiveBalls;
constexpr int kMinLiveBalls = 1;

// A shift moves the whole trajectory, including its MIDI. A positive value plays later.
inline constexpr double kMaxShiftBeats = 16.0;
inline constexpr double kMinBallGravity = 0.01;
inline constexpr double kMaxBallGravity = 10000.0;
inline constexpr double kArrangedOnLine = -1.0;
struct BallMotion {
  double shift_beats = 0.0;
  double gravity = 0.0; // zero follows Motion, including Tempo lock
  // The loudest this ball plays: the velocity rule's 1 … 127 (note_shape.hpp) is brought
  // down to 1 … velocity_max (ball_velocity()). 127: as loud as the rule says. Not physics:
  // it gives the ball no clock of its own (own_clock()).
  int velocity_max = kDefaultVelocityMax;
  // A line ball's own spot on its ball line, 0 (P0) … 1 (P1), kept as the line's ends move
  // and as other balls come and go. Negative: none, the ball sits in its arranged slot (slot
  // i of n evenly, line_ball()). Not physics; a single ball has none.
  double line_t = kArrangedOnLine;
  double gravity_for(double global) const { return gravity > 0.0 ? gravity : global; }
  // A time shift or a gravity of its own: the ball needs a clock of its own (LivePlayback).
  bool own_clock() const { return shift_beats != 0.0 || gravity != 0.0; }
  bool operator==(const BallMotion&) const = default;
};

struct LiveBallSpec {
  int ball_id = 0;
  bounce::core::engine::BallisticInit init{};
  double restitution = 1.0;
  // B7.9: a single ball, placed (and thrown) by hand; false: one of the ball line's, placed
  // evenly on it at rest (line_ball()).
  bool single = false;
  // A single ball put on the drawn line (curve_roll.hpp): its place is a point of the line,
  // its throw along the line there, and it rolls. It plays a note only as it rolls into
  // another zone (and at each real bounce, once it has left the line). In Next hit mode a
  // note lasts until its next one (LivePlayback::set_roll_legato).
  bool on_curve = false;
  BallMotion motion{};
};

// B5.7: how the editor shows a setup: the orbit trace (B5.5) and the editor's size (white
// paper only: the user dropped the dark paper). Display only: nothing here reaches
// the audio thread or the MIDI. Saved with the setup (the host's state), so a reopened
// project looks as it was left.
inline constexpr double kMinViewScale = 0.75;
inline constexpr double kMaxViewScale = 2.0;
struct ViewPrefs {
  bool orbit_trace = true;
  double scale = 1.0;       // the editor's size, kMinViewScale … kMaxViewScale × its base size
  bool operator==(const ViewPrefs&) const = default;
};

// B6.1: the preset a setup came from (saved with it, so a reopened project names it). Text
// only: nothing here reaches the audio thread or the MIDI. `order` places a factory preset
// in the menu (0: none).
struct PresetTag {
  std::string name;
  std::string about;
  int order = 0;
  // A hash of the setup as the preset gave it (preset_fingerprint, presets.hpp), saved with
  // a host's state so a reopened project knows whether it was edited since. 0: unknown.
  std::uint64_t sum = 0;
  bool operator==(const PresetTag&) const = default;
};

struct BallLine {
  bounce::core::curve::Vec2 p0, p1;
  int count = 0;
  // Where t (0 … 1) lies on it: P0 + t (P1 − P0), as the line's balls are placed.
  bounce::core::curve::Vec2 at(double t) const {
    return {(1.0 - t) * p0.x + t * p1.x, (1.0 - t) * p0.y + t * p1.y};
  }
  // The arranged slot i of the count's: evenly from P0 to P1 (one ball: the middle).
  static double arranged_t(int i, int count) {
    return count <= 1 ? 0.5 : static_cast<double>(i) / (count - 1);
  }
  // The t of the point of the segment nearest `p` (0.5 on a line of no length).
  double nearest_t(bounce::core::curve::Vec2 p) const;
};

struct LiveSetup {
  bounce::core::curve::CompiledPiecewiseBezier curve{};
  double domain_min = -6.0;
  double domain_max = 6.0;
  double gravity = 11.0;
  // The balls in play: the ball line's first (line_count of them, ids 0 …), then the single
  // balls (B7.9, `single`), oldest first. The Balls parameter is their number (D60: every
  // ball), 1 … kMaxLiveBalls.
  std::vector<LiveBallSpec> balls{};
  // Ball line editor (C-004-T3): balls regenerate evenly on segment P0→P1.
  bounce::core::curve::Vec2 line_p0{-5.0, 7.0};
  bounce::core::curve::Vec2 line_p1{5.0, 7.0};
  // Total on all lines. In balls: primary first, then extra lines in drawing order.
  int line_count = 1;
  // The original line remains the tempo reference. Extra lines reserve their counts
  // when Balls is automated down, so raising it restores the same layout.
  std::vector<BallLine> extra_lines{};
  int lineCount() const { return 1 + static_cast<int>(extra_lines.size()); }
  BallLine ballLine(int index) const;
  void setLineEnd(int index, int end, bounce::core::curve::Vec2 p);
  // B7.9: single balls out of play. Balls lowered below the number of single balls leaves
  // the line empty and takes the newest single balls out of play, kept here (oldest first)
  // so that raising it brings them back as they were placed (place_balls()). Not empty only
  // when line_count is 0.
  std::vector<LiveBallSpec> spare_singles{};
  // B1.4: the transport settings, host parameters saved with the setup.
  bool follow_host = true;
  int restart_bars = 0; // 0 (off), 1, 2, 4 or 8
  // B2.1: which note a collision plays (pitch_map.hpp). Saved with the setup.
  PitchMap pitch{};
  // B2.3: note length and velocity (note_shape.hpp). Host parameters, saved with the setup.
  NoteShape notes{};
  // B2.6: Tempo lock and output quantize (tempo.hpp). Host parameters, saved with the setup.
  TempoSettings tempo{};
  // B5.7: the editor's paper, trace and size, saved with the setup.
  ViewPrefs view{};
  // B6.1: the preset it came from (empty name: none).
  PresetTag preset{};
};

using bounce::live::kMaxStepsPerAdvance;
using bounce::live::LiveBallPose;

// Zero unless this ball repeats on a horizontal surface. Editor only, in physics seconds.
double vertical_bounce_period(const LiveSetup& setup, int index, double global_gravity);

struct LiveMotion {
  double vx = 0.0, vy = 0.0, gravity = 0.0;
  bool waiting = false;
};

// Keeps the synth's launch layout and music settings alongside the physics playback.
// Reset may allocate. After reset, host automation rebuilds launches in reserved storage.
class LivePlayback {
public:
  void reset(const LiveSetup& setup);
  void restart_with(double gravity, int ball_total, double beats_per_second);
  void restart_with(double gravity, int ball_total) {
    restart_with(gravity, ball_total, beats_per_second_);
  }

  const PitchMap& pitch_map() const { return pitch_map_; }
  const NoteShape& note_shape() const { return note_shape_; }
  const LockReference& lock_reference() const { return lock_ref_; }

  void restart();
  void set_gravity(double g);
  double gravity_now() const { return physics_.gravity_now(); }
  double start_gravity() const { return physics_.start_gravity(); }
  bool at_start() const { return sim_time() == 0.0 && event_count() == 0; }
  void prime();
  void seek(double t_abs) { advance_to(t_abs); }
  int advance_to(double t_abs);
  int presolve(int max_solves);
  long presolve_hits() const { return physics_.presolve_hits(); }
  long inline_solves() const { return physics_.inline_solves(); }
  LiveBallPose pose(int ball_index, double t_abs) const;
  LiveMotion motion(int ball_index, double t_abs) const;
  bounce::live::LiveBallDebug debug_ball(int ball_index) const;
  int ball_count() const { return physics_.ball_count() + individual_count_; }
  int event_count() const { return individual_count_ ? total_ : physics_.event_count(); }
  double sim_time() const { return individual_count_ ? time_ : physics_.sim_time(); }
  bool ready() const { return physics_.ready() || (individual_count_ && individual_[0].clock.ready()); }
  const bounce::core::events::CollisionEvent* last_event() const;
  bool peek_next_event_time(double& out) const;
  void clear_diag_events();
  std::span<const bounce::core::events::CollisionEvent> diag_events() const;
  std::span<const bounce::live::LiveHitPoint> diag_hit_points() const;
  int diag_dropped() const { return individual_count_ ? dropped_ : physics_.diag_dropped(); }
  void diag_next_hits(std::span<double> out) const;
  // For each event of diag_events(), whose next hits (diag_next_hits) are `next_hits`: where
  // that hit lands and how hard when it follows within `within` physics seconds, else not
  // known. A hit still to come is read off the ball's flight and the line, within rounding of
  // the event it will be. Call before the next advance_to(). Allocation-free.
  void diag_next_strikes(std::span<const double> next_hits, double within,
                         std::span<NextStrike> out) const;
  // Each ball's velocity_max (BallMotion), by ball id; the emitter's (collision_midi.hpp).
  std::span<const int> velocity_caps() const {
    return {velocity_caps_.data(), static_cast<std::size_t>(cap_count_)};
  }
  // The note zones a ball on the line rolls through (pitch_map.hpp): the mapping the notes
  // are played with, so that a skim plays exactly when its note changes. reset() takes the
  // setup's; RtEngine gives the parameters' before each advance. Allocation-free.
  void set_zone_layout(const PitchMap& m) {
    zone_half_width_ = m.field_half_width;
    zone_count_ = zone_count(m);
  }
  // Whether notes last until the ball's next hit (LengthMode::NextHit). A rolling ball's next
  // note is not known when it plays (it is not the next skim): in that mode its note is given
  // the longest length, kMaxLengthMs, and its next note ends it, on one sample (a ball is one
  // voice, collision_midi.hpp); in the other modes it plays the Fixed length. reset() takes the
  // setup's; RtEngine gives the parameters' before each advance. Allocation-free.
  void set_roll_legato(bool on) { roll_legato_ = on; }

  // Differential test controls.
  void set_collision_search(bounce::live::CollisionSearchFn fn) {
    physics_.set_collision_search(fn);
  }
  void set_cache_steps(bool on) { physics_.set_cache_steps(on); }

private:
  void launch();
  // The engine has one clock and one gravity per simulation. Only balls that need
  // independent settings get another clock. All storage is provisioned in reset().
  // A ball on the line (LiveBallSpec::on_curve) gets one too: its skims are filtered here.
  struct Individual {
    bounce::live::LivePlayback clock;
    double offset = 0.0; // local physics time = transport time + offset
    double gravity = 0.0;
    bool rolling = false; // on the line: a skim plays only in a new zone
    int zone = 0;         // rolling: the zone of its last note (or of its start)
  };
  double zone_half_width_ = kDefaultFieldHalfWidth;
  int zone_count_ = 1;
  bool roll_legato_ = false;
  std::vector<Individual> individual_;
  int individual_count_ = 0;
  std::array<int, kMaxLiveBalls> route_{}; // shared index, or -(individual index + 1)
  double beats_per_second_ = kDefaultTempoBpm / 60.0;
  double time_ = 0.0;
  int total_ = 0, recorded_ = 0, dropped_ = 0;
  bounce::core::events::CollisionEvent last_{};
  std::array<bounce::core::events::CollisionEvent, kMaxStepsPerAdvance> events_{};
  std::array<bounce::live::LiveHitPoint, kMaxStepsPerAdvance> points_{};
  std::array<double, kMaxStepsPerAdvance> next_{};

  LiveSetup setup_{};
  PitchMap pitch_map_{};
  NoteShape note_shape_{};
  LockReference lock_ref_{};
  bounce::live::LivePlayback physics_{};
  // Original slots survive temporary changes to the host's ball count.
  std::vector<LiveBallSpec> singles_;
  std::array<BallMotion, kMaxLiveBalls> line_motion_{};
  std::array<bounce::live::LiveBallSpec, kMaxLiveBalls> launches_{};
  std::array<int, kMaxLiveBalls> velocity_caps_{};
  int cap_count_ = 0;
};

LiveSetup make_default_live_setup();
void sync_shared_controls(LiveSetup& setup);
void recompute_domain(LiveSetup& setup);
// B7.11: the line's outermost reach, max |x| over the curve itself (its ends and where a
// piece turns back in x), each value as bounce::core::curve::eval gives it, so a vertical
// line at ±reach meets the curve there exactly (at an end: eval(1).x is the control's x).
// 0 for an empty line.
double line_reach(const bounce::core::curve::CompiledPiecewiseBezier& line);
// B7.11: with pitch.field_fit, W = the line's reach (at least kMinFieldHalfWidth); else
// nothing. Call after the line changes.
void fit_zones(LiveSetup& setup);
// The balls on the line (LiveBallSpec::on_curve) kept on it as it changes: each moved to the
// line's nearest point, its throw turned along the line there. A ball already on the line
// stays bit for bit. recompute_domain() calls it.
void follow_line(LiveSetup& setup);
// Clamp line_count to [1,100] and rebuild balls on P0→P1: each at its own spot (line_t),
// else at even t.
// Defaults: vx=0, vy=0, restitution=1, g=setup.gravity; ball_id=0..N-1.
// B7.9: the single balls in play are kept after them, as they are (ids renumbered on from
// the line's); line_count then lies in [0, 100 − their number] (at least 1 with none). Single
// balls out of play (spare_singles) come back into play first when line_count > 0.
void regenerate_line_balls(LiveSetup& setup);
int clamp_line_count(int n);
// B7.9 (D60): the Balls parameter, `total` balls in play (clamped to 1 … kMaxLiveBalls).
// The single balls stay in play first, oldest first; the line holds the rest. With fewer
// than the single balls, the line is empty and the newest single balls go out of play
// (spare_singles), to come back when `total` rises. Nothing to do when `total` is already
// in play (the balls are kept bit for bit). The same arithmetic as LivePlayback::restart_with.
void place_balls(LiveSetup& setup, int total);
// B7.9: the single balls in play (balls after the line's).
int single_count(const LiveSetup& setup);
// B2.6: the Tempo lock's reference fall (tempo.hpp): a drop from rest from the ball line at
// the centre (x = 0) to the line below. The ball line's height at x = 0 is read on the line
// through P0 and P1, extended past its ends when it stops short of the centre (a vertical
// ball line: its midpoint's height). The line below is the highest point of the curve at
// x = 0 under that height. NoLineBelow when the curve has none.
LockReference tempo_lock_reference(const LiveSetup& setup);
// The highest point of the curve at x strictly under the height `top` (where a ball dropped
// there from `top` first lands); −∞ when the curve has none there.
double line_height_below(const LiveSetup& setup, double x, double top);
// Ball i of n on the ball line P0→P1, at rest, in its arranged slot (what
// regenerate_line_balls writes for a ball with no spot of its own, line_t).
LiveBallSpec line_ball(const LiveSetup& setup, int i, int n);
// The saved setup (B1.2): the plugin's host state and the fixtures' format.
// "schema": "bounce-plugin-setup", "version": kSetupSchemaVersion. Version history:
//   1  "schema": "bounce-plugin-setup-v1", no version field (C-003-T1, C-004 fixtures)
//   2  B1.2: the version field; numbers locale-independent (%.17g, read back bit for bit)
//   3  B1.4: "transport": {"follow_host": bool, "restart_bars": 0|1|2|4|8}
//   4  B2.1: "pitch": {"source": "position"|"classic", "root": 0…127, "scale": "major"|
//      "minor"|"pentatonic"|"dorian"|"chromatic"|"custom", "custom": [semitones 0…11],
//      "range_octaves": 1…4, "transpose": −24…24, "field_half_width": > 0}. A state of
//      version 1–3 has no pitch block and loads with source "classic", as it sounded.
//   5  B2.3: "notes": {"length": "fixed"|"next_hit"|"air_time", "length_ms": 5…4000,
//      "air_percent": 5…100, "velocity_min": 1…127, "velocity_max": 1…127,
//      "velocity_curve": −1…1}. A state of version 1–4 has none and loads with the
//      defaults (Fixed 100 ms, velocity 1…127 linear: the C-003-T1 sound, velocities at most
//      one step apart).
//   6  B2.6: "tempo": {"lock": bool, "fall_beats": 0.25|0.5|1|2|4, "bpm": 20…300,
//      "quantize": "off"|"1/4"|"1/8"|"1/16"|"1/32"|"1/4t"|"1/8t"|"1/16t", "swing": 50…75}.
//      A state of version 1–5 has none and loads with the defaults (lock off, quantize off:
//      as it sounded).
//   7  B5.7: "view": {"orbit_trace": bool, "scale": 0.75…2}, how the editor shows the
//      setup (display only). A state of version 1–6 has none and opens with the trace, at the
//      base size. (A "paper" field, written by B5.7's first, uncommitted build, is skipped.)
//   8  B6.1: "preset": {"name": text, "about": text, "order": 0…, "sum": "16 hex digits"},
//      the preset the setup came from (written only when it has a name; text as UTF-8, \" \\ and control characters
//      escaped). A state of version 1–7 has none.
//   9  B7.9: single balls. A ball of "balls" with "single": true was placed by hand (the
//      line's come first; "line"."count" counts only them, 0 … 100); "spare_singles": [balls]
//      are single balls out of play (written only when there are some). A state of version
//      1–8 has no flag: its balls are the line's when each lies where the line puts it, at
//      rest (within 1e-9 world units), else they are all single and the line holds none
//      (factory presets Mirrored run and Figures before B7.9).
//      Optional "extra_lines": [{p0, p1, count}, ...] splits the existing line total.
//      The explicit balls still give older readers the same starting positions.
//      Optional shift_beats and gravity on each ball default to zero shift and shared gravity.
//      Optional "line_t" (0 … 1) on a line ball: its own spot on its ball line; without it
//      the ball sits in its arranged slot. The explicit x, y still give its place.
//      Optional "on_curve": true on a single ball: it is on the drawn line and rolls
//      (curve_roll.hpp); its x, y are a point of the line. An older reader drops it a hair
//      above the line instead, where it skims, playing a note at every skim.
//      Optional "pitch"."zone_notes": [[zone, semitones], ...]: note zones whose note was set
//      by hand (PitchMap::zone_notes), each as semitones above the sounding Root (root +
//      transpose). An older reader drops it and plays those zones' scale notes.
// Reading: every field is optional and a missing or unusable one keeps the default
// setup's value (noted in the report); unknown fields are skipped, so a state written by
// a later Bounce loads what this one knows. Only text that is not a Bounce setup at all
// (malformed JSON, no or unknown schema) is refused.
inline constexpr const char* kSetupSchema = "bounce-plugin-setup";
inline constexpr const char* kSetupSchemaV1 = "bounce-plugin-setup-v1";
inline constexpr int kSetupSchemaVersion = 9;

struct SetupLoadReport {
  int version = 0;                // version the text was written with
  std::string error;              // set when the text was refused
  std::vector<std::string> notes; // fields that fell back to defaults, and why
};

std::string setup_to_json(const LiveSetup& setup);
bool write_setup_json(const LiveSetup& setup, const std::string& path, std::string& error);
// Parses a setup; on success the result is normalised (shared junctions, domain, g).
// On failure `setup` is left untouched.
bool parse_setup_json(std::string_view text, LiveSetup& setup, SetupLoadReport& report);
// The same, for a host's state blob (getStateInformation's bytes).
bool parse_state_blob(const void* data, int size_in_bytes, LiveSetup& setup,
                      SetupLoadReport& report);
// Reads a setup file (fixtures, smoke). Returns false + error when refused.
bool load_setup_json(const std::string& path, LiveSetup& setup, std::string& error);

// Fixed world-center X for vertical guide + mirror/center snaps (decision 26 / C-004-T4).
// Independent of domain extents from recompute_domain.
constexpr double kFixedCenterX = 0.0;

inline double curve_center_x(const LiveSetup& /*setup*/) { return kFixedCenterX; }
inline double guide_x() { return kFixedCenterX; }

// Convert snap threshold from screen pixels to world X via current view width.
inline double snap_threshold_world_x(double view_x_min, double view_x_max, float canvas_width_px,
                                     float snap_px = 6.0f) {
  const float w = canvas_width_px > 1.0f ? canvas_width_px : 1.0f;
  return static_cast<double>(snap_px) * (view_x_max - view_x_min) / static_cast<double>(w);
}

inline double snap_threshold_world_y(double view_y_min, double view_y_max, float canvas_height_px,
                                     float snap_px = 6.0f) {
  const float h = canvas_height_px > 1.0f ? canvas_height_px : 1.0f;
  return static_cast<double>(snap_px) * (view_y_max - view_y_min) / static_cast<double>(h);
}

inline double maybe_snap_x(double wx, double x_center, double thr_world) {
  return std::abs(wx - x_center) <= thr_world ? x_center : wx;
}

// Unique Bézier control positions excluding the dragged handle and its C0 junction twin
// (segment i control 2 ≡ segment i+1 control 0).
inline std::vector<bounce::core::curve::Vec2> collect_bezier_peers(const LiveSetup& setup,
                                                                  int drag_seg, int drag_ctrl) {
  std::vector<bounce::core::curve::Vec2> peers;
  const auto& segs = setup.curve.segments;
  const int nseg = static_cast<int>(segs.size());

  auto canonical = [](int si, int c) -> std::pair<int, int> {
    if (c == 0 && si > 0) {
      return {si - 1, 2};
    }
    return {si, c};
  };
  const auto drag_canon = canonical(drag_seg, drag_ctrl);

  for (int si = 0; si < nseg; ++si) {
    for (int c = 0; c < 3; ++c) {
      if (c == 0 && si > 0) {
        continue; // duplicate junction slot
      }
      if (canonical(si, c) == drag_canon) {
        continue;
      }
      peers.push_back(segs[static_cast<std::size_t>(si)].control[static_cast<std::size_t>(c)]);
    }
  }
  return peers;
}

struct PeerSnapResult {
  double x = 0.0;
  double y = 0.0;
  bool snapped_x = false;
  bool snapped_y = false;
  bool snapped_same_x = false;
  bool snapped_mirror = false;
  bool snapped_center = false;
  double guide_y = 0.0; // peer Y when snapped_y
  double guide_x = 0.0; // snapped X candidate when snapped_x
};

// Same-Y / same-X / mirror −X / center-X peer snaps (C-004-T4). X and Y independent.
inline PeerSnapResult apply_curve_peer_snaps(double wx, double wy,
                                            const std::vector<bounce::core::curve::Vec2>& peers,
                                            double thr_x, double thr_y) {
  PeerSnapResult out{};
  out.x = wx;
  out.y = wy;

  // Same Y: closest peer within thr_y wins.
  bool y_found = false;
  double best_dy = 0.0;
  double best_y = wy;
  for (const auto& p : peers) {
    const double dy = std::abs(wy - p.y);
    if (dy <= thr_y && (!y_found || dy < best_dy)) {
      y_found = true;
      best_dy = dy;
      best_y = p.y;
    }
  }
  if (y_found) {
    out.y = best_y;
    out.snapped_y = true;
    out.guide_y = best_y;
  }

  // X candidates: peer.x, −peer.x, and center 0; pick smallest |wx − candidate|.
  struct Cand {
    double x;
    int kind; // 0=same, 1=mirror, 2=center
  };
  std::vector<Cand> cands;
  for (const auto& p : peers) {
    if (std::abs(wx - p.x) <= thr_x) {
      cands.push_back(Cand{p.x, 0});
    }
    const double mx = -p.x;
    if (std::abs(wx - mx) <= thr_x) {
      cands.push_back(Cand{mx, 1});
    }
  }
  if (std::abs(wx - kFixedCenterX) <= thr_x) {
    cands.push_back(Cand{kFixedCenterX, 2});
  }
  if (!cands.empty()) {
    Cand best = cands.front();
    double best_dx = std::abs(wx - best.x);
    for (std::size_t i = 1; i < cands.size(); ++i) {
      const double dx = std::abs(wx - cands[i].x);
      if (dx < best_dx) {
        best_dx = dx;
        best = cands[i];
      }
    }
    out.x = best.x;
    out.snapped_x = true;
    out.guide_x = best.x;
    out.snapped_same_x = (best.kind == 0);
    out.snapped_mirror = (best.kind == 1);
    out.snapped_center = (best.kind == 2);
  }
  return out;
}

} // namespace bounce::plugin
