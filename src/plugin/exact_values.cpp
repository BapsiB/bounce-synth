// SPDX-License-Identifier: GPL-3.0-only
#include "exact_values.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace bounce::plugin {

using bounce::core::curve::Vec2;

namespace {

// The C locale, as the setup's reader and writer use it (live_playback.cpp, B1.2): a host may
// run with a decimal comma.
#if defined(__APPLE__)
locale_t c_locale() {
  static const locale_t loc = newlocale(LC_ALL_MASK, "C", nullptr);
  return loc;
}
#endif

double c_strtod(const char* text, char** end) {
#if defined(__APPLE__)
  return strtod_l(text, end, c_locale());
#else
  return std::strtod(text, end);
#endif
}

std::string c_format(const char* fmt, int precision, double v) {
  char buf[64];
#if defined(__APPLE__)
  snprintf_l(buf, sizeof(buf), c_locale(), fmt, precision, v);
#else
  std::snprintf(buf, sizeof(buf), fmt, precision, v);
#endif
  return buf;
}

// Digits after the point ("9.25": 2; "3": 0); −1 when written with an exponent.
int decimals(const std::string& t) {
  if (t.find_first_of("eE") != std::string::npos) {
    return -1;
  }
  const auto dot = t.find('.');
  return dot == std::string::npos ? 0 : static_cast<int>(t.size() - dot - 1);
}

std::string trim_zeros(std::string t) {
  if (t.find('.') != std::string::npos) {
    while (!t.empty() && t.back() == '0') {
      t.pop_back();
    }
    if (!t.empty() && t.back() == '.') {
      t.pop_back();
    }
  }
  if (t == "-0") {
    t = "0";
  }
  return t;
}

} // namespace

bool HandleRef::valid_for(const LiveSetup& s) const {
  if (ball_line) {
    return index == 0 || index == 1;
  }
  return segment >= 0 && segment < static_cast<int>(s.curve.segments.size()) && control >= 0 &&
         control <= 2;
}

Vec2 handle_position(const LiveSetup& s, HandleRef h) {
  if (!h.valid_for(s)) {
    return {};
  }
  if (h.ball_line) {
    return h.index == 0 ? s.line_p0 : s.line_p1;
  }
  return s.curve.segments[static_cast<std::size_t>(h.segment)]
      .control[static_cast<std::size_t>(h.control)];
}

bool parse_coordinate(std::string_view text, double& out) {
  std::string t;
  t.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    // U+2212 MINUS SIGN, as the paper writes it.
    if (i + 2 < text.size() && static_cast<unsigned char>(text[i]) == 0xE2 &&
        static_cast<unsigned char>(text[i + 1]) == 0x88 &&
        static_cast<unsigned char>(text[i + 2]) == 0x92) {
      t.push_back('-');
      i += 2;
      continue;
    }
    t.push_back(text[i] == ',' ? '.' : text[i]);
  }
  const auto first = t.find_first_not_of(" \t");
  if (first == std::string::npos) {
    return false;
  }
  t = t.substr(first, t.find_last_not_of(" \t") - first + 1);
  // Plain decimals only: digits, one point, a sign, an exponent (no hex, no words).
  if (t.find_first_not_of("0123456789.+-eE") != std::string::npos ||
      std::count(t.begin(), t.end(), '.') > 1) {
    return false;
  }
  char* end = nullptr;
  const double v = c_strtod(t.c_str(), &end);
  if (end != t.c_str() + t.size() || !std::isfinite(v)) {
    return false;
  }
  out = v;
  return true;
}

std::string format_coordinate(double v, bool* exact) {
  if (!std::isfinite(v)) {
    if (exact != nullptr) {
      *exact = false;
    }
    return "0";
  }
  if (v == 0.0) { // −0 is shown, and typed back, as 0
    if (exact != nullptr) {
      *exact = !std::signbit(v);
    }
    return "0";
  }
  for (int p = 1; p <= 17; ++p) {
    const std::string t = c_format("%.*g", p, v);
    char* end = nullptr;
    if (c_strtod(t.c_str(), &end) == v) {
      const int d = decimals(t);
      if (d >= 0 && d <= 4) {
        if (exact != nullptr) {
          *exact = true;
        }
        return trim_zeros(t);
      }
      break;
    }
  }
  const std::string t = trim_zeros(c_format("%.*f", 4, v));
  if (exact != nullptr) {
    char* end = nullptr;
    *exact = c_strtod(t.c_str(), &end) == v;
  }
  return t;
}

ValuesResult set_handle(LiveSetup& s, HandleRef h, double x, double y, double room_x_min,
                        double room_x_max, double room_y_min, double room_y_max) {
  if (!h.valid_for(s)) {
    return ValuesResult::NoSuchHandle;
  }
  if (!std::isfinite(x) || !std::isfinite(y)) {
    return ValuesResult::Invalid;
  }
  const double cx = std::clamp(x, room_x_min, room_x_max);
  const double cy = std::clamp(y, room_y_min, room_y_max);
  const Vec2 p{cx, cy};
  if (h.ball_line) {
    (h.index == 0 ? s.line_p0 : s.line_p1) = p;
    regenerate_line_balls(s);
  } else {
    auto& segs = s.curve.segments;
    const auto i = static_cast<std::size_t>(h.segment);
    segs[i].control[static_cast<std::size_t>(h.control)] = p;
    // A joint is one point: both pieces' copies.
    if (h.control == 2 && i + 1 < segs.size()) {
      segs[i + 1].control[0] = p;
    }
    if (h.control == 0 && i > 0) {
      segs[i - 1].control[2] = p;
    }
  }
  return cx != x || cy != y ? ValuesResult::Clamped : ValuesResult::Done;
}

double ball_line_height_at(const LiveSetup& s, double x) {
  const Vec2 a = s.line_p0;
  const Vec2 b = s.line_p1;
  if (a.y == b.y) {
    return a.y; // level: its height, bit for bit, wherever x is
  }
  if (a.x == b.x) {
    return 0.5 * (a.y + b.y);
  }
  const double u = (x - a.x) / (b.x - a.x);
  return (1.0 - u) * a.y + u * b.y;
}

void time_grid(const LiveSetup& s, double x, std::vector<TimeStep>& out) {
  out.clear();
  const auto ref = tempo_lock_reference(s);
  if (!ref.ok()) {
    return;
  }
  const double top = ball_line_height_at(s, x);
  if (!std::isfinite(top)) {
    return;
  }
  const double H = ref.height;
  for (int n = 1; n <= kTimeGridSteps; ++n) {
    const double k = n;
    out.push_back({n, top - H / (k * k)}); // as line_shapes.cpp lays Steps in time
  }
}

bool nearest_time_step(const std::vector<TimeStep>& grid, double y, double threshold,
                       TimeStep& out) {
  bool found = false;
  double best = threshold;
  for (const auto& step : grid) {
    const double d = std::fabs(step.y - y);
    if (d <= best) {
      best = d;
      out = step;
      found = true;
    }
  }
  return found;
}

} // namespace bounce::plugin
