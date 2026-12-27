// SPDX-License-Identifier: GPL-3.0-only
#include "live_playback.hpp"

#include "curve_roll.hpp"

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

double line_height_below(const LiveSetup& setup, double x, double top) {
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
    const double x0 = seg.control[0].x - x;
    const double x1 = seg.control[1].x - x;
    const double x2 = seg.control[2].x - x;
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
        consider(seg, 0.0); // the segment lies upright at x: its ends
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
  return best;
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
  const double best = line_height_below(setup, kFixedCenterX, top);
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

double BallLine::nearest_t(bounce::core::curve::Vec2 p) const {
  const double dx = p1.x - p0.x;
  const double dy = p1.y - p0.y;
  const double len2 = dx * dx + dy * dy;
  if (!(len2 > 0.0)) {
    return 0.5;
  }
  const double t = ((p.x - p0.x) * dx + (p.y - p0.y) * dy) / len2;
  return std::isfinite(t) ? std::clamp(t, 0.0, 1.0) : 0.5;
}

namespace {
// Slot i of the line's, at its own spot `own` (line_t) or, with none, arranged.
LiveBallSpec placed_ball(const BallLine& line, int i, int id, double gravity,
                         double own = kArrangedOnLine) {
  const double t = own >= 0.0 ? std::min(own, 1.0) : BallLine::arranged_t(i, line.count);
  LiveBallSpec ball{};
  ball.ball_id = id;
  const auto p = line.at(t);
  ball.init.x0 = p.x;
  ball.init.y0 = p.y;
  ball.init.g = gravity;
  return ball;
}

// Also runs on the audio thread. Fill the reserved slots in two passes without allocation.
void fill_lines(LiveSetup& s) {
  int id = 0;
  auto fill = [&](BallLine line) {
    for (int i = 0; i < line.count; ++i) {
      auto& slot = s.balls[static_cast<std::size_t>(id)];
      const auto motion = slot.single ? BallMotion{} : slot.motion;
      slot = placed_ball(line, i, id, s.gravity, motion.line_t);
      slot.motion = motion;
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
using LineMotion = std::array<BallMotion, kMaxLiveBalls>;

// B7.9: the balls in play: `line` of the ball line's, then the first `k` of `singles` (ids
// renumbered on from the line's). The same arithmetic as LivePlayback::restart_with. With
// `motion`, the line's slots take it (slot j of the extra lines first, then the primary's:
// line_motion()) before they are placed, so each sits at its own spot.
void build_balls(LiveSetup& setup, int line, const LiveBallSpec* singles, int k,
                 const LineMotion* motion = nullptr) {
  setup.line_count = line;
  setup.balls.reserve(static_cast<std::size_t>(line + k));
  setup.balls.resize(static_cast<std::size_t>(line));
  if (motion != nullptr) {
    const int primary = setup.ballLine(0).count;
    for (int j = 0; j < line; ++j) {
      auto& slot = setup.balls[static_cast<std::size_t>((j + primary) % line)];
      slot.single = false;
      slot.motion = (*motion)[static_cast<std::size_t>(j)];
    }
  }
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

// Extra lines have priority when the host lowers Balls. In this order the
// surviving slots are always a prefix, even as the primary line changes size.

LineMotion line_motion(const LiveSetup& s) {
  LineMotion result{};
  const int primary = s.ballLine(0).count;
  const int n = std::min({s.line_count, static_cast<int>(s.balls.size()), kMaxLiveBalls});
  for (int j = 0; j < n; ++j) {
    const auto& b = s.balls[static_cast<std::size_t>((j + primary) % n)];
    if (!b.single) result[static_cast<std::size_t>(j)] = b.motion;
  }
  return result;
}

void place_count(LiveSetup& s, int n, const std::vector<LiveBallSpec>& singles,
                 const LineMotion& motion) {
  const int k = std::min(static_cast<int>(singles.size()), n);
  build_balls(s, n - k, singles.data(), k, &motion);
  s.spare_singles.assign(singles.begin() + k, singles.end());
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
  place_count(setup, n, all_singles(setup), line_motion(setup));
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
  follow_line(setup); // the balls on the line move with it
}

void follow_line(LiveSetup& setup) {
  const auto follow = [&](LiveBallSpec& b) {
    if (!b.on_curve) {
      return;
    }
    const auto at = nearest_curve_point(setup.curve, {b.init.x0, b.init.y0});
    if (!at.found) {
      b.on_curve = false; // no line left to roll on
      return;
    }
    if (at.distance <= 1e-12) {
      return; // still on it: kept bit for bit
    }
    b.init.x0 = at.at.x;
    b.init.y0 = at.at.y;
    const auto v = along_tangent({b.init.vx, b.init.vy}, at.tangent);
    b.init.vx = v.x;
    b.init.vy = v.y;
  };
  for (auto& b : setup.balls) {
    follow(b);
  }
  for (auto& b : setup.spare_singles) {
    follow(b);
  }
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
    // The zones set by hand, [zone, semitones above the sounding Root]; absent: none.
    bool any = false;
    for (int z = 0; z < kMaxZones; ++z) {
      const auto off = m.zone_notes[static_cast<std::size_t>(z)];
      if (off != kZoneNoteAuto) {
        out << (any ? ", " : ", \"zone_notes\": [") << "[" << z << ", " << off << "]";
        any = true;
      }
    }
    if (any) {
      out << "]";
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
  auto write_motion = [&](const BallMotion& motion) {
    if (motion.shift_beats != 0.0) {
      out << ", \"shift_beats\": " << fmt_num(motion.shift_beats);
    }
    if (motion.gravity > 0.0) {
      out << ", \"gravity\": " << fmt_num(motion.gravity);
    }
    if (motion.velocity_max != kDefaultVelocityMax) {
      out << ", \"velocity_max\": " << motion.velocity_max;
    }
    if (motion.line_t >= 0.0) {
      out << ", \"line_t\": " << fmt_num(motion.line_t);
    }
  };
  out << "  \"balls\": [\n";
  for (std::size_t i = 0; i < setup.balls.size(); ++i) {
    const auto& b = setup.balls[i];
    out << "    {\"ball_id\": " << b.ball_id << ", \"x\": " << fmt_num(b.init.x0)
        << ", \"y\": " << fmt_num(b.init.y0) << ", \"vx\": " << fmt_num(b.init.vx)
        << ", \"vy\": " << fmt_num(b.init.vy) << ", \"restitution\": " << fmt_num(b.restitution)
        << (b.single ? ", \"single\": true" : "")
        << (b.single && b.on_curve ? ", \"on_curve\": true" : "");
    write_motion(b.motion);
    out << "}";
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
          << ", \"restitution\": " << fmt_num(b.restitution)
          << (b.on_curve ? ", \"on_curve\": true" : "");
      write_motion(b.motion);
      out << "}" << (i + 1 < setup.spare_singles.size() ? "," : "") << "\n";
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
      // The zones set by hand (absent in setups saved before: none).
      if (const JsonValue* v = p->get("zone_notes")) {
        bool ok = v->kind == JsonValue::Kind::Array;
        ZoneNotes notes = kNoZoneNotes;
        for (std::size_t i = 0; ok && i < v->items.size(); ++i) {
          const JsonValue& pair = v->items[i];
          double z = 0.0, off = 0.0;
          ok = pair.kind == JsonValue::Kind::Array && pair.items.size() == 2 &&
               finite_number(&pair.items[0], z) && z == std::floor(z) && z >= 0.0 &&
               z < static_cast<double>(kMaxZones) && finite_number(&pair.items[1], off) &&
               off == std::floor(off) && off >= static_cast<double>(kMinZoneNoteOffset) &&
               off <= static_cast<double>(kMaxZoneNoteOffset);
          if (ok) {
            notes[static_cast<std::size_t>(z)] = static_cast<std::int16_t>(off);
          }
        }
        if (ok) {
          m.zone_notes = notes;
        } else {
          note("pitch.zone_notes unusable ([zone, semitones] pairs): none kept");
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
  const auto read_ball = [&](const JsonValue& bv, LiveBallSpec& ball) {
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
    if (const JsonValue* v = bv.get("on_curve"); v != nullptr && v->kind == JsonValue::Kind::Bool) {
      ball.on_curve = v->boolean; // a single ball's only (checked once the balls are read)
    }
    if (const auto* v = bv.get("shift_beats")) {
      double beats = 0.0;
      if (finite_number(v, beats) && std::abs(beats) <= kMaxShiftBeats) {
        ball.motion.shift_beats = beats;
      } else {
        note("invalid ball time shift, using zero");
      }
    }
    if (const auto* v = bv.get("gravity")) {
      double g = 0.0;
      if (finite_number(v, g) && g >= kMinBallGravity && g <= kMaxBallGravity) {
        ball.motion.gravity = g;
      } else {
        note("invalid ball gravity, following Motion");
      }
    }
    if (const auto* v = bv.get("velocity_max");
        v != nullptr && !int_number(v, kMinVelocityParam, 127, ball.motion.velocity_max)) {
      note("invalid ball velocity max (1 to 127), using 127");
    }
    if (const auto* v = bv.get("line_t")) {
      double t = 0.0;
      if (finite_number(v, t) && t >= 0.0 && t <= 1.0) {
        ball.motion.line_t = t;
      } else {
        note("invalid ball place on the line (0 to 1), arranged instead");
      }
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
    b.motion.line_t = kArrangedOnLine;
  }
  for (auto& b : out.balls) {
    b.init.g = out.gravity;
    if (b.single) {
      b.motion.line_t = kArrangedOnLine; // a spot on the line is a line ball's
    } else {
      b.on_curve = false; // a ball line's ball sits on its ball line
    }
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

// A vertical elastic bounce on a horizontal surface repeats forever. Check the
// actual reflection (an initially vertical drop onto a slope is not periodic).
// The supplied clock contains just this ball and is rewound on return.
static double vertical_period(bounce::live::LivePlayback& clock) {
  const auto initial = clock.state(0);
  if (initial.init.vx != 0.0 || initial.restitution != 1.0 || !(initial.init.g > 0.0)) {
    return 0.0;
  }
  clock.advance_to(0.0);
  double first = 0.0;
  if (!clock.peek_next_event_time(first)) {
    return 0.0;
  }
  clock.advance_to(first);
  const auto after = clock.state(0);
  const bool repeats = clock.event_count() == 1 && !after.settled &&
                       after.init.vx == 0.0 && after.init.vy > 0.0;
  clock.restart();
  return repeats ? 2.0 * after.init.vy / initial.init.g : 0.0;
}

double vertical_bounce_period(const LiveSetup& setup, int index, double global_gravity) {
  if (index < 0 || index >= static_cast<int>(setup.balls.size())) {
    return 0.0;
  }
  const auto& b = setup.balls[static_cast<std::size_t>(index)];
  bounce::live::LivePlayback clock;
  clock.reset({setup.curve, b.motion.gravity_for(global_gravity),
               {{b.ball_id, b.init, b.restitution}}});
  return vertical_period(clock);
}

void LivePlayback::launch() {
  individual_count_ = 0;
  total_ = recorded_ = dropped_ = 0;
  time_ = 0.0;
  velocity_caps_.fill(kDefaultVelocityMax);
  cap_count_ = 0;
  std::size_t shared = 0;
  for (std::size_t i = 0; i < std::min(setup_.balls.size(), launches_.size()); ++i) {
    const auto& b = setup_.balls[i];
    const bounce::live::LiveBallSpec spec{b.ball_id, b.init, b.restitution};
    if (b.ball_id >= 0 && b.ball_id < kMaxLiveBalls) {
      velocity_caps_[static_cast<std::size_t>(b.ball_id)] = b.motion.velocity_max;
      cap_count_ = std::max(cap_count_, b.ball_id + 1);
    }
    const bool rolling = b.single && b.on_curve;
    if (!b.motion.own_clock() && !rolling) {
      route_[i] = static_cast<int>(shared);
      launches_[shared++] = spec;
      continue;
    }
    auto& track = individual_[static_cast<std::size_t>(individual_count_++)];
    route_[i] = -individual_count_;
    track.gravity = b.motion.gravity;
    track.rolling = rolling;
    const double g = b.motion.gravity_for(setup_.gravity);
    auto start = spec;
    if (rolling) {
      start.init = roll_start(spec.init, g); // a hair above the line: it skims (curve_roll.hpp)
      track.zone = zone_of_x(spec.init.x0, zone_half_width_, zone_count_);
    }
    track.clock.restart_with(g, {&start, 1});
    track.offset = -b.motion.shift_beats / beats_per_second_;
    if (track.offset == 0.0) {
      continue;
    }
    const double period = vertical_period(track.clock);
    if (period > 0.0) {
      track.offset = std::fmod(track.offset, period);
      if (track.offset < 0.0) {
        track.offset += period;
      }
    }
    // A non-repeating flight can wait at its launch point. For an advance,
    // consume earlier contacts silently, keeping a downbeat hit for sample zero.
    if (track.offset > 0.0) {
      const double to = std::max(0.0, track.offset - 1e-12);
      // A rolling ball skims hundreds of times a second: more than one advance takes.
      while (track.clock.advance_to(to) == kMaxStepsPerAdvance) {
        track.clock.clear_diag_events();
      }
      track.clock.clear_diag_events();
      if (rolling) {
        track.zone = zone_of_x(track.clock.pose(0, to).pos.x, zone_half_width_, zone_count_);
      }
    }
  }
  physics_.restart_with(setup_.gravity, {launches_.data(), shared});
}

void LivePlayback::reset(const LiveSetup& setup) {
  setup_ = setup;
  singles_ = all_singles(setup_);
  line_motion_ = line_motion(setup_);
  setup_.balls.reserve(kMaxLiveBalls);
  setup_.spare_singles.reserve(singles_.size());
  sync_shared_controls(setup_);
  pitch_map_ = sanitized(setup_.pitch);
  set_zone_layout(pitch_map_);
  note_shape_ = sanitized(setup_.notes);
  set_roll_legato(note_shape_.length == LengthMode::NextHit);
  lock_ref_ = tempo_lock_reference(setup_);
  beats_per_second_ = beats_per_physics_second(setup.tempo.lock && lock_ref_.ok(),
                                               sanitized(setup.tempo).bpm);
  const auto custom = [](const LiveBallSpec& b) {
    return b.motion.own_clock() || (b.single && b.on_curve);
  };
  const auto count = std::count_if(setup.balls.begin(), setup.balls.end(), custom) +
                     std::count_if(setup.spare_singles.begin(), setup.spare_singles.end(), custom);
  individual_.resize(static_cast<std::size_t>(count));
  const bounce::live::LiveSetup empty{setup_.curve, setup_.gravity, {}};
  physics_.reset(empty);
  for (auto& track : individual_) {
    track.clock.reset(empty);
  }
  launch();
}

void LivePlayback::restart_with(double gravity, int ball_total, double beats_per_second) {
  const int n = clamp_line_count(ball_total);
  const bool same_balls = n == static_cast<int>(setup_.balls.size());
  const bool same_clock = individual_count_ == 0 || beats_per_second == beats_per_second_;
  beats_per_second_ = beats_per_second;
  if (same_balls && same_clock && gravity == setup_.gravity && at_start() && gravity_now() == gravity) {
    return; // nothing to change: keep the contacts already solved
  }
  setup_.gravity = gravity;
  if (!same_balls) {
    place_count(setup_, n, singles_, line_motion_);
  }
  launch();
}

void LivePlayback::restart() {
  if (individual_count_ == 0) {
    physics_.restart();
  } else {
    launch();
  }
}

void LivePlayback::set_gravity(double g) {
  physics_.set_gravity(g);
  for (int i = 0; i < individual_count_; ++i) {
    auto& track = individual_[static_cast<std::size_t>(i)];
    if (track.gravity == 0.0) {
      track.clock.set_gravity(g);
    }
  }
}

void LivePlayback::prime() {
  physics_.prime();
  for (int i = 0; i < individual_count_; ++i) {
    individual_[static_cast<std::size_t>(i)].clock.prime();
  }
}

int LivePlayback::presolve(int max_solves) {
  int done = physics_.presolve(max_solves);
  for (int i = 0; i < individual_count_ && done < max_solves; ++i) {
    done += individual_[static_cast<std::size_t>(i)].clock.presolve(max_solves - done);
  }
  return done;
}

LiveBallPose LivePlayback::pose(int index, double t) const {
  if (index < 0 || index >= ball_count()) {
    return {};
  }
  const int route = route_[static_cast<std::size_t>(index)];
  if (route >= 0) {
    return physics_.pose(route, t);
  }
  const auto& track = individual_[static_cast<std::size_t>(-route - 1)];
  return track.clock.pose(0, std::max(0.0, t + track.offset));
}

LiveMotion LivePlayback::motion(int index, double t) const {
  if (index < 0 || index >= ball_count()) {
    return {};
  }
  const int route = route_[static_cast<std::size_t>(index)];
  const auto* clock = &physics_;
  if (route < 0) {
    const auto& track = individual_[static_cast<std::size_t>(-route - 1)];
    clock = &track.clock;
    t += track.offset;
  }
  const auto state = clock->state(std::max(0, route));
  if (t < 0.0 || state.settled) {
    return {0.0, 0.0, state.init.g, t < 0.0};
  }
  return {state.init.vx, state.init.vy - state.init.g * (t - state.abs_time), state.init.g};
}

bounce::live::LiveBallDebug LivePlayback::debug_ball(int index) const {
  if (index < 0 || index >= ball_count()) {
    return {};
  }
  const int route = route_[static_cast<std::size_t>(index)];
  if (route >= 0) {
    return physics_.debug_ball(route);
  }
  const auto& track = individual_[static_cast<std::size_t>(-route - 1)];
  auto state = track.clock.debug_ball(0);
  state.abs_time -= track.offset;
  return state;
}

int LivePlayback::advance_to(double t) {
  if (!individual_count_) {
    return physics_.advance_to(t);
  }
  if (t < time_ - 1e-15) {
    restart();
  }
  time_ = t;
  const int begin = recorded_;
  // Merge into transport time before the beat grid, next-hit lengths, or display see
  // a contact. Use the same tie break as the engine, with no audio-thread allocation.
  // A ball on the line (`rolling`) skims hundreds of times a second: its clock is advanced
  // until it gets there, and only a skim into another zone, or a real bounce, is kept.
  auto advance = [&](bounce::live::LivePlayback& clock, double offset, Individual* rolling) {
    if (t + offset < 0.0) {
      return;
    }
    for (;;) {
      clock.clear_diag_events();
      const int applied = clock.advance_to(t + offset);
      if (applied == 0) {
        return;
      }
      const auto hits = clock.diag_events();
      const auto points = clock.diag_hit_points();
      std::array<double, kMaxStepsPerAdvance> next;
      clock.diag_next_hits(next);
      for (std::size_t i = 0; i < hits.size(); ++i) {
        auto hit = hits[i];
        double next_hit = next[i] - offset;
        if (rolling != nullptr) {
          const int zone = zone_of_x(hit.s, zone_half_width_, zone_count_);
          if (is_skim(hit.impact_speed, points[i].ny, clock.gravity_now())) {
            if (zone == rolling->zone) {
              continue; // rolling on in its zone: no note
            }
            // Into another zone: a note as loud as the ball is fast. Its next note is not known
            // (it is not the next skim): in Next hit mode it holds, at most the longest length,
            // and the ball's next note ends it (set_roll_legato); else the Fixed length.
            hit.impact_speed = skim_speed(hit.vx, hit.impact_speed, points[i].nx, points[i].ny);
            next_hit = roll_legato_ ? hit.t - offset + kMaxLengthMs / 1000.0 : kNoNextHit;
          }
          rolling->zone = zone;
        }
        hit.t -= offset;
        if (hit.t < -1e-12) {
          continue;
        }
        hit.t = std::max(0.0, hit.t);
        std::size_t at = static_cast<std::size_t>(recorded_);
        while (at > static_cast<std::size_t>(begin)) {
          const auto& prev = events_[at - 1];
          if (prev.t < hit.t || (prev.t == hit.t && prev.ball_id <= hit.ball_id)) {
            break;
          }
          if (at < events_.size()) {
            events_[at] = prev;
            points_[at] = points_[at - 1];
            next_[at] = next_[at - 1];
          }
          --at;
        }
        if (at < events_.size()) {
          events_[at] = hit;
          points_[at] = points[i];
          next_[at] = next_hit;
        }
        if (recorded_ < kMaxStepsPerAdvance) {
          ++recorded_;
        } else {
          ++dropped_;
        }
      }
      if (rolling == nullptr || applied < kMaxStepsPerAdvance) {
        return;
      }
    }
  };
  advance(physics_, 0.0, nullptr);
  for (int i = 0; i < individual_count_; ++i) {
    auto& track = individual_[static_cast<std::size_t>(i)];
    advance(track.clock, track.offset, track.rolling ? &track : nullptr);
  }
  for (int i = begin; i < recorded_; ++i) {
    auto& hit = events_[static_cast<std::size_t>(i)];
    hit.seq = total_++;
    last_ = hit;
  }
  return recorded_ - begin;
}

bool LivePlayback::peek_next_event_time(double& out) const {
  bool found = physics_.peek_next_event_time(out);
  for (int i = 0; i < individual_count_; ++i) {
    const auto& track = individual_[static_cast<std::size_t>(i)];
    double t = 0.0;
    if (track.clock.peek_next_event_time(t) && (!found || t - track.offset < out)) {
      found = true;
      out = t - track.offset;
    }
  }
  return found;
}

const bounce::core::events::CollisionEvent* LivePlayback::last_event() const {
  return individual_count_ ? (total_ ? &last_ : nullptr) : physics_.last_event();
}

void LivePlayback::clear_diag_events() {
  physics_.clear_diag_events();
  recorded_ = dropped_ = 0;
}

std::span<const bounce::core::events::CollisionEvent> LivePlayback::diag_events() const {
  if (!individual_count_) {
    return physics_.diag_events();
  }
  return {events_.data(), static_cast<std::size_t>(recorded_)};
}

std::span<const bounce::live::LiveHitPoint> LivePlayback::diag_hit_points() const {
  if (!individual_count_) {
    return physics_.diag_hit_points();
  }
  return {points_.data(), static_cast<std::size_t>(recorded_)};
}

void LivePlayback::diag_next_hits(std::span<double> out) const {
  if (!individual_count_) {
    physics_.diag_next_hits(out);
  } else {
    std::copy_n(next_.begin(), std::min(out.size(), static_cast<std::size_t>(recorded_)), out.begin());
  }
}

namespace {
// The speed along the line's normal of a ball at `p`, a point of the line, flying at (vx, vy).
// Negative when the line holds no such point.
double speed_into_line(const bounce::core::curve::CompiledPiecewiseBezier& line,
                       bounce::core::curve::Vec2 p, double vx, double vy) {
  double nearest = 1e-6; // world units: far above rounding, far below a zone
  double speed = -1.0;
  for (const auto& seg : line.segments) {
    if (seg.kind != bounce::core::curve::BezierKind::Quadratic) {
      continue; // the live editor makes quadratic segments only
    }
    const auto& c = seg.control;
    const auto consider = [&](double s) {
      if (!(s >= -1e-9 && s <= 1.0 + 1e-9)) {
        return;
      }
      s = std::clamp(s, 0.0, 1.0);
      const auto q = bounce::core::curve::eval(seg, s);
      const double d = std::hypot(q.x - p.x, q.y - p.y);
      if (d < nearest) {
        const auto n = bounce::core::curve::normal(seg, s);
        nearest = d;
        speed = std::fabs(vx * n.nx + vy * n.ny);
      }
    };
    // Where the piece passes p.x, and where it passes p.y (an upright piece has one x).
    const auto solve = [&](double c0, double c1, double c2) {
      const double a = c0 - 2.0 * c1 + c2;
      const double b = 2.0 * (c1 - c0);
      const double disc = b * b - 4.0 * a * c0;
      if (disc < 0.0) {
        return;
      }
      const double r = std::sqrt(disc);
      const double q = -0.5 * (b + (b >= 0.0 ? r : -r));
      if (a != 0.0) {
        consider(q / a);
      }
      if (q != 0.0) {
        consider(c0 / q);
      }
    };
    solve(c[0].x - p.x, c[1].x - p.x, c[2].x - p.x);
    solve(c[0].y - p.y, c[1].y - p.y, c[2].y - p.y);
  }
  return speed;
}
} // namespace

void LivePlayback::diag_next_strikes(std::span<const double> next_hits, double within,
                                     std::span<NextStrike> out) const {
  const auto hits = diag_events();
  const std::size_t n = std::min({hits.size(), next_hits.size(), out.size()});
  for (std::size_t i = 0; i < n; ++i) {
    out[i] = {};
    const int id = hits[i].ball_id;
    const double t = next_hits[i];
    if (!(t - hits[i].t < within)) {
      continue;
    }
    std::size_t j = i + 1;
    while (j < hits.size() && hits[j].ball_id != id) {
      ++j;
    }
    if (j < hits.size()) {
      out[i] = {hits[j].s, hits[j].impact_speed};
      continue;
    }
    for (int b = 0; b < ball_count(); ++b) {
      const int route = route_[static_cast<std::size_t>(b)];
      const auto& clock =
          route >= 0 ? physics_ : individual_[static_cast<std::size_t>(-route - 1)].clock;
      if (clock.state(std::max(0, route)).ball_id == id) {
        const auto at = pose(b, t).pos;
        const auto v = motion(b, t);
        out[i] = {at.x, speed_into_line(setup_.curve, at, v.vx, v.vy)};
        break;
      }
    }
  }
}

} // namespace bounce::plugin
