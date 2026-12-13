// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Thin plugin-side live next-event stepper. Calls frozen bounce-core
// step_ball_next_collision_bezier one collision at a time — never bulk
// simulate_*(..., large N) on Play.

#include "bounce/curve/bezier.hpp"
#include "bounce/engine/ballistic.hpp"
#include "bounce/engine/collision_sim.hpp"
#include "bounce/engine/vca.hpp"
#include "bounce/events/collision_event.hpp"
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

// Live UI cap (C-004-T3). Independent of core::engine::kMaxBalls (bulk sim = 5).
// Live path uses per-ball step_ball_next_collision_bezier; never bulk simulate_*.
constexpr int kMaxLiveBalls = 100;
constexpr int kMinLiveBalls = 1;

struct LiveBallSpec {
  int ball_id = 0;
  bounce::core::engine::BallisticInit init{};
  double restitution = 1.0;
  // B7.9: a single ball, placed (and thrown) by hand; false: one of the ball line's, placed
  // evenly on it at rest (line_ball()).
  bool single = false;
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

// B5.4: where a hit struck, for the editor's dust and struck spots: the contact point
// (x is the event's s) and the line's unit normal there, turned towards the side the
// ball leaves on.
struct LiveHitPoint {
  double x = 0.0;
  double y = 0.0;
  double nx = 0.0;
  double ny = 1.0;
};

struct LiveBallPose {
  bounce::core::curve::Vec2 pos{};
  bool settled = false;
};

// Snapshot for diagnosis (bug001 / DIAG-STUCK-REBOUND). Not a product API.
struct LiveBallDebug {
  int ball_id = 0;
  bounce::core::engine::BallisticInit init{};
  double restitution = 1.0;
  double abs_time = 0.0;
  double x_min = 0.0;
  bool settled = false;
  // True once VCA/vertical step returns !found: keep ballistic flight, no more contacts.
  bool flight_only = false;
  bounce::core::curve::Vec2 settle_pos{};
  int depart_segment = -1;
  double depart_s = 0.0;
  // Why the live path marked settled / flight_only (empty if still seeking contacts).
  std::string settle_reason{};
};

// Most collision-search steps one advance_to() call takes, hence also the most
// collisions it can report (each step applies at most one).
constexpr int kMaxStepsPerAdvance = 256;

// Signature shared by the frozen engine's search and its real-time copy (D37).
using CollisionSearchFn = bounce::core::engine::BallCollisionStep (*)(
    const bounce::core::curve::CompiledPiecewiseBezier&, const bounce::core::engine::BallisticInit&,
    double x_min, double x_max, int depart_segment, double depart_s);

// Owns mutable ActiveBall-equivalent state; advances by discovering the next
// accepted collision only when wall/audio time reaches it.
//
// Real-time contract (B1.1): reset() copies the setup and may allocate, so it runs off
// the audio thread. After it, restart(), prime(), advance_to(), seek(), pose() and the
// event accessors never allocate, lock or throw.
class LivePlayback {
public:
  // Copies the setup (allocates; room is kept for kMaxLiveBalls balls). Off the audio thread.
  void reset(const LiveSetup& setup);
  // Back to t = 0 with the setup already held. Allocation-free.
  void restart();
  // B1.3: back to t = 0 with this start gravity and this many balls. When `ball_total`
  // differs from the balls held, the balls are placed afresh, as place_balls() places them
  // (B7.9: the single balls kept, the line's placed as regenerate_line_balls() does; same
  // arithmetic, bit for bit). Allocation-free. A program that has not advanced yet and
  // already has these values is left as it is (keeping contacts prime() solved).
  void restart_with(double gravity, int ball_total);
  // B1.3: gravity for what follows. A ball in flight keeps its arc (it is never moved);
  // it takes `g` when it leaves its next accepted contact. Balls that have stopped seeking
  // contacts keep theirs. restart() goes back to the setup's gravity. Allocation-free.
  void set_gravity(double g) { gravity_now_ = g; }
  double gravity_now() const { return gravity_now_; }
  double start_gravity() const { return setup_.gravity; }
  // B2.2: the setup's pitch mapping, sanitized when the setup was copied in.
  const PitchMap& pitch_map() const { return pitch_map_; }
  // B2.3: the setup's note length and velocity, sanitized when the setup was copied in.
  const NoteShape& note_shape() const { return note_shape_; }
  // B2.6: the Tempo lock's reference fall in this setup (tempo_lock_reference()), measured
  // when the setup was copied in.
  const LockReference& lock_reference() const { return lock_ref_; }
  // True until the clock first moves forward from t = 0.
  bool at_start() const { return sim_time_ == 0.0 && event_count_ == 0; }
  // Solves every ball's first contact now (the work advance_to would otherwise do on
  // its first call). Same results either way; lets the caller keep it off the audio thread.
  void prime();
  void seek(double t_abs);
  // Advance simulation clock to t_abs; returns number of NEW accepted collisions
  // applied during this call (0..kMaxStepsPerAdvance). Each ball's next contact is
  // solved once, when its state changes, and kept until it is reached.
  int advance_to(double t_abs);
  // B1.5: solves ahead, for up to `max_solves` balls (soonest contact first), the contact
  // that follows each ball's next one, so a burst of simultaneous hits does not put all
  // its searches in one audio block. advance_to() uses a solve made ahead only when the
  // ball's state after the contact is the one it was solved for, bit for bit (else it
  // solves again, as before), so the events are the same whether or when this runs.
  // It does nothing in a call that finds gravity changed since the last one (the work
  // would be stale by the contact). Allocation-free. Returns the number of balls solved.
  int presolve(int max_solves);
  // Contacts advance_to() took from presolve() / solved itself, since the last restart().
  long presolve_hits() const { return presolve_hits_; }
  long inline_solves() const { return inline_solves_; }
  LiveBallPose pose(int ball_index, double t_abs) const;
  LiveBallDebug debug_ball(int ball_index) const; // formats strings: not for the audio thread
  int ball_count() const { return ball_count_; }
  int event_count() const { return event_count_; }
  double sim_time() const { return sim_time_; }
  bool ready() const { return ready_; }
  const bounce::core::events::CollisionEvent* last_event() const {
    return event_count_ > 0 ? &last_event_ : nullptr;
  }
  bool peek_next_event_time(double& t_out) const;
  // Accepted collisions since last clear_diag_events() (ordered). Fixed capacity
  // kMaxStepsPerAdvance: clear before each advance_to() to see every event.
  void clear_diag_events() {
    diag_count_ = 0;
    diag_dropped_ = 0;
  }
  std::span<const bounce::core::events::CollisionEvent> diag_events() const {
    return {diag_events_.data(), static_cast<std::size_t>(diag_count_)};
  }
  // B5.4: for each event of diag_events(), where it struck (LiveHitPoint).
  std::span<const LiveHitPoint> diag_hit_points() const {
    return {diag_points_.data(), static_cast<std::size_t>(diag_count_)};
  }
  // Events not recorded since the last clear because the buffer was full.
  int diag_dropped() const { return diag_dropped_; }
  // B2.3: for each event of diag_events(), the time of the same ball's next hit: a later
  // event of the list, or else the contact the ball is headed for now (known after
  // advance_to(): every ball's next contact is solved before it returns). kNoNextHit when
  // none is known: the ball has left the line or come to rest, its next contact is a
  // graze (not a hit), or the advance stopped at kMaxStepsPerAdvance before solving it.
  // The same times however the clock is cut into advances. Writes min(out.size(),
  // events) values. Allocation-free.
  void diag_next_hits(std::span<double> out) const;
  // Which collision search to use (default: the real-time copy). Tests swap in the
  // frozen engine to check that both give the same events bit for bit.
  void set_collision_search(CollisionSearchFn fn) {
    search_ = fn;
    for (auto& rt : balls_) {
      rt.ahead_valid = false;
    }
  }
  // false: re-solve every ball's next contact on every step, as the C-004 live path
  // did before B1.1. Tests use it as the reference for the cache; never in the plugin.
  void set_cache_steps(bool on) { cache_steps_ = on; }

private:
  enum class StopKind : unsigned char { None, FlightOnly, PhysicalSettle };

  struct BallRuntime {
    bounce::core::engine::ActiveBall active{};
    bounce::core::curve::Vec2 settle_pos{};
    bool flight_only = false;
    // Cached next contact for the ball's current state (valid until the state changes).
    bool step_valid = false;
    bounce::core::engine::BallCollisionStep step{};
    // Why the ball stopped seeking contacts, kept as numbers so the audio thread never
    // formats text; debug_ball() turns them into the reason string.
    StopKind stop_kind = StopKind::None;
    std::array<double, 4> stop_vals{};
    // B1.5: what presolve() found for the state after `step` (valid until consumed by
    // solve_step() or a restart). `ahead_g`: the gravity that state was built with.
    bool ahead_valid = false;
    bool ahead_found = false;
    bounce::core::engine::ActiveBall ahead_state{};
    bounce::core::engine::BallCollisionStep ahead_step{};
    double ahead_g = 0.0;
  };

  // A ball's state after a contact (what advance_to() applies).
  struct Transition {
    bounce::core::engine::ActiveBall next{};
    bool settles = false;
    bounce::core::engine::ReflectedVelocity reflected{};
  };
  Transition transition(const bounce::core::engine::ActiveBall& ball,
                        const bounce::core::engine::BallCollisionStep& step, double t_abs) const;
  // The next contact from `ball`'s state; false when there is none (flight only).
  bool compute_step(const bounce::core::engine::ActiveBall& ball,
                    bounce::core::engine::BallCollisionStep& out) const;
  void solve_step(int ball_index);

  LiveSetup setup_{};
  PitchMap pitch_map_{};
  NoteShape note_shape_{};
  LockReference lock_ref_{};
  double gravity_now_ = 0.0;
  CollisionSearchFn search_ = nullptr;
  bool cache_steps_ = true;
  std::array<BallRuntime, kMaxLiveBalls> balls_{};
  std::array<LiveBallSpec, kMaxLiveBalls> scratch_{}; // B7.9: restart_with's single balls
  int ball_count_ = 0;
  double sim_time_ = 0.0;
  int event_count_ = 0;
  bool ready_ = false;
  bounce::core::events::CollisionEvent last_event_{};
  std::array<bounce::core::events::CollisionEvent, kMaxStepsPerAdvance> diag_events_{};
  std::array<LiveHitPoint, kMaxStepsPerAdvance> diag_points_{};
  int diag_count_ = 0;
  int diag_dropped_ = 0;
  long presolve_hits_ = 0;
  long inline_solves_ = 0;
  double presolve_g_ = 0.0; // gravity at the last presolve() call
  // Cached earliest pending contact beyond last advance horizon (UI hint only).
  bool next_valid_ = false;
  int next_ball_index_ = -1;
  bounce::core::engine::BallCollisionStep next_step_{};
  bounce::core::events::CollisionEvent next_event_{};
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
// Clamp line_count to [1,100] and rebuild balls at even t on P0→P1.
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
// Ball i of n on the ball line P0→P1, at rest (what regenerate_line_balls writes).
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
