// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.2: what the canvas draws in grains of ink: the line and one pebble per ball. Each frame
// lifts and stamps again only what moved; a frame where nothing moved touches no pixel.
// JUCE-free (the editor's InkCanvas owns one, with its InkBuffer).
//
// B5.3: the line is a sand bank (study 1, D33): about 24 000 grains along the curve, set by
// their share of its length, with an exponential fall-off beneath it and patchy holes. When
// the line is edited the grains are not redrawn: each eases to its new place (study 1's
// SETTLE: 1 - exp(-dt / tau), tau 35 to 150 ms by grain), so reshaping the line reads as
// raking it. A frame moves at most kRakeMovesPerFrame grains, the ones that waited longest
// first, and a grain whose step would be under kRakeMinStep device px waits for a longer
// one: however fast a handle is dragged, a frame's stamping stays bounded. A change of view
// (size, density) or a first draw puts every grain in place at once.
//
// Each ball is a stroked circle drawn in grains (D33 amended; it was study 1's
// stippled pebble), still called a pebble here.
//
// B5.4: what a hit leaves (study 1, `hit`): a puff of dust thrown off the line along its
// normal, more grains and higher the harder the hit, each landing on the bank where its
// flight meets it; and the struck spot darkening, grains packed just under the surface over
// a stretch as wide as the hit was hard. What lands and what packs stays a few seconds,
// then lifts away grain by grain (5 to 9 s for a spot, 3 to 7 s for dust), so a spot
// relaxes back into the bank. How hard is measured against the speed of a drop of
// kStrikeRefDrop world units under the hit's gravity, so a setup looks the same at any
// gravity or tempo. A pebble is stamped once into a patch (ink_buffer.hpp) and moved as a whole, in
// whole device pixels: 100 balls cost about 1 600 additions each per move instead of 370
// grain stamps.

#include "ink_buffer.hpp"

#include "bounce/curve/bezier.hpp"

#include <cstdint>
#include <limits>
#include <vector>

namespace bounce::plugin::ink {

// World units to canvas px, as the editor maps them (y up in the world, down on screen).
struct View {
  double x_min = -6.5;
  double x_max = 6.5;
  double y_min = -1.0;
  double y_max = 8.0;
  double width = 0.0;  // canvas px
  double height = 0.0; // canvas px

  double sx(double wx) const noexcept { return (wx - x_min) / (x_max - x_min) * width; }
  double sy(double wy) const noexcept { return height - (wy - y_min) / (y_max - y_min) * height; }
  bool operator==(const View&) const = default;
};

// Where a ball is drawn: its point in world units (the pebble rests on it).
struct BallSpot {
  double x = 0.0;
  double y = 0.0;
  bool settled = false; // drawn paler
  double gravity = 0.0; // zero uses Motion's gravity for the trace
};

// Cuicui's seeded generator (drawings.js, mulberry32): the same grains at every open.
class Rng {
public:
  explicit Rng(std::uint32_t seed) noexcept : s_(seed) {}
  double next() noexcept {
    s_ += 0x6D2B79F5u;
    std::uint32_t t = (s_ ^ (s_ >> 15)) * (s_ | 1u);
    t = (t + (t ^ (t >> 7)) * (t | 61u)) ^ t;
    return static_cast<double>(t ^ (t >> 14)) / 4294967296.0;
  }

private:
  std::uint32_t s_;
};

// drawings.js's value noise, and the patchy mix that punches holes in the drawings.
double noise(double x, double y) noexcept;
double patchy(double x, double y) noexcept;

// B5.4: one hit, as the editor hands it over (world units; y up).
struct Strike {
  double x = 0.0;  // the contact point
  double y = 0.0;
  double nx = 0.0; // the line's unit normal there, towards the side the ball leaves on
  double ny = 1.0;
  double speed = 0.0;    // impact speed (normal component), world units per second
  double gravity = 11.0; // world units per second², for the dust's flight
  std::uint32_t seed = 0; // the same hit throws the same dust
  // B5.5: which ball struck, and when (the program's seconds), for the orbit trace.
  int ball = -1;
  double t = 0.0;
};

// B5.5: how the balls move, for the orbit trace (ink_trace.hpp).
struct Motion {
  bool live = false;     // the balls are running; their spots are where they are at `t`
  std::uint64_t run = 0; // the program shown: a new one (or a new ball count) starts a new trace
  std::uint64_t leg = 0; // its restarts: a ball's path is not joined across one
  double t = 0.0;        // the program's seconds
  double gravity = 11.0; // world units per second², for the arcs between known places
  bool trace = true;     // the orbit trace is shown (off: it is lifted)
};

// B5.4 (study 1's values): grains of dust a full-strength hit throws, and grains packed
// into its spot; a hit at the speed of a fall of kStrikeRefDrop world units is full strength.
inline constexpr int kDustPerHit = 40;
inline constexpr int kSpotPerHit = 60;
inline constexpr double kStrikeRefDrop = 6.5;
// The struck spot's heap rises this many canvas px above the surface at full strength.
inline constexpr double kSpotHeight = 4.0;
// At most this much dust in flight, and this many grains resting (landed dust and packed
// spots) at once: past them the oldest resting grains lift early and new dust is not thrown.
inline constexpr int kMaxDustFlying = 5000;
inline constexpr int kMaxResting = 80000;

inline constexpr double kPebbleRadius = 8.5;  // canvas px, a ball's outer edge
inline constexpr double kSettledShare = 0.45; // ink of a settled ball's circle

// B5.3: raking. At most this many grains of the bank are lifted and stamped again in one
// frame (two stamps each); the rest wait their turn, oldest first.
inline constexpr int kRakeMovesPerFrame = 5000;
// A raked grain moves only once its step reaches this many device px (or it arrives).
inline constexpr double kRakeMinStep = 0.3;
// Within this many device px of its place a raked grain is put on it, and stops.
inline constexpr double kRakeArrive = 0.45;

class Scene {
public:
  Scene(); // makes the line's grains (allocates)

  // The buffer was replaced or cleared: nothing of the scene is on it any more.
  void forget() noexcept;

  // Brings the buffer up to date at time `now` (seconds, any monotonic clock): the bank
  // (raked towards the line's shape when the line changed; put in place at once on a
  // first draw or a new view) and `count` pebbles; pebbles past `count` are lifted.
  // `calm` (reduced motion): raked grains jump to their places instead of sliding.
  // Allocates only the first time a ball index is used (its pebble's grains); resampling
  // the line may allocate once for a line with more segments than any before.
  // B5.4: `strikes` are the hits since the last update (their dust is thrown at `now`);
  // with `calm` the dust lands at once instead of flying.
  void update(InkBuffer& buffer, const View& view,
              const bounce::core::curve::CompiledPiecewiseBezier& line, const BallSpot* balls,
              int count, double now, bool calm = false, const Strike* strikes = nullptr,
              int n_strikes = 0);

  struct Ripple {
    double x = 0, y = 0, start = 0, age = -1;
  };
  const auto& ripples() const noexcept { return ripples_; }
  // Set only when rebuilding an empty buffer.
  void setBakedBank(bool on) { baked_ = on; }
  bool changedLine() const { return changed_line_; }
  const auto& surface() const { return surface_; }
  const auto& edgeX() const { return px_; }
  const auto& edgeY() const { return py_; }
  int line_grains() const noexcept { return static_cast<int>(line_spec_.size()); }
  int pebble_grains(int ball) const;
  // Grains of the bank not yet in their places (raking goes on while this is not zero).
  int raking() const noexcept { return n_moving_; }
  // Grains of the bank lifted and stamped again by the last update().
  int last_rake_moves() const noexcept { return last_moves_; }
  // B5.4: dust in flight; grains resting from hits (spots and landed dust).
  int dust_flying() const noexcept { return n_dust_; }
  int resting() const noexcept { return rest_live_; }
  // Strength 0 … 1 of a hit (how hard, against a fall of kStrikeRefDrop).
  static double strength(double speed, double gravity) noexcept;

private:
  struct LineGrain {
    float u;   // share of the line's length, left to right
    float d;   // offset across it, canvas px (positive: below)
    float s;   // side, canvas px
    float tau; // how slowly it follows the line when raked, seconds
  };
  struct Pebble {
    std::vector<float> ox, oy, s; // grains about the centre, canvas px
    // The grains stamped once at the buffer's density (full ink, and paler for a settled
    // ball), moved in whole device pixels.
    InkPatch full, pale;
    double patch_density = 0.0;
    bool drawn = false;
    bool settled = false; // which patch is on the buffer
    int ax = 0, ay = 0;   // where (device px)
  };

  // B5.4: a grain of dust in flight (canvas px, seconds), and where and when it lands.
  struct Dust {
    float x0, y0, vx, vy, g; // start, velocity, gravity (px/s²)
    float s;
    double t0, tl;           // thrown at; lands (or leaves the paper) after tl seconds
    float lx, ly;            // where it lands (NaN: off the paper)
    float stay;              // seconds it rests once landed
    float x, y;              // where it is stamped (NaN: not yet)
  };

  void place_line(const View& view, const bounce::core::curve::CompiledPiecewiseBezier& line);
  // B5.4.
  void strike(InkBuffer& buffer, const View& view, const Strike& h, double now, bool calm);
  void fly_dust(InkBuffer& buffer, double now);
  void rest(InkBuffer& buffer, float x, float y, float s, double until);
  void lift_resting(InkBuffer& buffer, double now);
  void drop_hits(InkBuffer& buffer) noexcept; // lifts all dust and resting grains
  // The top of the line at canvas x (px), or +inf where there is none.
  double surface_at(double x) const noexcept;
  void stamp_line(InkBuffer& buffer, int sign) const noexcept;
  void rake(InkBuffer& buffer, double now, bool calm) noexcept;
  static void make_pebble(Pebble& p, int ball);

  std::vector<LineGrain> line_spec_; // sorted by u
  std::vector<float> line_x_, line_y_;   // where the bank's grains are stamped
  std::vector<float> line_tx_, line_ty_; // where they belong on the line as it is
  std::vector<double> line_t_;           // when each raked grain last moved, seconds
  std::vector<std::uint8_t> is_moving_;
  std::vector<int> moving_, moved_;      // grains being raked, oldest first; scratch
  int n_moving_ = 0;
  int last_moves_ = 0;
  // Keep the most recent impacts. No allocation during playback.
  Ripple ripples_[16]{};
  unsigned next_ripple_ = 0;
  double last_now_ = 0.0;
  bool baked_ = false, changed_line_ = false;
  bool line_drawn_ = false;
  bounce::core::curve::CompiledPiecewiseBezier line_curve_{};
  View line_view_{};
  // The line sampled in canvas px: points, unit normals (pointing up, out of it), length.
  std::vector<double> px_, py_, nx_, ny_, len_;
  // Bank grains never show through the line: every kClipStride-th sample of the line, binned
  // in a grid of canvas cells (start of each cell's list, the chords' first samples), so each
  // grain's offset can be checked for crossing another part of the line. Built in place_line.
  std::vector<int> clip_cell_start_, clip_items_;
  double clip_x0_ = 0.0, clip_y0_ = 0.0, clip_cell_ = 16.0;
  int clip_nx_ = 0, clip_ny_ = 0;
  void build_clip_grid();
  double first_crossing(double x0, double y0, double x1, double y1, std::size_t at,
                        bool any) const noexcept;
  std::vector<double> clear_; // per sample: canvas px beneath it free of the line
  double max_d_ = 0.0;        // the deepest grain of the bank, canvas px
  std::vector<Pebble> pebbles_;
  // B5.4: the top of the line per canvas column (px; +inf where none), for the dust to land.
  std::vector<float> surface_;
  std::vector<Dust> dust_;  // kMaxDustFlying; n_dust_ in flight
  int n_dust_ = 0;
  // Resting grains, a ring of kMaxResting, oldest at rest_head_. Each lifts at its own
  // time (its side set to -1); the ring's head moves past those lifted.
  std::vector<float> rest_x_, rest_y_, rest_s_;
  std::vector<double> rest_until_;
  int rest_head_ = 0;
  int rest_len_ = 0;   // slots in use, lifted ones included
  int rest_live_ = 0;  // grains on the paper
  double rest_next_ = std::numeric_limits<double>::infinity(); // the soonest lift
};

} // namespace bounce::plugin::ink
