// SPDX-License-Identifier: GPL-3.0-only
#include "live_playback.hpp"

#include "rt_collision.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace bounce::plugin {
namespace {

double next_x_min(double x_contact, double vx) {
  if (vx > 0.0) {
    return std::nextafter(x_contact, std::numeric_limits<double>::infinity());
  }
  if (vx < 0.0) {
    return std::nextafter(x_contact, -std::numeric_limits<double>::infinity());
  }
  return x_contact;
}

bool time_less_bezier(double t_a, int ball_a, int seg_a, double t_b, int ball_b, int seg_b) {
  if (t_a != t_b) {
    return t_a < t_b;
  }
  if (ball_a != ball_b) {
    return ball_a < ball_b;
  }
  return seg_a < seg_b;
}

bounce::core::engine::ReflectedVelocity reflect_bezier(
    const bounce::core::curve::CompiledBezierSegment& segment, double s, double vx, double vy,
    double restitution) {
  const auto n = bounce::core::curve::normal(segment, s);
  const double vn = vx * n.nx + vy * n.ny;
  bounce::core::engine::ReflectedVelocity out{};
  out.vx = vx - (1.0 + restitution) * vn * n.nx;
  out.vy = vy - (1.0 + restitution) * vn * n.ny;
  out.normal_speed_out = std::abs(restitution * vn);
  return out;
}

// Numbers in the setup text are locale-independent (a host may run with a decimal comma):
// %.17g in the C locale out, a correctly rounded strtod in the C locale in, so a double
// survives the round trip bit for bit (B1.2).
#if defined(__APPLE__)
locale_t c_locale() {
  static const locale_t loc = newlocale(LC_ALL_MASK, "C", nullptr);
  return loc;
}
#endif

std::string fmt_num(double v) {
  char buf[64];
#if defined(__APPLE__)
  snprintf_l(buf, sizeof(buf), c_locale(), "%.17g", v);
#else
  std::snprintf(buf, sizeof(buf), "%.17g", v);
#endif
  return buf;
}

double c_strtod(const char* text) {
#if defined(__APPLE__)
  return strtod_l(text, nullptr, c_locale());
#else
  return std::strtod(text, nullptr);
#endif
}

// Locate curve sample at world x (segment + s + y). Needed for vertical drops:
// frozen step_ball_next_collision_bezier early-outs when vx==0.
bool locate_bezier_at_x(const bounce::core::curve::CompiledPiecewiseBezier& curve, double x,
                        int& segment_index, double& s_out, double& y_out) {
  constexpr double kEps = 1e-9;
  for (std::size_t si = 0; si < curve.segments.size(); ++si) {
    const auto& segment = curve.segments[si];
    // B7.4: only the controls the piece has (a quadratic's fourth slot is unused, (0, 0)):
    // taking it widened every quadratic's box to x = 0, so a ball dropped straight down
    // between a piece and the centre was found on that piece, at its end, in mid-air.
    const int controls = segment.kind == bounce::core::curve::BezierKind::Quadratic ? 3 : 4;
    double xmin = segment.control[0].x;
    double xmax = segment.control[0].x;
    for (int c = 1; c < controls; ++c) {
      xmin = std::min(xmin, segment.control[static_cast<std::size_t>(c)].x);
      xmax = std::max(xmax, segment.control[static_cast<std::size_t>(c)].x);
    }
    if (x < xmin - kEps || x > xmax + kEps) {
      continue;
    }
    double slo = 0.0;
    double shi = 1.0;
    for (int i = 0; i < 64; ++i) {
      const double sm = 0.5 * (slo + shi);
      const double xm = bounce::core::curve::eval(segment, sm).x;
      if (xm < x) {
        slo = sm;
      } else {
        shi = sm;
      }
    }
    const double s = 0.5 * (slo + shi);
    const auto p = bounce::core::curve::eval(segment, s);
    segment_index = static_cast<int>(si);
    s_out = s;
    y_out = p.y;
    return true;
  }
  return false;
}

// Closed-form vertical drop (vx==0) onto the curve under gravity. The frozen Bézier
// VCA returns found=false for vx==0; without this path live Play marks balls settled
// immediately and they vanish at (0,0).
bounce::core::engine::BallCollisionStep step_vertical_drop_bezier(
    const bounce::core::curve::CompiledPiecewiseBezier& curve,
    const bounce::core::engine::BallisticInit& init) {
  bounce::core::engine::BallCollisionStep out{};
  if (init.vx != 0.0) {
    return out;
  }
  int seg = -1;
  double s = 0.0;
  double y_curve = 0.0;
  if (!locate_bezier_at_x(curve, init.x0, seg, s, y_curve)) {
    return out;
  }

  // y0 + vy t - 0.5 g t^2 = y_curve  →  (g/2) t^2 - vy t + (y_curve - y0) = 0
  const double a = 0.5 * init.g;
  const double b = -init.vy;
  const double c = y_curve - init.y0;
  double t_hit = -1.0;
  constexpr double kTMin = 1e-9;
  if (std::abs(a) < 1e-18) {
    if (std::abs(b) < 1e-18) {
      return out;
    }
    const double t = -c / b;
    if (t > kTMin) {
      t_hit = t;
    }
  } else {
    const double disc = b * b - 4.0 * a * c;
    if (disc < 0.0) {
      return out;
    }
    const double root = std::sqrt(disc);
    const double t1 = (-b - root) / (2.0 * a);
    const double t2 = (-b + root) / (2.0 * a);
    for (double t : {t1, t2}) {
      if (t > kTMin && (t_hit < 0.0 || t < t_hit)) {
        t_hit = t;
      }
    }
  }
  if (t_hit < 0.0) {
    return out;
  }

  const double vy_contact = init.vy - init.g * t_hit;
  const auto& segment = curve.segments[static_cast<std::size_t>(seg)];
  const auto n = bounce::core::curve::normal(segment, s);
  const double impact = std::abs(init.vx * n.nx + vy_contact * n.ny);
  out.found = true;
  out.accepted = bounce::core::engine::impact_at_or_above_graze(impact);
  out.t = t_hit;
  out.x = init.x0;
  out.y = y_curve;
  out.impact_speed = impact;
  out.segment_index = seg;
  out.segment_s = s;
  out.root_path = bounce::core::engine::CollisionRootPath::BezierTimeFallback;
  return out;
}

} // namespace

LiveSetup make_default_live_setup() {
  LiveSetup setup{};
  setup.domain_min = -6.0;
  setup.domain_max = 6.0;
  setup.gravity = 11.0;
  setup.pitch.field_fit = true;

  // Symmetric about x=0 (decision 26 / C-004-T4).
  bounce::core::curve::CompiledBezierSegment a{};
  a.kind = bounce::core::curve::BezierKind::Quadratic;
  a.control[0] = {-6.0, 6.0};
  a.control[1] = {-3.0, 0.5};
  a.control[2] = {0.0, 0.5};

  bounce::core::curve::CompiledBezierSegment b{};
  b.kind = bounce::core::curve::BezierKind::Quadratic;
  b.control[0] = {0.0, 0.5};
  b.control[1] = {3.0, 0.5};
  b.control[2] = {6.0, 6.0};

  setup.curve.segments = {a, b};

  // Default line: horizontal above the curve, symmetric about x=0.
  setup.line_p0 = {-5.0, 7.0};
  setup.line_p1 = {5.0, 7.0};
  setup.line_count = 1;
  regenerate_line_balls(setup);
  return setup;
}

int clamp_line_count(int n) {
  return n < kMinLiveBalls ? kMinLiveBalls : (n > kMaxLiveBalls ? kMaxLiveBalls : n);
}

LockReference tempo_lock_reference(const LiveSetup& setup) {
  using bounce::core::curve::Vec2;
  LockReference out{};
  // The ball line's height at the centre.
  const Vec2 a = setup.line_p0;
  const Vec2 b = setup.line_p1;
  double top = 0.0;
  if (a.x == b.x) {
    top = 0.5 * (a.y + b.y);
  } else {
    const double u = (kFixedCenterX - a.x) / (b.x - a.x);
    top = (1.0 - u) * a.y + u * b.y;
  }
  if (!std::isfinite(top)) {
    return out;
  }
  // The highest point of the curve at x = 0 below it.
  double best = -std::numeric_limits<double>::infinity();
  auto consider = [&](const bounce::core::curve::CompiledBezierSegment& seg, double s) {
    if (!(s >= 0.0 && s <= 1.0)) {
      return;
    }
    const double y = bounce::core::curve::eval(seg, s).y;
    if (std::isfinite(y) && y < top && y > best) {
      best = y;
    }
  };
  for (const auto& seg : setup.curve.segments) {
    if (seg.kind != bounce::core::curve::BezierKind::Quadratic) {
      continue; // the live editor makes quadratic segments only
    }
    const double x0 = seg.control[0].x - kFixedCenterX;
    const double x1 = seg.control[1].x - kFixedCenterX;
    const double x2 = seg.control[2].x - kFixedCenterX;
    // x(s) = (x0 − 2·x1 + x2)·s² + 2·(x1 − x0)·s + x0 = 0
    const double qa = x0 - 2.0 * x1 + x2;
    const double qb = 2.0 * (x1 - x0);
    const double qc = x0;
    if (x0 == 0.0) {
      consider(seg, 0.0);
    }
    if (x2 == 0.0) {
      consider(seg, 1.0);
    }
    if (qa == 0.0) {
      if (qb != 0.0) {
        consider(seg, -qc / qb);
      } else if (qc == 0.0) {
        consider(seg, 0.0); // the segment lies on the centre line: its ends
        consider(seg, 1.0);
      }
      continue;
    }
    const double disc = qb * qb - 4.0 * qa * qc;
    if (disc < 0.0) {
      continue;
    }
    // The stable pair of roots.
    const double r = std::sqrt(disc);
    const double q = -0.5 * (qb + (qb >= 0.0 ? r : -r));
    if (q != 0.0) {
      consider(seg, q / qa);
      consider(seg, qc / q);
    } else {
      consider(seg, 0.0);
    }
  }
  const double h = top - best;
  if (std::isfinite(h) && h > 1e-9) {
    out.height = h;
    out.problem = LockProblem::None;
  }
  return out;
}

BallLine LiveSetup::ballLine(int index) const {
  int left = line_count;
  int i = 1;
  for (auto line : extra_lines) {
    line.count = std::min(line.count, left);
    if (i++ == index) {
      return line;
    }
    left -= line.count;
  }
  return {line_p0, line_p1, left};
}

void LiveSetup::setLineEnd(int index, int end, bounce::core::curve::Vec2 p) {
  if (index == 0) {
    (end == 0 ? line_p0 : line_p1) = p;
  } else {
    auto& line = extra_lines[static_cast<std::size_t>(index - 1)];
    (end == 0 ? line.p0 : line.p1) = p;
  }
  regenerate_line_balls(*this);
}

namespace {
LiveBallSpec placed_ball(const BallLine& line, int i, int id, double gravity) {
  const double t = line.count == 1 ? 0.5 : static_cast<double>(i) / (line.count - 1);
  LiveBallSpec ball{};
  ball.ball_id = id;
  ball.init.x0 = (1.0 - t) * line.p0.x + t * line.p1.x;
  ball.init.y0 = (1.0 - t) * line.p0.y + t * line.p1.y;
  ball.init.g = gravity;
  return ball;
}

// Also runs on the audio thread. Fill the reserved slots in two passes without allocation.
void fill_lines(LiveSetup& s) {
  int id = 0;
  auto fill = [&](BallLine line) {
    for (int i = 0; i < line.count; ++i) {
      s.balls[static_cast<std::size_t>(id)] = placed_ball(line, i, id, s.gravity);
      ++id;
    }
  };
  fill(s.ballLine(0));
  for (auto line : s.extra_lines) {
    line.count = std::min(line.count, s.line_count - id);
    fill(line);
  }
}
} // namespace

LiveBallSpec line_ball(const LiveSetup& setup, int i, int n) {
  return placed_ball({setup.line_p0, setup.line_p1, n}, i, i, setup.gravity);
}

namespace {
// B7.9: the balls in play: `line` of the ball line's, then the first `k` of `singles` (ids
// renumbered on from the line's). The same arithmetic as LivePlayback::restart_with.
void build_balls(LiveSetup& setup, int line, const LiveBallSpec* singles, int k) {
  setup.line_count = line;
  setup.balls.clear();
  setup.balls.reserve(static_cast<std::size_t>(line + k));
  setup.balls.resize(static_cast<std::size_t>(line));
  fill_lines(setup);
  for (int j = 0; j < k; ++j) {
    LiveBallSpec b = singles[j];
    b.ball_id = line + j;
    b.single = true;
    b.init.g = setup.gravity;
    setup.balls.push_back(b);
  }
}

// Every single ball, in play first (oldest first), then those out of play.
std::vector<LiveBallSpec> all_singles(const LiveSetup& setup) {
  std::vector<LiveBallSpec> out;
  for (const auto& b : setup.balls) {
    if (b.single) {
      out.push_back(b);
    }
  }
  out.insert(out.end(), setup.spare_singles.begin(), setup.spare_singles.end());
  return out;
}
} // namespace

int single_count(const LiveSetup& setup) {
  int n = 0;
  for (const auto& b : setup.balls) {
    n += b.single ? 1 : 0;
  }
  return n;
}

void regenerate_line_balls(LiveSetup& setup) {
  std::vector<LiveBallSpec> singles;
  for (const auto& b : setup.balls) {
    if (b.single) {
      singles.push_back(b);
    }
  }
  if (setup.line_count > 0 || singles.empty()) {
    // Balls on the line again: the single balls out of play come back first.
    singles.insert(singles.end(), setup.spare_singles.begin(), setup.spare_singles.end());
    setup.spare_singles.clear();
  }
  const int k = std::min(static_cast<int>(singles.size()), kMaxLiveBalls);
  setup.spare_singles.insert(setup.spare_singles.begin(),
                             singles.begin() + k, singles.end()); // past 100: out of play
  const int n = std::clamp(setup.line_count, k == 0 ? kMinLiveBalls : 0, kMaxLiveBalls - k);
  build_balls(setup, n, singles.data(), k);
}

void place_balls(LiveSetup& setup, int total) {
  const int n = clamp_line_count(total);
  if (n == static_cast<int>(setup.balls.size())) {
    return;
  }
  const auto singles = all_singles(setup);
  const int k = std::min(static_cast<int>(singles.size()), n);
  build_balls(setup, n - k, singles.data(), k);
  setup.spare_singles.assign(singles.begin() + k, singles.end());
}

void sync_shared_controls(LiveSetup& setup) {
  auto& segs = setup.curve.segments;
  for (std::size_t i = 1; i < segs.size(); ++i) {
    segs[i].control[0] = segs[i - 1].control[2];
  }
}

void recompute_domain(LiveSetup& setup) {
  if (setup.curve.segments.empty()) {
    setup.domain_min = 0.0;
    setup.domain_max = 1.0;
    return;
  }
  double xmin = setup.curve.segments.front().control[0].x;
  double xmax = xmin;
  for (const auto& seg : setup.curve.segments) {
    for (int c = 0; c < 3; ++c) {
      xmin = std::min(xmin, seg.control[static_cast<std::size_t>(c)].x);
      xmax = std::max(xmax, seg.control[static_cast<std::size_t>(c)].x);
    }
  }
  setup.domain_min = xmin;
  setup.domain_max = xmax;
}

double line_reach(const bounce::core::curve::CompiledPiecewiseBezier& line) {
  using bounce::core::curve::BezierKind;
  using bounce::core::curve::eval;
  double reach = 0.0;
  const auto take = [&](const bounce::core::curve::CompiledBezierSegment& seg, double s) {
    if (s >= 0.0 && s <= 1.0) {
      const double a = std::fabs(eval(seg, s).x);
      if (std::isfinite(a)) {
        reach = std::max(reach, a);
      }
    }
  };
  for (const auto& seg : line.segments) {
    take(seg, 0.0);
    take(seg, 1.0);
    const auto& c = seg.control;
    if (seg.kind == BezierKind::Quadratic) {
      // x'(s) = 0 at s = (x0 − x1) / (x0 − 2 x1 + x2).
      const double d = c[0].x - 2.0 * c[1].x + c[2].x;
      if (d != 0.0) {
        take(seg, (c[0].x - c[1].x) / d);
      }
    } else {
      // x'(s)/3 = a s² + b s + k, from the cubic's Bernstein form.
      const double k = c[1].x - c[0].x;
      const double b = 2.0 * (c[2].x - 2.0 * c[1].x + c[0].x);
      const double a = c[3].x - 3.0 * c[2].x + 3.0 * c[1].x - c[0].x;
      if (a == 0.0) {
        if (b != 0.0) {
          take(seg, -k / b);
        }
      } else {
        const double disc = b * b - 4.0 * a * k;
        if (disc >= 0.0) {
          const double r = std::sqrt(disc);
          take(seg, (-b - r) / (2.0 * a));
          take(seg, (-b + r) / (2.0 * a));
        }
      }
    }
  }
  return reach;
}

void fit_zones(LiveSetup& setup) {
  if (setup.pitch.field_fit) {
    setup.pitch.field_half_width = std::max(line_reach(setup.curve), kMinFieldHalfWidth);
  }
}

namespace {
// B6.1: a JSON string literal: UTF-8 bytes as they are; quote, backslash and control
// characters escaped.
std::string json_text(const std::string& in) {
  std::string out = "\"";
  for (const char c : in) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\t') {
      out += "\\t";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\b') {
      out += "\\b";
    } else if (c == '\f') {
      out += "\\f";
    } else if (u < 0x20) { // read back as '?' (the reader keeps setup text ASCII-safe)
      char buf[8];
      std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(u));
      out += buf;
    } else {
      out += c;
    }
  }
  return out + "\"";
}
} // namespace

std::string setup_to_json(const LiveSetup& setup) {
  std::ostringstream out;
  out << "{\n";
  out << "  \"schema\": \"" << kSetupSchema << "\",\n";
  out << "  \"version\": " << kSetupSchemaVersion << ",\n";
  if (!setup.preset.name.empty()) {
    out << "  \"preset\": {\"name\": " << json_text(setup.preset.name)
        << ", \"about\": " << json_text(setup.preset.about);
    if (setup.preset.order > 0) {
      out << ", \"order\": " << setup.preset.order;
    }
    if (setup.preset.sum != 0) {
      char hex[24];
      std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(setup.preset.sum));
      out << ", \"sum\": \"" << hex << "\"";
    }
    out << "},\n";
  }
  out << "  \"gravity\": " << fmt_num(setup.gravity) << ",\n";
  out << "  \"domain_min\": " << fmt_num(setup.domain_min) << ",\n";
  out << "  \"domain_max\": " << fmt_num(setup.domain_max) << ",\n";
  out << "  \"line\": {\n";
  out << "    \"count\": " << setup.line_count << ",\n";
  out << "    \"p0\": [" << fmt_num(setup.line_p0.x) << ", " << fmt_num(setup.line_p0.y)
      << "],\n";
  out << "    \"p1\": [" << fmt_num(setup.line_p1.x) << ", " << fmt_num(setup.line_p1.y)
      << "]\n";
  out << "  },\n";
  if (!setup.extra_lines.empty()) {
    out << "  \"extra_lines\": [";
    bool first = true;
    for (const auto& line : setup.extra_lines) {
      out << (first ? "" : ", ") << "{\"p0\": [" << fmt_num(line.p0.x) << ", "
          << fmt_num(line.p0.y) << "], \"p1\": [" << fmt_num(line.p1.x) << ", "
          << fmt_num(line.p1.y) << "], \"count\": " << line.count << "}";
      first = false;
    }
    out << "],\n";
  }
  out << "  \"transport\": {\"follow_host\": " << (setup.follow_host ? "true" : "false")
      << ", \"restart_bars\": " << setup.restart_bars << "},\n";
  {
    const PitchMap& m = setup.pitch;
    out << "  \"pitch\": {\"source\": \""
        << (m.source == PitchSource::Classic ? "classic" : "position") << "\", \"root\": "
        << m.root << ", \"scale\": \"" << scale_name(m.scale) << "\", \"custom\": [";
    bool first = true;
    for (int b = 0; b < 12; ++b) {
      if ((m.custom_mask >> b) & 1u) {
        out << (first ? "" : ", ") << b;
        first = false;
      }
    }
    out << "], \"range_octaves\": " << m.range_octaves << ", \"transpose\": " << m.transpose
        << ", \"field_half_width\": " << fmt_num(m.field_half_width);
    if (m.field_fit) {
      out << ", \"field_fit\": true"; // B7.11; absent: false (setups saved before)
    }
    out << "},\n";
  }
  {
    const NoteShape& n = setup.notes;
    out << "  \"notes\": {\"length\": \"" << length_mode_name(n.length)
        << "\", \"length_ms\": " << fmt_num(n.length_ms)
        << ", \"air_percent\": " << fmt_num(n.air_percent)
        << ", \"velocity_min\": " << n.velocity_min << ", \"velocity_max\": " << n.velocity_max
        << ", \"velocity_curve\": " << fmt_num(n.velocity_curve) << "},\n";
  }
  {
    const TempoSettings t = sanitized(setup.tempo);
    out << "  \"tempo\": {\"lock\": " << (t.lock ? "true" : "false")
        << ", \"fall_beats\": " << fmt_num(t.fall_beats) << ", \"bpm\": " << fmt_num(t.bpm)
        << ", \"quantize\": \"" << kGridChoices[static_cast<std::size_t>(t.quantize)].name
        << "\", \"swing\": " << fmt_num(t.swing) << "},\n";
  }
  {
    const ViewPrefs& v = setup.view;
    out << "  \"view\": {\"orbit_trace\": " << (v.orbit_trace ? "true" : "false")
        << ", \"scale\": " << fmt_num(v.scale) << "},\n";
  }
  out << "  \"curve\": {\n";
  out << "    \"family\": \"piecewise-bezier\",\n";
  out << "    \"segments\": [\n";
  for (std::size_t i = 0; i < setup.curve.segments.size(); ++i) {
    const auto& s = setup.curve.segments[i];
    out << "      {\"kind\": \"quadratic\", \"controls\": [";
    for (int c = 0; c < 3; ++c) {
      if (c) {
        out << ", ";
      }
      out << "[" << fmt_num(s.control[static_cast<std::size_t>(c)].x) << ", "
          << fmt_num(s.control[static_cast<std::size_t>(c)].y) << "]";
    }
    out << "]}";
    if (i + 1 < setup.curve.segments.size()) {
      out << ",";
    }
    out << "\n";
  }
  out << "    ]\n";
  out << "  },\n";
  out << "  \"balls\": [\n";
  for (std::size_t i = 0; i < setup.balls.size(); ++i) {
    const auto& b = setup.balls[i];
    out << "    {\"ball_id\": " << b.ball_id << ", \"x\": " << fmt_num(b.init.x0)
        << ", \"y\": " << fmt_num(b.init.y0) << ", \"vx\": " << fmt_num(b.init.vx)
        << ", \"vy\": " << fmt_num(b.init.vy) << ", \"restitution\": " << fmt_num(b.restitution)
        << (b.single ? ", \"single\": true" : "") << "}";
    if (i + 1 < setup.balls.size()) {
      out << ",";
    }
    out << "\n";
  }
  out << "  ]";
  // B7.9: single balls out of play (Balls lowered below them), to come back as placed.
  if (!setup.spare_singles.empty()) {
    out << ",\n  \"spare_singles\": [\n";
    for (std::size_t i = 0; i < setup.spare_singles.size(); ++i) {
      const auto& b = setup.spare_singles[i];
      out << "    {\"x\": " << fmt_num(b.init.x0) << ", \"y\": " << fmt_num(b.init.y0)
          << ", \"vx\": " << fmt_num(b.init.vx) << ", \"vy\": " << fmt_num(b.init.vy)
          << ", \"restitution\": " << fmt_num(b.restitution) << "}"
          << (i + 1 < setup.spare_singles.size() ? "," : "") << "\n";
    }
    out << "  ]";
  }
  out << "\n}\n";
  return out.str();
}

bool write_setup_json(const LiveSetup& setup, const std::string& path, std::string& error) {
  std::ofstream f(path);
  if (!f) {
    error = "failed to open " + path;
    return false;
  }
  f << setup_to_json(setup);
  if (!f) {
    error = "failed to write " + path;
    return false;
  }
  return true;
}

namespace {

// A small JSON reader for the setup (no third-party JSON). Parses the whole text into a
// tree first, so unknown fields of any shape can be skipped (B1.2: a state written by a
// later Bounce loads what this one knows).
struct JsonValue {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0.0;
  std::string text;
  std::vector<JsonValue> items;
  std::vector<std::pair<std::string, JsonValue>> fields;

  const JsonValue* get(std::string_view key) const {
    if (kind != Kind::Object) {
      return nullptr;
    }
    for (const auto& f : fields) {
      if (f.first == key) {
        return &f.second;
      }
    }
    return nullptr;
  }
};

class JsonReader {
public:
  explicit JsonReader(std::string_view text) : s_(text) {}

  bool parse(JsonValue& out, std::string& error) {
    if (!value(out, 0)) {
      error = error_.empty() ? "malformed JSON" : error_;
      error += " at byte " + std::to_string(i_);
      return false;
    }
    ws();
    if (i_ != s_.size()) {
      error = "trailing data after JSON at byte " + std::to_string(i_);
      return false;
    }
    return true;
  }

private:
  static constexpr int kMaxDepth = 32;

  void ws() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) {
      ++i_;
    }
  }

  bool fail(const char* what) {
    if (error_.empty()) {
      error_ = what;
    }
    return false;
  }

  bool lit(std::string_view word) {
    if (s_.substr(i_, word.size()) != word) {
      return fail("unknown literal");
    }
    i_ += word.size();
    return true;
  }

  bool value(JsonValue& v, int depth) {
    if (depth > kMaxDepth) {
      return fail("JSON nested too deep");
    }
    ws();
    if (i_ >= s_.size()) {
      return fail("unexpected end of JSON");
    }
    const char c = s_[i_];
    if (c == '{') {
      return object(v, depth);
    }
    if (c == '[') {
      return array(v, depth);
    }
    if (c == '"') {
      v.kind = JsonValue::Kind::String;
      return string(v.text);
    }
    if (c == 't') {
      v.kind = JsonValue::Kind::Bool;
      v.boolean = true;
      return lit("true");
    }
    if (c == 'f') {
      v.kind = JsonValue::Kind::Bool;
      v.boolean = false;
      return lit("false");
    }
    if (c == 'n') {
      v.kind = JsonValue::Kind::Null;
      return lit("null");
    }
    v.kind = JsonValue::Kind::Number;
    return number(v.number);
  }

  bool object(JsonValue& v, int depth) {
    v.kind = JsonValue::Kind::Object;
    ++i_; // {
    ws();
    if (i_ < s_.size() && s_[i_] == '}') {
      ++i_;
      return true;
    }
    while (true) {
      ws();
      std::string key;
      if (i_ >= s_.size() || s_[i_] != '"' || !string(key)) {
        return fail("expected a field name");
      }
      ws();
      if (i_ >= s_.size() || s_[i_] != ':') {
        return fail("expected ':'");
      }
      ++i_;
      JsonValue child;
      if (!value(child, depth + 1)) {
        return false;
      }
      v.fields.emplace_back(std::move(key), std::move(child));
      ws();
      if (i_ < s_.size() && s_[i_] == ',') {
        ++i_;
        continue;
      }
      if (i_ < s_.size() && s_[i_] == '}') {
        ++i_;
        return true;
      }
      return fail("expected ',' or '}'");
    }
  }

  bool array(JsonValue& v, int depth) {
    v.kind = JsonValue::Kind::Array;
    ++i_; // [
    ws();
    if (i_ < s_.size() && s_[i_] == ']') {
      ++i_;
      return true;
    }
    while (true) {
      JsonValue child;
      if (!value(child, depth + 1)) {
        return false;
      }
      v.items.push_back(std::move(child));
      ws();
      if (i_ < s_.size() && s_[i_] == ',') {
        ++i_;
        continue;
      }
      if (i_ < s_.size() && s_[i_] == ']') {
        ++i_;
        return true;
      }
      return fail("expected ',' or ']'");
    }
  }

  bool string(std::string& out) {
    ++i_; // opening quote
    out.clear();
    while (i_ < s_.size() && s_[i_] != '"') {
      char c = s_[i_++];
      if (c == '\\') {
        if (i_ >= s_.size()) {
          return fail("unterminated string");
        }
        const char e = s_[i_++];
        switch (e) {
        case 'n': c = '\n'; break;
        case 't': c = '\t'; break;
        case 'r': c = '\r'; break;
        case 'b': c = '\b'; break;
        case 'f': c = '\f'; break;
        case 'u':
          // Setup keys and values are ASCII; a \u escape is kept as '?'.
          if (i_ + 4 > s_.size()) {
            return fail("bad \\u escape");
          }
          i_ += 4;
          c = '?';
          break;
        default: c = e; break; // \" \\ \/
        }
      }
      out.push_back(c);
    }
    if (i_ >= s_.size()) {
      return fail("unterminated string");
    }
    ++i_; // closing quote
    return true;
  }

  // JSON number grammar only (no "nan", "inf", hex, leading '+'), then a correctly
  // rounded, locale-independent conversion: %.17g text reads back to the same bits.
  bool number(double& out) {
    const std::size_t start = i_;
    if (i_ < s_.size() && s_[i_] == '-') {
      ++i_;
    }
    const auto digits = [&] {
      const std::size_t d0 = i_;
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') {
        ++i_;
      }
      return i_ > d0;
    };
    if (!digits()) {
      return fail("expected a value");
    }
    if (i_ < s_.size() && s_[i_] == '.') {
      ++i_;
      if (!digits()) {
        return fail("bad number");
      }
    }
    if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
      ++i_;
      if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) {
        ++i_;
      }
      if (!digits()) {
        return fail("bad number");
      }
    }
    const std::string token(s_.substr(start, i_ - start));
    out = c_strtod(token.c_str());
    return true;
  }

  std::string_view s_;
  std::size_t i_ = 0;
  std::string error_;
};

bool finite_number(const JsonValue* v, double& out) {
  if (v == nullptr || v->kind != JsonValue::Kind::Number || !std::isfinite(v->number)) {
    return false;
  }
  out = v->number;
  return true;
}

bool finite_vec2(const JsonValue* v, bounce::core::curve::Vec2& out) {
  if (v == nullptr || v->kind != JsonValue::Kind::Array || v->items.size() != 2) {
    return false;
  }
  bounce::core::curve::Vec2 p{};
  if (!finite_number(&v->items[0], p.x) || !finite_number(&v->items[1], p.y)) {
    return false;
  }
  out = p;
  return true;
}

// An integer field: finite and whole, within [lo, hi] after clamping.
bool int_number(const JsonValue* v, int lo, int hi, int& out) {
  double d = 0.0;
  if (!finite_number(v, d) || d != std::floor(d)) {
    return false;
  }
  out = static_cast<int>(std::clamp(d, static_cast<double>(lo), static_cast<double>(hi)));
  return true;
}

} // namespace

bool parse_setup_json(std::string_view text, LiveSetup& setup, SetupLoadReport& report) {
  report = {};
  JsonValue root;
  if (!JsonReader(text).parse(root, report.error)) {
    return false;
  }
  if (root.kind != JsonValue::Kind::Object) {
    report.error = "setup is not a JSON object";
    return false;
  }

  // Version: "bounce-plugin-setup-v1" (C-003/C-004, no version field) or
  // "bounce-plugin-setup" with "version": n (B1.2 on).
  const JsonValue* schema = root.get("schema");
  if (schema == nullptr || schema->kind != JsonValue::Kind::String) {
    report.error = "no \"schema\": not a Bounce setup";
    return false;
  }
  if (schema->text == kSetupSchemaV1) {
    report.version = 1;
  } else if (schema->text == kSetupSchema) {
    double v = 0.0;
    if (!finite_number(root.get("version"), v) || v != std::floor(v) || v < 1.0 ||
        v > static_cast<double>(std::numeric_limits<int>::max())) {
      report.error = "bad or missing \"version\"";
      return false;
    }
    report.version = static_cast<int>(v);
    if (report.version > kSetupSchemaVersion) {
      report.notes.push_back("written by a later Bounce (version " +
                             std::to_string(report.version) + "): fields it added are ignored");
    }
  } else {
    report.error = "unsupported schema: " + schema->text;
    return false;
  }

  // Every field is optional: a missing or unusable one keeps the default setup's value.
  LiveSetup out = make_default_live_setup();
  out.pitch.field_fit = false; // Older saves and manually sized keyboards omit field_fit.
  const auto note = [&](std::string what) { report.notes.push_back(std::move(what)); };

  if (const JsonValue* g = root.get("gravity")) {
    double v = 0.0;
    if (finite_number(g, v) && v > 0.0) {
      out.gravity = v;
    } else {
      note("gravity unusable: default kept");
    }
  }

  if (const JsonValue* line = root.get("line")) {
    if (const JsonValue* c = line->get("count")) {
      // B7.9: since version 9 the line may hold none (every ball single).
      if (!int_number(c, report.version >= 9 ? 0 : kMinLiveBalls, kMaxLiveBalls, out.line_count)) {
        note("line.count unusable: default kept");
      }
    }
    if (const JsonValue* p = line->get("p0"); p != nullptr && !finite_vec2(p, out.line_p0)) {
      note("line.p0 unusable: default kept");
    }
    if (const JsonValue* p = line->get("p1"); p != nullptr && !finite_vec2(p, out.line_p1)) {
      note("line.p1 unusable: default kept");
    }
  }

  if (const auto* lines = root.get("extra_lines")) {
    if (lines->kind != JsonValue::Kind::Array || lines->items.size() >= kMaxLiveBalls) {
      note("extra_lines unusable: dropped");
    } else {
      int remaining = kMaxLiveBalls;
      for (const auto& item : lines->items) {
        BallLine line{};
        if (!finite_vec2(item.get("p0"), line.p0) || !finite_vec2(item.get("p1"), line.p1) ||
            !int_number(item.get("count"), 0, remaining, line.count)) {
          note("extra_lines unusable: dropped");
          out.extra_lines.clear();
          break;
        }
        remaining -= line.count;
        out.extra_lines.push_back(line);
      }
    }
  }

  if (const JsonValue* tr = root.get("transport")) {
    if (const JsonValue* f = tr->get("follow_host")) {
      if (f->kind == JsonValue::Kind::Bool) {
        out.follow_host = f->boolean;
      } else {
        note("transport.follow_host unusable: default kept");
      }
    }
    if (const JsonValue* r = tr->get("restart_bars")) {
      double v = 0.0;
      if (finite_number(r, v) &&
          (v == 0.0 || v == 1.0 || v == 2.0 || v == 4.0 || v == 8.0)) {
        out.restart_bars = static_cast<int>(v);
      } else {
        note("transport.restart_bars unusable (0, 1, 2, 4 or 8): default kept");
      }
    }
  }

  // B2.1: the pitch mapping. States written before it (versions 1–3) had none and played
  // the Classic rule: they keep it, so a reopened project sounds as it did.
  if (report.version < 4) {
    out.pitch = classic_pitch_map();
  }
  if (const JsonValue* p = root.get("pitch")) {
    PitchMap m = out.pitch;
    if (p->kind != JsonValue::Kind::Object) {
      note("pitch unusable: default mapping kept");
    } else {
      if (const JsonValue* v = p->get("source")) {
        if (v->kind == JsonValue::Kind::String && v->text == "position") {
          m.source = PitchSource::Position;
        } else if (v->kind == JsonValue::Kind::String && v->text == "classic") {
          m.source = PitchSource::Classic;
        } else {
          note("pitch.source unusable (position or classic): default kept");
        }
      }
      if (const JsonValue* v = p->get("root"); v != nullptr && !int_number(v, 0, 127, m.root)) {
        note("pitch.root unusable: default kept");
      }
      if (const JsonValue* v = p->get("scale")) {
        if (v->kind != JsonValue::Kind::String || !scale_from_name(v->text, m.scale)) {
          note("pitch.scale unusable: default kept");
        }
      }
      if (const JsonValue* v = p->get("custom")) {
        bool ok = v->kind == JsonValue::Kind::Array;
        std::uint16_t mask = 1u; // the Root is always in the scale
        for (std::size_t i = 0; ok && i < v->items.size(); ++i) {
          double d = 0.0;
          ok = finite_number(&v->items[i], d) && d == std::floor(d) && d >= 0.0 && d <= 11.0;
          if (ok) {
            mask = static_cast<std::uint16_t>(mask | (1u << static_cast<int>(d)));
          }
        }
        if (ok) {
          m.custom_mask = mask;
        } else {
          note("pitch.custom unusable (semitones 0 to 11): default kept");
        }
      }
      if (const JsonValue* v = p->get("range_octaves");
          v != nullptr && !int_number(v, kMinRangeOctaves, kMaxRangeOctaves, m.range_octaves)) {
        note("pitch.range_octaves unusable: default kept");
      }
      if (const JsonValue* v = p->get("transpose");
          v != nullptr && !int_number(v, kMinTranspose, kMaxTranspose, m.transpose)) {
        note("pitch.transpose unusable: default kept");
      }
      if (const JsonValue* v = p->get("field_half_width")) {
        double w = 0.0;
        if (finite_number(v, w) && w > 0.0) {
          m.field_half_width = w;
        } else {
          note("pitch.field_half_width unusable (> 0): default kept");
        }
      }
      // B7.11: W fits the line (absent in setups saved before: false, W as saved).
      if (const JsonValue* v = p->get("field_fit")) {
        if (v->kind == JsonValue::Kind::Bool) {
          m.field_fit = v->boolean;
        } else {
          note("pitch.field_fit unusable (true or false): false kept");
        }
      }
    }
    out.pitch = sanitized(m);
  }

  // B2.3: note length and velocity. Versions 1–4 have none: the defaults (NoteShape{}).
  if (const JsonValue* p = root.get("notes")) {
    NoteShape n = out.notes;
    if (p->kind != JsonValue::Kind::Object) {
      note("notes unusable: default length and velocity kept");
    } else {
      if (const JsonValue* v = p->get("length")) {
        if (v->kind != JsonValue::Kind::String || !length_mode_from_name(v->text, n.length)) {
          note("notes.length unusable (fixed, next_hit or air_time): default kept");
        }
      }
      auto real_in = [&](const char* key, double lo, double hi, double& field) {
        if (const JsonValue* v = p->get(key)) {
          double d = 0.0;
          if (finite_number(v, d) && d >= lo && d <= hi) {
            field = d;
          } else {
            note(std::string("notes.") + key + " unusable: default kept");
          }
        }
      };
      real_in("length_ms", kMinLengthMs, kMaxLengthMs, n.length_ms);
      real_in("air_percent", kMinAirPercent, kMaxAirPercent, n.air_percent);
      real_in("velocity_curve", kMinVelocityCurve, kMaxVelocityCurve, n.velocity_curve);
      if (const JsonValue* v = p->get("velocity_min");
          v != nullptr && !int_number(v, kMinVelocityParam, 127, n.velocity_min)) {
        note("notes.velocity_min unusable (1 to 127): default kept");
      }
      if (const JsonValue* v = p->get("velocity_max");
          v != nullptr && !int_number(v, kMinVelocityParam, 127, n.velocity_max)) {
        note("notes.velocity_max unusable (1 to 127): default kept");
      }
    }
    out.notes = sanitized(n);
  }

  // B2.6: Tempo lock and quantize. Versions 1–5 have none: the defaults (both off).
  if (const JsonValue* p = root.get("tempo")) {
    TempoSettings t = out.tempo;
    if (p->kind != JsonValue::Kind::Object) {
      note("tempo unusable: default tempo settings kept");
    } else {
      if (const JsonValue* v = p->get("lock")) {
        if (v->kind == JsonValue::Kind::Bool) {
          t.lock = v->boolean;
        } else {
          note("tempo.lock unusable: default kept");
        }
      }
      if (const JsonValue* v = p->get("fall_beats")) {
        double d = 0.0;
        if (finite_number(v, d) && fall_index(d) >= 0) {
          t.fall_beats = d;
        } else {
          note("tempo.fall_beats unusable (0.25, 0.5, 1, 2 or 4): default kept");
        }
      }
      if (const JsonValue* v = p->get("bpm")) {
        double d = 0.0;
        if (finite_number(v, d) && d >= kMinTempoBpm && d <= kMaxTempoBpm) {
          t.bpm = d;
        } else {
          note("tempo.bpm unusable (20 to 300): default kept");
        }
      }
      if (const JsonValue* v = p->get("quantize")) {
        if (v->kind != JsonValue::Kind::String || !grid_from_name(v->text, t.quantize)) {
          note("tempo.quantize unusable: default kept");
        }
      }
      if (const JsonValue* v = p->get("swing")) {
        double d = 0.0;
        if (finite_number(v, d) && d >= kMinSwingPercent && d <= kMaxSwingPercent) {
          t.swing = d;
        } else {
          note("tempo.swing unusable (50 to 75): default kept");
        }
      }
    }
    out.tempo = sanitized(t);
  }

  // B5.7: how the editor shows the setup. Versions 1–6 have none: the trace on, the base
  // size.
  if (const JsonValue* p = root.get("preset")) {
    PresetTag tag;
    bool ok = p->kind == JsonValue::Kind::Object;
    if (ok) {
      const JsonValue* name = p->get("name");
      ok = name != nullptr && name->kind == JsonValue::Kind::String;
      if (ok) {
        tag.name = name->text;
      }
      if (const JsonValue* about = p->get("about");
          about != nullptr && about->kind == JsonValue::Kind::String) {
        tag.about = about->text;
      }
      if (const JsonValue* order = p->get("order")) {
        int_number(order, 0, 1000000, tag.order);
      }
      if (const JsonValue* sum = p->get("sum");
          sum != nullptr && sum->kind == JsonValue::Kind::String && sum->text.size() == 16) {
        tag.sum = std::strtoull(sum->text.c_str(), nullptr, 16);
      }
    }
    if (ok) {
      out.preset = std::move(tag);
    } else {
      note("preset unusable: no name kept");
    }
  }

  if (const JsonValue* p = root.get("view")) {
    ViewPrefs vp = out.view;
    if (p->kind != JsonValue::Kind::Object) {
      note("view unusable: default view kept");
    } else {
      if (const JsonValue* v = p->get("orbit_trace")) {
        if (v->kind == JsonValue::Kind::Bool) {
          vp.orbit_trace = v->boolean;
        } else {
          note("view.orbit_trace unusable: default kept");
        }
      }
      if (const JsonValue* v = p->get("scale")) {
        double d = 0.0;
        if (finite_number(v, d) && d >= kMinViewScale && d <= kMaxViewScale) {
          vp.scale = d;
        } else {
          note("view.scale unusable (0.75 to 2): default kept");
        }
      }
    }
    out.view = vp;
  }

  if (const JsonValue* curve = root.get("curve")) {
    const JsonValue* family = curve->get("family");
    const JsonValue* segs = curve->get("segments");
    bool ok = family != nullptr && family->kind == JsonValue::Kind::String &&
              family->text == "piecewise-bezier" && segs != nullptr &&
              segs->kind == JsonValue::Kind::Array && !segs->items.empty();
    std::vector<bounce::core::curve::CompiledBezierSegment> loaded;
    if (ok) {
      for (const auto& sv : segs->items) {
        const JsonValue* kind = sv.get("kind");
        const JsonValue* controls = sv.get("controls");
        // The live editor shapes quadratic segments only (shared junctions, control 2).
        if (kind == nullptr || kind->kind != JsonValue::Kind::String || kind->text != "quadratic" ||
            controls == nullptr || controls->kind != JsonValue::Kind::Array ||
            controls->items.size() != 3) {
          ok = false;
          break;
        }
        bounce::core::curve::CompiledBezierSegment seg{};
        seg.kind = bounce::core::curve::BezierKind::Quadratic;
        for (std::size_t c = 0; c < 3 && ok; ++c) {
          ok = finite_vec2(&controls->items[c], seg.control[c]);
        }
        if (!ok) {
          break;
        }
        loaded.push_back(seg);
      }
    }
    if (ok) {
      out.curve.segments = std::move(loaded);
    } else {
      note("curve unusable (needs quadratic piecewise-bezier segments): default line kept");
    }
  }

  // One ball of "balls" or "spare_singles"; false when unusable.
  const auto read_ball = [](const JsonValue& bv, LiveBallSpec& ball) {
    if (!finite_number(bv.get("x"), ball.init.x0) || !finite_number(bv.get("y"), ball.init.y0)) {
      return false;
    }
    if (const JsonValue* id = bv.get("ball_id")) {
      int_number(id, 0, std::numeric_limits<int>::max(), ball.ball_id);
    }
    if (const JsonValue* v = bv.get("vx"); v != nullptr && !finite_number(v, ball.init.vx)) {
      return false;
    }
    if (const JsonValue* v = bv.get("vy"); v != nullptr && !finite_number(v, ball.init.vy)) {
      return false;
    }
    if (const JsonValue* v = bv.get("restitution")) {
      double r = 1.0;
      if (!finite_number(v, r)) {
        return false;
      }
      ball.restitution = std::clamp(r, 0.0, 1.0);
    }
    if (const JsonValue* v = bv.get("single"); v != nullptr && v->kind == JsonValue::Kind::Bool) {
      ball.single = v->boolean; // B7.9
    }
    return true;
  };

  bool balls_loaded = false;
  if (const JsonValue* balls = root.get("balls")) {
    bool ok = balls->kind == JsonValue::Kind::Array && !balls->items.empty();
    std::vector<LiveBallSpec> loaded;
    if (ok) {
      for (std::size_t i = 0; i < balls->items.size(); ++i) {
        LiveBallSpec ball{};
        ball.ball_id = static_cast<int>(i);
        if (!read_ball(balls->items[i], ball)) {
          ok = false;
          break;
        }
        loaded.push_back(ball);
      }
    }
    if (ok && static_cast<int>(loaded.size()) > kMaxLiveBalls) {
      note("more than " + std::to_string(kMaxLiveBalls) + " balls: the first " +
           std::to_string(kMaxLiveBalls) + " kept");
      loaded.resize(static_cast<std::size_t>(kMaxLiveBalls));
    }
    if (ok) {
      out.balls = std::move(loaded);
      balls_loaded = true;
    } else {
      note("balls unusable: placed on the ball line instead");
    }
  }

  if (balls_loaded) {
    auto& balls = out.balls;
    const int n = static_cast<int>(balls.size());
    if (report.version < 9) {
      // B7.9: no flag before version 9. The line's balls when each lies where the line puts
      // it (n of them), at rest; else every ball was placed by hand (Mirrored run, Figures).
      bool on_line = true;
      for (int i = 0; i < n && on_line; ++i) {
        const auto& b = balls[static_cast<std::size_t>(i)].init;
        const auto at = line_ball(out, i, n).init;
        on_line = b.vx == 0.0 && b.vy == 0.0 && std::abs(b.x0 - at.x0) <= 1e-9 &&
                  std::abs(b.y0 - at.y0) <= 1e-9;
      }
      for (auto& b : balls) {
        b.single = !on_line;
      }
    }
    // The line's balls first, then the single balls, each in the order saved.
    std::stable_partition(balls.begin(), balls.end(),
                          [](const LiveBallSpec& b) { return !b.single; });
    // The editor keeps the balls as saved (until the line or the count changes).
    out.line_count = n - single_count(out);
    if (const JsonValue* spare = root.get("spare_singles");
        spare != nullptr && spare->kind == JsonValue::Kind::Array && !spare->items.empty()) {
      bool ok = out.line_count == 0;
      for (std::size_t i = 0; ok && i < spare->items.size(); ++i) {
        LiveBallSpec ball{};
        ok = read_ball(spare->items[i], ball);
        ball.single = true;
        out.spare_singles.push_back(ball);
      }
      const int room = kMaxLiveBalls - n;
      if (!ok) {
        out.spare_singles.clear();
        note("spare_singles unusable: dropped");
      } else if (static_cast<int>(out.spare_singles.size()) > room) {
        out.spare_singles.resize(static_cast<std::size_t>(room));
        note("more than " + std::to_string(kMaxLiveBalls) + " balls: the first " +
             std::to_string(kMaxLiveBalls) + " kept");
      }
    }
  } else {
    regenerate_line_balls(out);
  }
  for (auto& b : out.spare_singles) {
    b.init.g = out.gravity;
  }
  for (auto& b : out.balls) {
    b.init.g = out.gravity;
  }
  sync_shared_controls(out);
  recompute_domain(out); // domain_min / domain_max in the text are informative only
  fit_zones(out);        // B7.11: W as the line reaches (the saved W already is)
  setup = std::move(out);
  return true;
}

bool parse_state_blob(const void* data, int size_in_bytes, LiveSetup& setup,
                      SetupLoadReport& report) {
  if (data == nullptr || size_in_bytes <= 0) {
    report = {};
    report.error = "empty state";
    return false;
  }
  return parse_setup_json(
      std::string_view(static_cast<const char*>(data), static_cast<std::size_t>(size_in_bytes)),
      setup, report);
}

bool load_setup_json(const std::string& path, LiveSetup& setup, std::string& error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    error = "failed to open " + path;
    return false;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  SetupLoadReport report;
  if (!parse_setup_json(ss.str(), setup, report)) {
    error = report.error;
    return false;
  }
  return true;
}


void LivePlayback::reset(const LiveSetup& setup) {
  setup_ = setup;
  setup_.balls.reserve(static_cast<std::size_t>(kMaxLiveBalls)); // restart_with never grows it
  setup_.spare_singles.reserve(static_cast<std::size_t>(kMaxLiveBalls)); // B7.9: nor this
  sync_shared_controls(setup_);
  recompute_domain(setup_);
  for (auto& b : setup_.balls) {
    b.init.g = setup_.gravity;
  }
  pitch_map_ = sanitized(setup_.pitch); // B2.2: the audio thread plays it as it is
  note_shape_ = sanitized(setup_.notes); // B2.3
  lock_ref_ = tempo_lock_reference(setup_); // B2.6
  restart();
}

void LivePlayback::restart() {
  ball_count_ = std::min(static_cast<int>(setup_.balls.size()), kMaxLiveBalls);
  for (int i = 0; i < ball_count_; ++i) {
    auto& rt = balls_[static_cast<std::size_t>(i)];
    const auto& src = setup_.balls[static_cast<std::size_t>(i)];
    rt.active = {};
    rt.active.ball_id = src.ball_id;
    rt.active.init = src.init;
    rt.active.init.g = setup_.gravity;
    rt.active.restitution = src.restitution;
    rt.active.x_min = src.init.x0;
    rt.active.abs_time = 0.0;
    rt.active.settled = false;
    rt.active.depart_segment = -1;
    rt.active.depart_s = 0.0;
    rt.settle_pos = {};
    rt.flight_only = false;
    rt.step_valid = false;
    rt.step = {};
    rt.ahead_valid = false;
    rt.stop_kind = StopKind::None;
    rt.stop_vals = {};
  }
  sim_time_ = 0.0;
  event_count_ = 0;
  presolve_hits_ = 0;
  inline_solves_ = 0;
  gravity_now_ = setup_.gravity;
  presolve_g_ = gravity_now_;
  ready_ = ball_count_ > 0 && !setup_.curve.segments.empty();
  next_valid_ = false;
  last_event_ = {};
  clear_diag_events();
}

void LivePlayback::restart_with(double gravity, int ball_total) {
  const int n = clamp_line_count(ball_total);
  const bool same_balls = n == static_cast<int>(setup_.balls.size());
  if (same_balls && gravity == setup_.gravity && at_start() && gravity_now_ == gravity) {
    return; // nothing to change: keep the contacts already solved
  }
  setup_.gravity = gravity;
  if (!same_balls) {
    // place_balls()'s arithmetic, within the capacity reserved by reset(): no allocation.
    // B7.9: every single ball, in play first, then those out of play.
    int singles = 0;
    for (const auto& b : setup_.balls) {
      if (b.single && singles < kMaxLiveBalls) {
        scratch_[static_cast<std::size_t>(singles++)] = b;
      }
    }
    for (const auto& b : setup_.spare_singles) {
      if (singles < kMaxLiveBalls) {
        scratch_[static_cast<std::size_t>(singles++)] = b;
      }
    }
    const int k = std::min(singles, n);
    const int line = n - k;
    setup_.line_count = line;
    setup_.balls.resize(static_cast<std::size_t>(n));
    fill_lines(setup_);
    for (int j = 0; j < k; ++j) {
      auto& b = setup_.balls[static_cast<std::size_t>(line + j)];
      b = scratch_[static_cast<std::size_t>(j)];
      b.ball_id = line + j;
      b.single = true;
    }
    setup_.spare_singles.resize(static_cast<std::size_t>(singles - k));
    for (int j = k; j < singles; ++j) {
      setup_.spare_singles[static_cast<std::size_t>(j - k)] = scratch_[static_cast<std::size_t>(j)];
    }
  }
  for (auto& b : setup_.balls) {
    b.init.g = setup_.gravity;
  }
  restart();
}

void LivePlayback::prime() {
  if (!ready_) {
    return;
  }
  for (int i = 0; i < ball_count_; ++i) {
    const auto& rt = balls_[static_cast<std::size_t>(i)];
    if (!rt.active.settled && !rt.flight_only && !rt.step_valid) {
      solve_step(i);
    }
  }
}

void LivePlayback::seek(double t_abs) {
  if (!ready_) {
    return;
  }
  if (t_abs < sim_time_ - 1e-15) {
    restart();
  }
  advance_to(t_abs);
}

// Next contact from `ball`'s state. A pure function of the state's init, x_min,
// depart_segment and depart_s (and of the program's curve, domain and search), which is
// what lets presolve() solve it ahead (B1.5).
bool LivePlayback::compute_step(const bounce::core::engine::ActiveBall& ball,
                                bounce::core::engine::BallCollisionStep& out) const {
  if (ball.init.vx == 0.0) {
    // Frozen VCA early-outs on vx==0; use closed-form vertical drop instead.
    out = step_vertical_drop_bezier(setup_.curve, ball.init);
  } else {
    const double x_bound = ball.init.vx > 0.0 ? setup_.domain_max : setup_.domain_min;
    const CollisionSearchFn search =
        search_ != nullptr ? search_ : &bounce::plugin::rt::step_ball_next_collision_bezier;
    out = search(setup_.curve, ball.init, ball.x_min, x_bound, ball.depart_segment,
                 ball.depart_s);
  }
  return out.found;
}

namespace {
bool same_bits(double a, double b) {
  return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
// True when compute_step() would get the same inputs from `a` as from `b`.
bool same_search_inputs(const bounce::core::engine::ActiveBall& a,
                        const bounce::core::engine::ActiveBall& b) {
  return same_bits(a.init.x0, b.init.x0) && same_bits(a.init.y0, b.init.y0) &&
         same_bits(a.init.vx, b.init.vx) && same_bits(a.init.vy, b.init.vy) &&
         same_bits(a.init.g, b.init.g) && same_bits(a.x_min, b.x_min) &&
         a.depart_segment == b.depart_segment && same_bits(a.depart_s, b.depart_s);
}
} // namespace

// Next contact for ball i from its current state. A ball's state changes only when it
// is the chosen ball in advance_to(), so the result stays valid until then.
void LivePlayback::solve_step(int ball_index) {
  auto& rt = balls_[static_cast<std::size_t>(ball_index)];
  auto& ball = rt.active;
  bounce::core::engine::BallCollisionStep step{};
  bool found = false;
  if (rt.ahead_valid && !rt.ahead_state.settled && same_search_inputs(rt.ahead_state, ball)) {
    step = rt.ahead_step; // solved ahead for exactly this state (B1.5)
    found = rt.ahead_found;
    ++presolve_hits_;
  } else {
    found = compute_step(ball, step);
    ++inline_solves_;
  }
  rt.ahead_valid = false;
  if (!found) {
    // No further contact inside the curve domain (often: elastic exit). Do NOT park at
    // the last contact — that freezes the ball on the curve (bug001 "stick"). Keep
    // ballistic flight via pose(); skip future collision queries.
    rt.stop_kind = StopKind::FlightOnly;
    rt.stop_vals = {ball.init.vx, ball.init.vy, ball.init.x0, ball.init.y0};
    rt.flight_only = true;
    rt.step_valid = false;
    return;
  }
  rt.step = step;
  rt.step_valid = true;
}

// The state advance_to() gives a ball at contact `step`, reached at `t_abs`.
LivePlayback::Transition LivePlayback::transition(
    const bounce::core::engine::ActiveBall& ball,
    const bounce::core::engine::BallCollisionStep& step, double t_abs) const {
  Transition out{};
  out.next = ball;
  auto& next = out.next;
  const double vy_contact = ball.init.vy - ball.init.g * step.t;
  if (!step.accepted) {
    next.init.x0 = step.x;
    next.init.y0 = step.y;
    next.init.vy = vy_contact;
    next.x_min = next_x_min(step.x, ball.init.vx);
    return out;
  }
  const auto& segment = setup_.curve.segments[static_cast<std::size_t>(step.segment_index)];
  out.reflected = reflect_bezier(segment, step.segment_s, ball.init.vx, vy_contact, ball.restitution);
  if (bounce::core::engine::should_settle_after_bounce(ball.restitution,
                                                      out.reflected.normal_speed_out)) {
    out.settles = true;
    next.settled = true;
    return out;
  }
  next.init.x0 = step.x;
  next.init.y0 = step.y;
  next.init.vx = out.reflected.vx;
  next.init.vy = out.reflected.vy;
  next.abs_time = t_abs;
  next.x_min = next_x_min(step.x, next.init.vx);
  next.depart_segment = step.segment_index;
  next.depart_s = step.segment_s;
  // B1.3: a gravity change reaches a ball here, as it leaves a contact, so its
  // picture never jumps. Unchanged gravity: the same value, bit for bit.
  next.init.g = gravity_now_;
  return out;
}

int LivePlayback::presolve(int max_solves) {
  if (!ready_ || !cache_steps_) {
    return 0;
  }
  if (!same_bits(gravity_now_, presolve_g_)) {
    // Gravity is moving (a host automating it): what is solved now would most likely be
    // stale by its contact. Wait for a call that finds it unchanged.
    presolve_g_ = gravity_now_;
    return 0;
  }
  int done = 0;
  while (done < max_solves) {
    int pick = -1;
    double pick_t = 0.0;
    for (int i = 0; i < ball_count_; ++i) {
      const auto& rt = balls_[static_cast<std::size_t>(i)];
      if (rt.active.settled || rt.flight_only || !rt.step_valid) {
        continue;
      }
      if (rt.ahead_valid && same_bits(rt.ahead_g, gravity_now_)) {
        continue; // solved ahead, and gravity has not changed since
      }
      const double t = rt.active.abs_time + rt.step.t;
      if (pick < 0 || t < pick_t) {
        pick = i;
        pick_t = t;
      }
    }
    if (pick < 0) {
      break;
    }
    auto& rt = balls_[static_cast<std::size_t>(pick)];
    const Transition tr = transition(rt.active, rt.step, pick_t);
    rt.ahead_state = tr.next;
    rt.ahead_g = gravity_now_;
    rt.ahead_found = false;
    rt.ahead_step = {};
    if (!tr.settles) {
      rt.ahead_found = compute_step(tr.next, rt.ahead_step);
    }
    rt.ahead_valid = true;
    ++done;
  }
  return done;
}

void LivePlayback::diag_next_hits(std::span<double> out) const {
  const int n = std::min(diag_count_, static_cast<int>(out.size()));
  // Walking back from the last event: per ball, the next hit after the one being looked at.
  std::array<double, kMaxLiveBalls> next{};
  for (int b = 0; b < ball_count_; ++b) {
    const auto& rt = balls_[static_cast<std::size_t>(b)];
    const bool known = !rt.active.settled && !rt.flight_only && rt.step_valid &&
                       rt.step.found && rt.step.accepted;
    next[static_cast<std::size_t>(b)] = known ? rt.active.abs_time + rt.step.t : kNoNextHit;
  }
  for (int i = diag_count_ - 1; i >= 0; --i) {
    const auto& ev = diag_events_[static_cast<std::size_t>(i)];
    int b = 0;
    while (b < ball_count_ && balls_[static_cast<std::size_t>(b)].active.ball_id != ev.ball_id) {
      ++b;
    }
    if (b == ball_count_) {
      if (i < n) {
        out[static_cast<std::size_t>(i)] = kNoNextHit;
      }
      continue;
    }
    if (i < n) {
      out[static_cast<std::size_t>(i)] = next[static_cast<std::size_t>(b)];
    }
    next[static_cast<std::size_t>(b)] = ev.t;
  }
}

int LivePlayback::advance_to(double t_abs) {
  if (!ready_) {
    return 0;
  }
  if (t_abs < sim_time_ - 1e-15) {
    restart();
  }

  int applied = 0;
  // Bound work per UI/audio tick: live next-event, never a bulk precompute tape.
  for (int step_i = 0; step_i < kMaxStepsPerAdvance; ++step_i) {
    int chosen = -1;
    bounce::core::engine::BallCollisionStep chosen_step{};
    double chosen_t_abs = 0.0;
    bool have_candidate = false;

    for (int i = 0; i < ball_count_; ++i) {
      auto& rt = balls_[static_cast<std::size_t>(i)];
      auto& ball = rt.active;
      if (ball.settled || rt.flight_only) {
        continue;
      }
      if (!rt.step_valid || !cache_steps_) {
        solve_step(i);
        if (rt.flight_only) {
          continue;
        }
      }
      const auto& step = rt.step;
      const double t_cand = ball.abs_time + step.t;
      if (!have_candidate ||
          time_less_bezier(t_cand, ball.ball_id, step.segment_index, chosen_t_abs,
                           balls_[static_cast<std::size_t>(chosen)].active.ball_id,
                           chosen_step.segment_index)) {
        chosen = i;
        chosen_step = step;
        chosen_t_abs = t_cand;
        have_candidate = true;
      }
    }

    if (!have_candidate || chosen < 0) {
      break;
    }
    // Horizon: do not apply contacts beyond the caller's clock.
    if (chosen_t_abs > t_abs + 1e-15) {
      next_valid_ = true;
      next_ball_index_ = chosen;
      next_step_ = chosen_step;
      next_event_.t = chosen_t_abs;
      break;
    }

    auto& rt = balls_[static_cast<std::size_t>(chosen)];
    auto& ball = rt.active;
    rt.step_valid = false; // the chosen ball's state changes below
    const Transition tr = transition(ball, chosen_step, chosen_t_abs);

    if (!chosen_step.accepted) {
      ball = tr.next;
      continue;
    }

    const auto& segment =
        setup_.curve.segments[static_cast<std::size_t>(chosen_step.segment_index)];
    const auto n = bounce::core::curve::normal(segment, chosen_step.segment_s);
    const auto& reflected = tr.reflected;

    bounce::core::events::CollisionEvent event{};
    event.t = chosen_t_abs;
    event.ball_id = ball.ball_id;
    event.s = chosen_step.x;
    event.impact_speed = chosen_step.impact_speed;
    event.normal_x = n.nx;
    event.normal_y = n.ny;
    event.vx = reflected.vx;
    event.seq = event_count_;
    event.schema_version = 1;

    if (tr.settles) {
      ball.settled = true;
      rt.settle_pos = {chosen_step.x, chosen_step.y};
      rt.stop_kind = StopKind::PhysicalSettle;
      rt.stop_vals = {ball.restitution, reflected.normal_speed_out, 0.0, 0.0};
    } else {
      ball = tr.next;
    }

    last_event_ = event;
    if (diag_count_ < kMaxStepsPerAdvance) {
      // B5.4: the normal turned towards the side the ball leaves on (display only).
      const double out = n.nx * reflected.vx + n.ny * reflected.vy;
      const double side = out < 0.0 ? -1.0 : 1.0;
      diag_points_[static_cast<std::size_t>(diag_count_)] = {chosen_step.x, chosen_step.y,
                                                             n.nx * side, n.ny * side};
      diag_events_[static_cast<std::size_t>(diag_count_++)] = event;
    } else {
      ++diag_dropped_;
    }
    ++event_count_;
    ++applied;
    next_valid_ = false;
  }

  sim_time_ = t_abs;
  return applied;
}

bool LivePlayback::peek_next_event_time(double& t_out) const {
  if (!ready_ || !next_valid_) {
    return false;
  }
  t_out = next_event_.t;
  return true;
}

LiveBallPose LivePlayback::pose(int ball_index, double t_abs) const {
  LiveBallPose out{};
  if (ball_index < 0 || ball_index >= ball_count_) {
    return out;
  }
  const auto& rt = balls_[static_cast<std::size_t>(ball_index)];
  if (rt.active.settled) {
    out.settled = true;
    out.pos = rt.settle_pos;
    return out;
  }
  const double dt = t_abs - rt.active.abs_time;
  const auto p = bounce::core::engine::position_at_time(rt.active.init, dt);
  out.pos = {p.x, p.y};
  return out;
}

LiveBallDebug LivePlayback::debug_ball(int ball_index) const {
  LiveBallDebug out{};
  if (ball_index < 0 || ball_index >= ball_count_) {
    return out;
  }
  const auto& rt = balls_[static_cast<std::size_t>(ball_index)];
  out.ball_id = rt.active.ball_id;
  out.init = rt.active.init;
  out.restitution = rt.active.restitution;
  out.abs_time = rt.active.abs_time;
  out.x_min = rt.active.x_min;
  out.settled = rt.active.settled;
  out.flight_only = rt.flight_only;
  out.settle_pos = rt.settle_pos;
  out.depart_segment = rt.active.depart_segment;
  out.depart_s = rt.active.depart_s;
  // Same text the C-004 live path wrote when the ball stopped (bug001 diag format).
  if (rt.stop_kind == StopKind::FlightOnly) {
    char reason[192];
    std::snprintf(reason, sizeof(reason),
                  "flight_only_no_contact vx=%.17g vy=%.17g x0=%.17g y0=%.17g path=%s",
                  rt.stop_vals[0], rt.stop_vals[1], rt.stop_vals[2], rt.stop_vals[3],
                  rt.stop_vals[0] == 0.0 ? "vertical_drop" : "vca_bezier");
    out.settle_reason = reason;
  } else if (rt.stop_kind == StopKind::PhysicalSettle) {
    char reason[128];
    std::snprintf(reason, sizeof(reason), "physical_settle e=%.17g n_out=%.17g",
                  rt.stop_vals[0], rt.stop_vals[1]);
    out.settle_reason = reason;
  }
  return out;
}

} // namespace bounce::plugin
