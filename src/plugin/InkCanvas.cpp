// SPDX-License-Identifier: GPL-3.0-only
#include "InkCanvas.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace bounce::plugin {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

} // namespace

InkCanvas::InkCanvas() {
  setOpaque(true);
  setInterceptsMouseClicks(false, false); // the editor hit-tests the handles
  setTitle("Paper");
  setDescription("The line and the balls, drawn in grains of ink");
  // The ink buffer writes 0xAARRGGBB words; that must be how JUCE lays out a pixel here.
  jassert(juce::PixelARGB(0x12, 0x34, 0x56, 0x78).getNativeARGB() == 0x12345678u);
}

void InkCanvas::setPaper(ink::Paper paper) {
  if (paper == paper_) {
    return;
  }
  paper_ = paper;
  buffer_.mark_all(); // the next frame sends every tile through the new table
}

void InkCanvas::setFixedDensity(double density) {
  fixed_density_ = std::isfinite(density) && density > 0.0 ? density : 0.0;
  needs_rebuild_ = true;
}

double InkCanvas::wantedDensity() const {
  if (fixed_density_ > 0.0) {
    return fixed_density_;
  }
  double k = 1.0;
  if (isShowing()) {
    if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(
            getScreenBounds())) {
      k = d->scale;
    }
  }
  k *= juce::Component::getApproximateScaleFactorForComponent(this);
  return densityFor(k);
}

double InkCanvas::densityFor(double scale) {
  if (!std::isfinite(scale)) {
    return 1.0;
  }
  return std::clamp(std::round(scale * 4.0) / 4.0, 1.0, kMaxDensity);
}

void InkCanvas::rebuild(double density) {
  buffer_.resize(getWidth(), getHeight(), density);
  scene_.forget();
  scene_.setBakedBank(soft_);
  stamped_y_.clear();
  trace_.forget();
  image_ = buffer_.device_width() > 0 && buffer_.device_height() > 0
               ? juce::Image(juce::Image::ARGB, buffer_.device_width(), buffer_.device_height(),
                             false, juce::NativeImageType())
               : juce::Image();
  needs_rebuild_ = false;
}

void InkCanvas::resized() { needs_rebuild_ = true; }

InkCanvas::FrameStats InkCanvas::frame(const ink::View& world,
                                       const bounce::core::curve::CompiledPiecewiseBezier& line,
                                       const ink::BallSpot* balls, int count, double now,
                                       bool calm, const ink::Strike* strikes, int n_strikes,
                                       const ink::Motion* motion) {
  FrameStats st;
  repaint_.clear();
  const double k = wantedDensity();
  if (needs_rebuild_ || k != buffer_.density() || getWidth() != buffer_.width() ||
      getHeight() != buffer_.height()) {
    rebuild(k); // allocates: only when the size or the display changes
  }
  if (!image_.isValid()) {
    return st;
  }

  auto t0 = Clock::now();
  buffer_.reset_stamps();
  ink::View view = world;
  view.width = getWidth();
  view.height = getHeight();
  scene_.update(buffer_, view, line, balls, count, now, calm, strikes, n_strikes);
  if (soft_ && scene_.changedLine()) {
    const auto previousEdge = edge_.getBounds();
    edge_.clear();
    bool pen = false;
    for (size_t i = 0; i < scene_.edgeX().size(); ++i) {
      const float x = static_cast<float>(scene_.edgeX()[i]);
      const float y = static_cast<float>(scene_.edgeY()[i]);
      if (!(std::abs(x)<1e6f && std::abs(y)<1e6f)) { pen = false; continue; }
      if (pen) edge_.lineTo(x, y);
      else edge_.startNewSubPath(x, y);
      pen = true;
    }
    fitStripToCurve();
    // Tiles cover the grains. Include the old and new antialiased stroke
    // as well, even for an exactly horizontal or vertical section.
    repaint_.add(previousEdge.expanded(3.0f).getUnion(edge_.getBounds().expanded(3.0f))
                     .getIntersection(getLocalBounds().toFloat()).getSmallestIntegerContainer());
  }
  if (!impacts_.isEmpty()) repaint_.add(impacts_);
  impacts_ = {};
  for (const auto& r : scene_.ripples()) {
    if (r.age < 0) continue;
    auto bounds = juce::Rectangle<float>(static_cast<float>(r.x) - 48,
                                         static_cast<float>(r.y) - 48, 96, 96);
    impacts_ = impacts_.getUnion(bounds.getSmallestIntegerContainer().getIntersection(getLocalBounds()));
  }
  if (!impacts_.isEmpty()) repaint_.add(impacts_);
  st.scene_ms = ms_since(t0);
  auto t1 = Clock::now();
  if (!(view == trace_view_)) {
    trace_.drop(buffer_); // its grains are in the old view's pixels
    trace_view_ = view;
  }
  if (motion != nullptr) {
    trace_.update(buffer_, view, *motion, balls, count, strikes, n_strikes);
  }
  st.trace_ms = ms_since(t1);
  st.trace = trace_.grains();
  st.traced = trace_.last_laid();
  st.strikes = std::max(0, n_strikes);
  st.dust = scene_.dust_flying();
  st.resting = scene_.resting();
  st.raking = scene_.raking();
  st.rake_moves = scene_.last_rake_moves();
  st.stamps = buffer_.stamps();
  st.patches = buffer_.patches();
  st.update_ms = ms_since(t0);

  if (buffer_.dirty_tiles() == 0 && repaint_.isEmpty()) {
    return st; // nothing moved: no pixel, no repaint
  }
  t0 = Clock::now();
  {
    juce::Image::BitmapData bits(image_, juce::Image::BitmapData::writeOnly);
    jassert(bits.pixelFormat == juce::Image::ARGB && bits.pixelStride == 4);
    st.tiles = buffer_.flush(reinterpret_cast<std::uint32_t*>(bits.data), bits.lineStride / 4,
                             ink::lut(paper_));
  }
  // The tiles in logical px (rounded outward), merged where they touch.
  for (int i = 0; i < buffer_.flushed_count(); ++i) {
    const ink::PixelRect r = buffer_.flushed(i);
    const int x0 = static_cast<int>(std::floor(r.x / k));
    const int y0 = static_cast<int>(std::floor(r.y / k));
    const int x1 = static_cast<int>(std::ceil((r.x + r.w) / k));
    const int y1 = static_cast<int>(std::ceil((r.y + r.h) / k));
    repaint_.add(juce::Rectangle<int>(x0, y0, x1 - x0, y1 - y0));
  }
  // B1.7: one rectangle a frame, their bounding box. macOS merges a window's dirty
  // rectangles into one paint anyway (L-70), but each setNeedsDisplayInRect costs AppKit
  // region work in its display cycle: with 100 balls, one box instead of the tile groups took
  // the message thread from 41 % to 27 % busy at 1.4x (PROFILE.md § 6). Same pixels.
  repaint(repaint_.getBounds());
  st.flush_ms = ms_since(t0);
  st.changed = true;
  return st;
}

// Render the Ducklings pattern once below a flat edge. The seed and every
// grain's depth are independent of the current handles, viewport and colour.
void InkCanvas::prepareStrip() {
  const int w = image_.getWidth();
  const double density = buffer_.density();
  if (strip_width_ == w && std::abs(strip_density_ - density) < 1e-9) return;
  const int stride = w * 2;
  const double k = 2 * density, unit = getWidth() / 1720.0;
  const int h = static_cast<int>(std::ceil(132 * unit * density)) + 2;
  std::vector<unsigned char> mask(static_cast<size_t>(stride) * static_cast<size_t>(2 * h));
  auto dot = [&](double x, double y, double radius, double opacity) {
    x *= k;
    y *= k;
    const double r = std::max(0.65, radius * k);
    if (!(x > -r && y > -r && x < stride + r && y < 2*h + r)) return;
    const auto value = static_cast<unsigned char>(255 * opacity);
    for (int j = std::max(0, static_cast<int>(y-r)); j <= y+r && j < 2*h; ++j) {
      auto* row = mask.data() + j * stride;
      for (int i = std::max(0, static_cast<int>(x-r)); i <= x+r && i < stride; ++i) {
        const double dx = i + 0.5 - x, dy = j + 0.5 - y;
        if (dx*dx + dy*dy <= r*r) row[i] = value;
      }
    }
  };
  ink::Rng rng(8);
  for (int j = 0; j < 35; ++j) {
    double prev = -1e9;
    for (int x = 0; x < getWidth(); ++x) {
      const double X = 100 + x / unit, u = 0.0032 * X;
      const double y = unit *
          (j * (2.5 + 0.85*std::sin(5*u+j*0.081) + 0.44*std::sin(11*u))
           + 0.42*std::sin(X*0.3+j*0.44) + 0.52*(rng.next()-0.5));
      if (!std::isfinite(y) || std::sin(X*0.05+j*0.4)+std::cos(X*0.013) < -2.7+j*0.081) {
        prev = -1e9;
        continue;
      }
      if (std::abs(y-prev) < 12) {
        const int steps = static_cast<int>(std::ceil(k * std::hypot(1.0, y-prev)));
        for (int i = 0; i < steps; ++i) {
          const double t = static_cast<double>(i) / steps;
          dot(x-1+t, prev+(y-prev)*t, unit*0.26, 0.68*(1-j/38.0));
        }
      }
      prev = y;
    }
  }
  for (int i = 0; i < 73000; ++i) {
    const bool nearEdge = i >= 62000;
    const double x = rng.next() * getWidth();
    const double d = nearEdge ? 1 + 17*rng.next() : -std::log(1-rng.next())/0.028;
    const double y = unit*d;
    if (d >= 130 || !std::isfinite(y)) continue;
    const double r = unit*(0.13+0.92*rng.next());
    dot(x, y, r, nearEdge ? 0.42+0.58*rng.next() : (0.3+0.7*rng.next())*(1-d/142));
  }
  // Column-major so sampling down a column walks consecutive bytes.
  strip_.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
  for (int x = 0; x < w; ++x) {
    auto* out = strip_.data() + x * h;
    for (int y = 0; y < h; ++y) {
      const auto* row = mask.data() + 2 * y * stride + 2 * x;
      out[y] = static_cast<juce::uint8>((row[0] + row[1] + row[stride] + row[stride+1] + 2) / 4);
    }
  }
  strip_width_ = w;
  strip_density_ = density;
  strip_depth_ = h;
}

// Displace the texture by the same polyline used for the stroke. Sample
// pixel centres at display resolution, avoiding bridges across vertical steps.
void InkCanvas::fitStripToCurve() {
  prepareStrip();
  const int w = image_.getWidth(), h = image_.getHeight();
  const double k = buffer_.density();
  const auto& xs = scene_.edgeX();
  const auto& ys = scene_.edgeY();
  const double outside = h + 1.0;
  surface_y_.assign(static_cast<size_t>(w), outside);
  if (stamped_y_.empty()) stamped_y_.assign(static_cast<size_t>(w), outside);
  for (size_t i = 1; i < xs.size(); ++i) {
    const double x0 = k * xs[i-1] - 0.5, x1 = k * xs[i] - 0.5;
    const double y0 = k * ys[i-1], y1 = k * ys[i];
    if (!std::isfinite(x0) || !std::isfinite(x1) ||
        !std::isfinite(y0) || !std::isfinite(y1)) continue;
    const double left = std::max(0.0, std::ceil(std::min(x0, x1)));
    const double right = std::min(w - 1.0, std::floor(std::max(x0, x1)));
    if (left > right) continue;
    for (int x = static_cast<int>(left); x <= right; ++x) {
      const double y = std::abs(x1 - x0) > 0.0
                           ? y0 + (x - x0) / (x1 - x0) * (y1 - y0) : std::min(y0, y1);
      auto& top = surface_y_[static_cast<size_t>(x)];
      top = std::min(top, y);
    }
  }

  // The buffer combines the bank with the balls and trace in one opaque
  // image. Only lift columns that actually moved since the previous edit.
  for (int x = 0; x < w; ++x) {
    auto& old = stamped_y_[static_cast<size_t>(x)];
    const double top = surface_y_[static_cast<size_t>(x)];
    if (std::abs(top - old) <= 0.0) continue;
    const auto* column = strip_.data() + x * strip_depth_;
    buffer_.add_column(x, old, column, strip_depth_, -1);
    buffer_.add_column(x, top, column, strip_depth_, 1);
    old = top;
  }
}

void InkCanvas::drawImpacts(juce::Graphics& g) const {
  const juce::Colour amber(0xffd1521d);
  constexpr float scale = 0.6f;
  for (const auto& hit : scene_.ripples()) {
    if (hit.age < 0) continue;
    const float t = static_cast<float>(hit.age / 0.7), fade = 1 - t;
    const float x = static_cast<float>(hit.x), y = static_cast<float>(hit.y);
    const float radius = scale * (6 + 50 * std::sqrt(t));
    g.setColour(amber.withAlpha(0.75f * fade * fade));
    g.drawEllipse(x-radius, y-radius, 2*radius, 2*radius, scale*(2.6f*fade + 0.3f));
  }
}

void InkCanvas::paint(juce::Graphics& g) {
  const auto t0 = Clock::now();
  if (!image_.isValid()) {
    const auto& p = ink::paper_style(paper_).paper;
    g.fillAll(juce::Colour(p.r, p.g, p.b));
  } else {
    // One image pixel on one device pixel (the image is at the display's density).
    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    g.drawImage(image_, getLocalBounds().toFloat());
    if (soft_) {
      const auto& c = ink::paper_style(paper_).ink;
      g.setColour(juce::Colour(c.r, c.g, c.b));
      g.strokePath(edge_, juce::PathStrokeType(2.6f, juce::PathStrokeType::curved));
    }
    drawImpacts(g);
  }
  paint_ms_ = ms_since(t0);
}

} // namespace bounce::plugin
