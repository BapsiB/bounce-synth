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
  trace_.forget();
  glow_.forget();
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
  st.scene_ms = ms_since(t0);
  auto t1 = Clock::now();
  glow_.update(buffer_, view, line, zones_, strikes, n_strikes, now);
  st.glow_ms = ms_since(t1);
  t1 = Clock::now();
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
  st.glow = glow_.lit();
  st.strikes = std::max(0, n_strikes);
  st.dust = scene_.dust_flying();
  st.resting = scene_.resting();
  st.raking = scene_.raking();
  st.rake_moves = scene_.last_rake_moves();
  st.stamps = buffer_.stamps();
  st.patches = buffer_.patches();
  st.update_ms = ms_since(t0);

  if (buffer_.dirty_tiles() == 0) {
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

void InkCanvas::paint(juce::Graphics& g) {
  const auto t0 = Clock::now();
  if (!image_.isValid()) {
    const auto& p = ink::paper_style(paper_).paper;
    g.fillAll(juce::Colour(p.r, p.g, p.b));
  } else {
    // One image pixel on one device pixel (the image is at the display's density).
    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    g.drawImage(image_, getLocalBounds().toFloat());
  }
  paint_ms_ = ms_since(t0);
}

} // namespace bounce::plugin
