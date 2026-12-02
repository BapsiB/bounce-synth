// SPDX-License-Identifier: GPL-3.0-only
#include "paper_room.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin {

using bounce::core::curve::BezierKind;
using bounce::core::curve::CompiledPiecewiseBezier;
using bounce::core::curve::Vec2;

PaperWorld default_paper_world(double width, double height) {
  if (!(width > 0.0) || !(height > 0.0)) {
    return {-6.5, 6.5, kPaperWorldBottom, kPaperWorldTop};
  }
  const double k = height / (kPaperWorldTop - kPaperWorldBottom);
  const double half = 0.5 * width / k;
  return {-half, half, kPaperWorldBottom, kPaperWorldTop};
}

PaperWorld drag_room(const PaperWorld& p) {
  const double m = 0.5 * (p.y_max - p.y_min);
  return {p.x_min - m, p.x_max + m, p.y_min - m, p.y_max + m};
}

PinnedPoint pin_to_area(double sx, double sy, double left, double top, double right,
                        double bottom) {
  PinnedPoint p;
  p.x = std::clamp(sx, left, right);
  p.y = std::clamp(sy, top, bottom);
  p.out_x = sx < left ? -1 : (sx > right ? 1 : 0);
  p.out_y = sy > bottom ? -1 : (sy < top ? 1 : 0); // screen y runs down: below is larger
  if (!std::isfinite(sx)) {
    p.x = 0.5 * (left + right);
  }
  if (!std::isfinite(sy)) {
    p.y = 0.5 * (top + bottom);
  }
  return p;
}

std::vector<Vec2> grab_points(const CompiledPiecewiseBezier& line, Vec2 p0, Vec2 p1) {
  std::vector<Vec2> out;
  out.reserve(line.segments.size() * 3 + 2);
  for (const auto& s : line.segments) {
    const int n = s.kind == BezierKind::Cubic ? 4 : 3;
    for (int c = 0; c < n; ++c) {
      out.push_back(s.control[static_cast<std::size_t>(c)]);
    }
  }
  out.push_back(p0);
  out.push_back(p1);
  return out;
}

} // namespace bounce::plugin
