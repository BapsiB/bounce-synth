// SPDX-License-Identifier: GPL-3.0-only
// B5.5: the orbit trace. Each flight is printed along its true arc (the parabola through the
// places the editor knows), through the hits, not along the chords between frames; a known
// periodic orbit (calibration CF-E1) prints a figure that no longer changes after 5 min,
// where a chaotic one keeps spreading; a new program, turning the trace off, restarts and
// gaps neither join paths nor leave ink behind; caps hold; the same run prints the same
// trace.
#include "ink_buffer.hpp"
#include "ink_scene.hpp"
#include "ink_trace.hpp"
#include "live_playback.hpp"
#include "plugin_test_util.hpp"
#include "rt_buffers.hpp"
#include "rt_engine.hpp"

#include "bounce/scenario/calibration_loader.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using bounce::plugin::DisplaySnapshot;
using bounce::plugin::HitMark;
using bounce::plugin::LiveSetup;
using bounce::plugin::MidiEmitBuffer;
using bounce::plugin::RtEngine;
using bounce::plugin::ink::BallSpot;
using bounce::plugin::ink::InkBuffer;
using bounce::plugin::ink::kFull;
using bounce::plugin::ink::kPebbleRadius;
using bounce::plugin::ink::kTraceCap;
using bounce::plugin::ink::kTraceGrainsPerFrame;
using bounce::plugin::ink::kTraceMaxInk;
using bounce::plugin::ink::Motion;
using bounce::plugin::ink::OrbitTrace;
using bounce::plugin::ink::Strike;
using bounce::plugin::ink::View;

namespace {

// The most one trace grain adds to a device pixel.
const int kOneGrain = static_cast<int>(std::ceil(bounce::plugin::ink::kTraceShare * kFull));

long total_ink(const InkBuffer& b) {
  long s = 0;
  for (auto v : b.counts()) {
    s += v;
  }
  return s;
}

int max_count(const InkBuffer& b) {
  int m = 0;
  for (auto v : b.counts()) {
    m = std::max(m, static_cast<int>(v));
  }
  return m;
}

// The figure: device pixels holding at least half a grain's full ink.
std::vector<std::uint8_t> figure(const InkBuffer& b) {
  std::vector<std::uint8_t> f(b.counts().size());
  for (std::size_t i = 0; i < f.size(); ++i) {
    f[i] = b.counts()[i] >= kFull / 2 ? 1 : 0;
  }
  return f;
}

long area(const std::vector<std::uint8_t>& f) {
  long n = 0;
  for (auto v : f) {
    n += v;
  }
  return n;
}

// Pixels in one figure and not the other, over the pixels in either.
double change(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
  long x = 0, u = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    x += a[i] != b[i] ? 1 : 0;
    u += (a[i] | b[i]) != 0 ? 1 : 0;
  }
  return u > 0 ? static_cast<double>(x) / static_cast<double>(u) : 0.0;
}

// What the editor sees of a run: per frame, the balls at the frame's time and the hits since
// the last frame, read from a real RtEngine as inkFrame() reads them.
struct Frame {
  double t = 0.0;
  std::vector<BallSpot> balls;
  std::vector<Strike> hits;
};

std::vector<Frame> record(const LiveSetup& setup, double seconds, int frame_samples = 800) {
  RtEngine engine(setup);
  engine.load(setup, true);
  MidiEmitBuffer out;
  DisplaySnapshot d;
  std::array<HitMark, 256> got{};
  std::vector<Frame> frames;
  const double sr = 48000.0;
  const int n_frames = static_cast<int>(seconds * sr / frame_samples);
  frames.reserve(static_cast<std::size_t>(n_frames));
  for (int f = 0; f < n_frames; ++f) {
    engine.process(frame_samples, sr, out);
    Frame fr;
    REQUIRE(engine.read_display(d));
    fr.t = d.play_time;
    for (int i = 0; i < d.ball_count; ++i) {
      const auto& p = d.poses[static_cast<std::size_t>(i)];
      fr.balls.push_back({p.pos.x, p.pos.y, p.settled});
    }
    for (int n; (n = engine.read_hits(got.data(), static_cast<int>(got.size()))) > 0;) {
      for (int i = 0; i < n; ++i) {
        const HitMark& h = got[static_cast<std::size_t>(i)];
        Strike s{h.x, h.y, h.nx, h.ny, h.speed, d.gravity, 0u, h.ball, h.t};
        fr.hits.push_back(s);
      }
    }
    frames.push_back(std::move(fr));
  }
  return frames;
}

void feed(OrbitTrace& trace, InkBuffer& buf, const View& view, const Frame& f, double gravity,
          std::uint64_t run = 1) {
  Motion m;
  m.live = true;
  m.run = run;
  m.t = f.t;
  m.gravity = gravity;
  trace.update(buf, view, m, f.balls.data(), static_cast<int>(f.balls.size()), f.hits.data(),
               static_cast<int>(f.hits.size()));
}

// A view framing every place the balls reach, with a margin, the canvas `px_per_unit` px a
// world unit (and room above for the ball's centre).
View frame_view(const std::vector<Frame>& frames, double px_per_unit) {
  double x0 = std::numeric_limits<double>::infinity(), x1 = -x0, y0 = x0, y1 = -x0;
  for (const auto& f : frames) {
    for (const auto& b : f.balls) {
      x0 = std::min(x0, b.x);
      x1 = std::max(x1, b.x);
      y0 = std::min(y0, b.y);
      y1 = std::max(y1, b.y);
    }
  }
  const double m = 24.0 / px_per_unit;
  View v{x0 - m, x1 + m, y0 - m, y1 + m + kPebbleRadius / px_per_unit};
  v.width = std::round((v.x_max - v.x_min) * px_per_unit);
  v.height = std::round((v.y_max - v.y_min) * px_per_unit);
  v.x_max = v.x_min + v.width / px_per_unit; // whole pixels, the same scale both ways
  v.y_max = v.y_min + v.height / px_per_unit;
  REQUIRE(v.width < 4000.0); // a ball that flew off would ask for a paper without end
  REQUIRE(v.height < 4000.0);
  return v;
}

// Calibration CF-E1 (tier 1, "parabola-periodic", period pi / sqrt(15) s): an elastic ball in
// the parabola y = 3/4 x², g = 10. The plugin's line is a piecewise Bézier: the parabola over
// [-1, 1] is one quadratic segment, exactly (controls (-1, 3/4), (0, -3/4), (1, 3/4)).
LiveSetup cf_e1_setup() {
  bounce::core::scenario::CalibrationScenario sc;
  const std::string path = std::string(BOUNCE_SOURCE_DIR) +
                           "/data/scenarios/calibration/t17/CF-E1-parabola-periodic.json";
  REQUIRE(bounce::core::scenario::load_calibration_scenario(path.c_str(), sc));
  REQUIRE(sc.curve_family == bounce::core::scenario::ScenarioCurveFamily::Polynomial);
  REQUIRE(sc.coeff_count == 3);
  REQUIRE(sc.coeffs[0] == 0.0);
  REQUIRE(sc.coeffs[1] == 0.0);
  const double a = sc.coeffs[2];
  REQUIRE(a == 0.75);
  LiveSetup setup = bounce::plugin::make_default_live_setup();
  bounce::core::curve::CompiledBezierSegment seg{};
  seg.kind = bounce::core::curve::BezierKind::Quadratic;
  seg.control[0] = {-1.0, a};
  seg.control[1] = {0.0, -a};
  seg.control[2] = {1.0, a};
  setup.curve.segments = {seg};
  setup.domain_min = -1.0;
  setup.domain_max = 1.0;
  REQUIRE(sc.ball_count == 1);
  setup.balls.clear();
  bounce::plugin::LiveBallSpec spec;
  spec.ball_id = sc.balls[0].ball_id;
  spec.init = sc.balls[0].init;
  spec.restitution = sc.balls[0].restitution;
  setup.balls.push_back(spec);
  setup.gravity = spec.init.g;
  setup.line_count = 1;
  return setup;
}

} // namespace

// One ball thrown up and across, bouncing once on the floor y = 0, seen only every 0.1 s (six
// frames a second) and at its hit: every grain lies on the true flight, the corner at the hit
// included, which chords between the frames would cut by several px.
TEST_CASE("B5.5 the trace follows each flight's true arc, through the hit") {
  const double g = 11.0;
  const double x0 = -3.0, y0 = 1.0, vx = 2.5, vy = 4.0;
  // The first flight lands on y = 0 at th; the second leaves with vy reflected.
  const double th = (vy + std::sqrt(vy * vy + 2.0 * g * y0)) / g;
  const double xh = x0 + vx * th;
  const double vy2 = -(vy - g * th);
  auto at = [&](double t, double& x, double& y) {
    if (t <= th) {
      x = x0 + vx * t;
      y = y0 + vy * t - 0.5 * g * t * t;
    } else {
      const double u = t - th;
      x = xh + vx * u;
      y = vy2 * u - 0.5 * g * u * u;
    }
  };
  View view{-4.0, 4.0, -1.0, 3.0};
  view.width = 800.0; // 100 px a unit
  view.height = 400.0;
  InkBuffer buf;
  buf.resize(800, 400, 2.0);
  OrbitTrace trace;
  const double t_end = th + 2.0 * vy2 / g * 0.95;
  for (double t = 0.0; t <= t_end + 1e-9; t += 0.1) {
    Frame f;
    f.t = t;
    double x, y;
    at(t, x, y);
    f.balls.push_back({x, y, false});
    if (t >= th && t - 0.1 < th) { // the hit, reported with the first frame after it
      f.hits.push_back({xh, 0.0, 0.0, 1.0, 1.0, g, 0u, 0, th});
    }
    feed(trace, buf, view, f, g);
  }
  REQUIRE(trace.grains() > 300);
  // The true path in canvas px, finely sampled.
  std::vector<std::pair<double, double>> path;
  for (double t = 0.0; t <= t_end; t += 1.0e-4) {
    double x, y;
    at(t, x, y);
    path.push_back({view.sx(x), view.sy(y) - kPebbleRadius});
  }
  // Every inked device pixel is near the path (grains are 0.9 px, scattered 0.25 px).
  double worst = 0.0;
  long inked = 0;
  for (int py = 0; py < buf.device_height(); ++py) {
    for (int px = 0; px < buf.device_width(); ++px) {
      if (buf.count(px, py) == 0) {
        continue;
      }
      ++inked;
      const double cx = (px + 0.5) / 2.0, cy = (py + 0.5) / 2.0;
      double best = std::numeric_limits<double>::infinity();
      for (const auto& [x, y] : path) {
        best = std::min(best, std::hypot(x - cx, y - cy));
      }
      worst = std::max(worst, best);
    }
  }
  // And the corner is printed: grains within 1.5 px of the ball's centre at the hit.
  const double hx = view.sx(xh), hy = view.sy(0.0) - kPebbleRadius;
  bool corner = false;
  for (int py = static_cast<int>((hy - 1.5) * 2.0); py <= static_cast<int>((hy + 1.5) * 2.0); ++py) {
    for (int px = static_cast<int>((hx - 1.5) * 2.0); px <= static_cast<int>((hx + 1.5) * 2.0); ++px) {
      corner = corner || buf.count(px, py) > 0;
    }
  }
  // What a chord between the frames around the hit misses the corner by, for comparison.
  double fx0, fy0, fx1, fy1;
  const double ta = std::floor(th / 0.1) * 0.1, tb = ta + 0.1;
  at(ta, fx0, fy0);
  at(tb, fx1, fy1);
  const double cut = std::abs((view.sy(fy1) - view.sy(fy0)) * (hx - view.sx(fx0)) -
                              (view.sx(fx1) - view.sx(fx0)) * (view.sy(0.0) - view.sy(fy0))) /
                     std::hypot(view.sx(fx1) - view.sx(fx0), view.sy(fy1) - view.sy(fy0));
  MESSAGE(trace.grains() << " grains, " << inked << " inked device px; the farthest "
                         << worst << " px from the true flight; a chord across the hit would "
                         << "miss its corner by " << cut << " px");
  CHECK(worst < 1.6);
  CHECK(corner);
  CHECK(cut > 5.0);
}

// The task's Done when: a known periodic setup (a calibration scenario) prints a stable figure
// after 5 min. CF-E1 through the real RtEngine, read at 60 frames a second as the editor reads
// it. Beside it, L-63's other periodic case: the default setup, one ball dropped at the centre,
// bouncing straight up and down. Against both, L-63's hump line, where a dropped ball's figure
// keeps spreading (a fog). (L-63's 4-contact closed orbit, dropped at x = -2.5620, cannot be
// used: the ball falls through the line at its third contact, with the frozen engine's search
// too; see L-67.)
TEST_CASE("B5.5 a periodic calibration orbit prints a stable figure after 5 min") {
  const LiveSetup periodic = cf_e1_setup();
  const LiveSetup closed = bounce::plugin::make_default_live_setup();
  LiveSetup chaotic = bounce::plugin::test::make_bowl(1, 9.0); // rims above the drop: it stays
  chaotic.curve.segments[0].control[1] = {-3.4, -0.6};
  chaotic.curve.segments[0].control[2] = {0.0, 2.4};
  chaotic.curve.segments[1].control[0] = {0.0, 2.4};
  chaotic.curve.segments[1].control[1] = {3.4, -0.6};
  chaotic.balls[0].init.x0 = -2.3;
  chaotic.balls[0].init.y0 = 7.0;

  struct Run {
    std::string name;
    std::vector<long> areas;  // the figure's area at each minute, device px
    std::vector<double> step; // its change over each minute
    std::vector<int> grains;  // on the paper at each minute
  };
  // Framed on the orbit at `px_per_unit`, or (0) on the editor's world at 70 px a unit.
  auto run = [](const std::string& name, const LiveSetup& setup, double px_per_unit) {
    const auto frames = record(setup, 300.0);
    View view{-6.5, 6.5, -1.0, 8.0, 910.0, 630.0};
    if (px_per_unit > 0.0) {
      view = frame_view(frames, px_per_unit);
    }
    InkBuffer buf;
    buf.resize(static_cast<int>(view.width), static_cast<int>(view.height), 2.0);
    OrbitTrace trace;
    Run r{name, {}, {}, {}};
    std::vector<std::uint8_t> before;
    const int per_minute = 60 * 60;
    for (std::size_t i = 0; i < frames.size(); ++i) {
      feed(trace, buf, view, frames[i], setup.gravity);
      CHECK(trace.last_laid() <= kTraceGrainsPerFrame);
      if ((i + 1) % per_minute == 0) {
        auto now = figure(buf);
        r.areas.push_back(area(now));
        r.grains.push_back(trace.grains());
        if (!before.empty()) {
          r.step.push_back(change(before, now));
        }
        before = std::move(now);
      }
    }
    CHECK(trace.grains() <= kTraceCap);
    CHECK(max_count(buf) <= kTraceMaxInk + kOneGrain);
    for (const auto& b : frames.back().balls) { // still on the paper after 5 min
      CHECK(b.x > view.x_min);
      CHECK(b.x < view.x_max);
      CHECK(b.y > view.y_min);
      CHECK(b.y < view.y_max);
    }
    MESSAGE(name << ": " << view.width << " x " << view.height << " px at "
                 << view.width / (view.x_max - view.x_min)
                 << " px a unit ("
                 << std::string(px_per_unit > 0.0 ? "framed on the orbit" : "the editor's world")
                 << "); " << frames.back().t << " s; grains each minute: "
                 << r.grains[0] << " " << r.grains[1] << " " << r.grains[2] << " "
                 << r.grains[3] << " " << r.grains[4]
                 << "; figure area each minute (device px): " << r.areas[0] << " "
                 << r.areas[1] << " " << r.areas[2] << " " << r.areas[3] << " " << r.areas[4]
                 << "; changed over each minute: " << r.step[0] << " " << r.step[1] << " "
                 << r.step[2] << " " << r.step[3]);
    return r;
  };
  // CF-E1's orbit is small (0.4 x 0.03 units): framed at 2000 px a unit, about as wide as the
  // editor's canvas.
  const Run p = run("CF-E1 periodic", periodic, 2000.0);
  // The default line and the hump at about the editor's scale.
  const Run q = run("default line, centre drop", closed, 0.0);
  const Run c = run("hump line, one drop", chaotic, 0.0);
  REQUIRE(p.areas.size() == 5);
  REQUIRE(q.areas.size() == 5);
  REQUIRE(c.areas.size() == 5);
  // The periodic figures: drawn, then they hold (under 2 % of their pixels change over the
  // fifth minute, and their area by less than 2 %).
  for (const Run* r : {&p, &q}) {
    CHECK(r->areas[4] > 1000);
    CHECK(r->step.back() < 0.02);
    CHECK(std::abs(r->areas[4] - r->areas[3]) * 50 < r->areas[4]);
  }
  // The fog keeps changing.
  CHECK(c.step.back() > 5.0 * std::max(p.step.back(), q.step.back()));
}

// A new program lifts the old trace (some grains a frame), and so does turning it off; a
// restart, a jump back in time or a long gap does not join the paths; once lifted, the paper
// is blank again. Nonsense input does no harm.
TEST_CASE("B5.5 a new run, off, restarts and gaps: no joins, nothing left behind") {
  const auto frames = record(bounce::plugin::test::make_bowl(8, 9.0), 6.0);
  View view{-6.5, 6.5, -1.0, 8.0};
  view.width = 650.0;
  view.height = 450.0;
  InkBuffer buf;
  buf.resize(650, 450, 2.0);
  OrbitTrace trace;
  for (const auto& f : frames) {
    feed(trace, buf, view, f, 11.0, 1);
  }
  const int printed = trace.grains();
  CHECK(printed > 5000);
  CHECK(total_ink(buf) > 0);

  // Not running: nothing laid, nothing lifted.
  Motion stopped;
  stopped.live = false;
  trace.update(buf, view, stopped, frames.back().balls.data(),
               static_cast<int>(frames.back().balls.size()), nullptr, 0);
  CHECK(trace.grains() == printed);
  CHECK(trace.last_laid() == 0);

  // A new program: the old trace is lifted over a few frames while the new one prints.
  int frames_to_lift = 0;
  for (std::size_t i = 0; i < 60; ++i) {
    feed(trace, buf, view, frames[i], 11.0, 2);
    if (trace.lifting() > 0) {
      ++frames_to_lift;
    }
  }
  CHECK(trace.lifting() == 0);
  CHECK(frames_to_lift <= printed / bounce::plugin::ink::kTraceLiftPerFrame + 1);
  MESSAGE(printed << " grains of the old trace lifted in " << frames_to_lift + 1 << " frames");

  // Off: lifted entirely; the paper is blank.
  Motion off;
  off.trace = false;
  for (int i = 0; i < 20; ++i) {
    trace.update(buf, view, off, nullptr, 0, nullptr, 0);
  }
  CHECK(trace.grains() == 0);
  CHECK(total_ink(buf) == 0);

  // Time going back (a restart) and a long gap do not join: frame 100 then frame 10, then
  // frame 300 (4 s later): each lays nothing, having nothing to join to.
  feed(trace, buf, view, frames[100], 11.0, 3);
  CHECK(trace.last_laid() == 0);
  feed(trace, buf, view, frames[10], 11.0, 3);
  CHECK(trace.last_laid() == 0);
  feed(trace, buf, view, frames[300], 11.0, 3);
  CHECK(trace.last_laid() == 0);
  feed(trace, buf, view, frames[301], 11.0, 3);
  CHECK(trace.last_laid() > 0);

  // A restart counted by the host (the leg) does not join either, even forward in time.
  {
    Motion m;
    m.live = true;
    m.run = 3;
    m.leg = 1;
    m.t = frames[302].t;
    m.gravity = 11.0;
    trace.update(buf, view, m, frames[302].balls.data(),
                 static_cast<int>(frames[302].balls.size()), nullptr, 0);
    CHECK(trace.last_laid() == 0);
  }

  // Nonsense: NaN and infinite places and times, hits of balls that do not exist, zero or
  // NaN gravity, an empty view.
  {
    Frame f = frames[303];
    f.balls[0].x = std::numeric_limits<double>::quiet_NaN();
    f.balls[1].y = std::numeric_limits<double>::infinity();
    f.hits.push_back({0.0, 0.0, 0.0, 1.0, 1.0, 11.0, 0u, 99, f.t});
    f.hits.push_back({0.0, 0.0, 0.0, 1.0, 1.0, 11.0, 0u, -1, f.t});
    f.hits.push_back({std::nanf(""), 0.0, 0.0, 1.0, 1.0, 11.0, 0u, 2,
                      std::numeric_limits<double>::quiet_NaN()});
    Motion m;
    m.live = true;
    m.run = 3;
    m.leg = 1;
    m.t = f.t;
    m.gravity = std::numeric_limits<double>::quiet_NaN();
    trace.update(buf, view, m, f.balls.data(), static_cast<int>(f.balls.size()), f.hits.data(),
                 static_cast<int>(f.hits.size()));
    m.t = frames[304].t;
    m.gravity = 0.0;
    trace.update(buf, view, m, frames[304].balls.data(),
                 static_cast<int>(frames[304].balls.size()), nullptr, 0);
    View empty;
    m.t = frames[305].t;
    trace.update(buf, empty, m, frames[305].balls.data(),
                 static_cast<int>(frames[305].balls.size()), nullptr, 0);
    m.t = std::numeric_limits<double>::infinity();
    trace.update(buf, view, m, frames[306].balls.data(),
                 static_cast<int>(frames[306].balls.size()), nullptr, 0);
  }
  trace.drop(buf);
  CHECK(trace.grains() == 0);
  CHECK(total_ink(buf) == 0);
}

// 100 balls for 60 s: the ring stays at its cap, no frame lays more than its share, no pixel
// piles past kTraceMaxInk (plus one grain); the same run prints the same trace, bit for bit.
TEST_CASE("B5.5 100 balls: caps hold, and the same run prints the same trace") {
  const auto frames = record(bounce::plugin::test::make_bowl(100, 9.0), 60.0);
  View view{-6.5, 6.5, -1.0, 8.0};
  view.width = 650.0;
  view.height = 450.0;
  auto print = [&](InkBuffer& buf, int& worst_frame) {
    buf.resize(650, 450, 2.0);
    OrbitTrace trace;
    worst_frame = 0;
    for (const auto& f : frames) {
      feed(trace, buf, view, f, 11.0);
      worst_frame = std::max(worst_frame, trace.last_laid());
    }
    return trace.grains();
  };
  InkBuffer a, b;
  int wa = 0, wb = 0;
  const int ga = print(a, wa);
  const int gb = print(b, wb);
  MESSAGE("100 balls, 60 s: " << ga << " grains on the paper, at most " << wa
                              << " laid in a frame, deepest pixel " << max_count(a)
                              << " (one full coat = " << kFull << ")");
  CHECK(ga == kTraceCap);
  CHECK(wa <= kTraceGrainsPerFrame);
  CHECK(max_count(a) <= kTraceMaxInk + kOneGrain);
  CHECK(ga == gb);
  CHECK(a.counts() == b.counts());
}
