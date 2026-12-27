// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.2 (D34 (a)): the editor's paper. An opaque component holding the ink buffer
// (ink_buffer.hpp) at the display's density and a juce::Image of the same size. Each frame
// the scene (ink_scene.hpp) lifts and stamps what moved, the dirty 64 px tiles go through
// the paper's lookup table into the image, and only those tiles are repainted: a frame where
// nothing moved costs no pixel and no repaint. The editor draws its guides and handles over
// it (paintOverChildren); clicks go through to the editor.

#include "ink_buffer.hpp"
#include "ink_scene.hpp"
#include "ink_trace.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace bounce::plugin {

class InkCanvas final : public juce::Component {
public:
  InkCanvas();

  // D33: white (the house style) or dark paper. Redraws every tile.
  void setPaper(ink::Paper paper);
  ink::Paper paper() const noexcept { return paper_; }

  void setSoftInk(bool on) {
    if (soft_ != on) {
      soft_ = on;
      needs_rebuild_ = true;
    }
  }

  // Device px per logical px. 0 (the default) follows the display the canvas is on (2 on a
  // Retina screen) times the editor's size, at most kMaxDensity; tools fix it to measure at a
  // given density (not capped).
  void setFixedDensity(double density);
  double density() const noexcept { return buffer_.density(); }

  // D47 (the user: "Cap at density 3"): above 3 device px per logical px (the 2×
  // editor on a Retina screen asks 4) a frame costs more than its 4 ms budget, and the grains
  // are already finer than the eye resolves at that size.
  static constexpr double kMaxDensity = 3.0;
  // The density drawn at for a display scale times the editor's scale: quarter steps (so a
  // scale that wobbles in its last digits does not rebuild the paper), 1 to kMaxDensity.
  static double densityFor(double scale);

  struct FrameStats {
    bool changed = false; // anything stamped or flushed
    long stamps = 0;      // grains stamped or lifted
    long patches = 0;     // pebbles added or taken away (as pre-stamped patches)
    int tiles = 0;        // 64 px tiles sent to the image (and repainted)
    int raking = 0;       // B5.3: grains of the bank still on their way to their places
    int rake_moves = 0;   // B5.3: grains of the bank raked this frame
    int strikes = 0;      // B5.4: hits drawn this frame
    int dust = 0;         // B5.4: dust in flight
    int resting = 0;      // B5.4: grains resting from hits (spots, landed dust)
    int trace = 0;        // B5.5: grains of the orbit trace on the paper
    int traced = 0;       // B5.5: grains of it laid this frame
    double update_ms = 0.0; // lifting and stamping
    double scene_ms = 0.0;  // B1.7: of update_ms, the scene (pebbles, bank, dust, spots)
    double trace_ms = 0.0;  // B1.7: of update_ms, the orbit trace
    double flush_ms = 0.0;  // tiles through the lookup table into the image, repaint asked
  };

  // One frame at time `now` (seconds, monotonic): brings the paper up to date with the line
  // and the balls (world units, mapped as `world` maps them onto this component's size) and
  // asks to repaint the changed tiles. After an edit of the line, its grains are raked to
  // their new places over the next frames (B5.3); `calm` (reduced motion) makes them jump.
  // B5.4: `strikes`, the hits since the last frame, throw dust and darken their spots.
  // B5.5: with `motion` (how the balls run), each flight prints the orbit trace; without
  // it the trace stays as it is.
  FrameStats frame(const ink::View& world, const bounce::core::curve::CompiledPiecewiseBezier& line,
                   const ink::BallSpot* balls, int count, double now, bool calm = false,
                   const ink::Strike* strikes = nullptr, int n_strikes = 0,
                   const ink::Motion* motion = nullptr);

  // Time the last paint() took on this thread (drawing the image).
  double lastPaintMs() const noexcept { return paint_ms_; }
  // The tiles the last frame asked to repaint, in this component's coordinates.
  const juce::RectangleList<int>& lastRepaint() const noexcept { return repaint_; }

  const ink::InkBuffer& buffer() const noexcept { return buffer_; }

  void paint(juce::Graphics&) override;
  void resized() override;

private:
  double wantedDensity() const;
  void rebuild(double density);

  ink::InkBuffer buffer_;
  ink::Scene scene_;
  ink::OrbitTrace trace_; // B5.5
  ink::View trace_view_{}; // the view the trace's grains were laid in
  juce::Image image_;
  juce::Path edge_;
  bool soft_ = false;
  // Flat coverage, indexed by device column then depth below the curve.
  std::vector<juce::uint8> strip_;
  std::vector<double> surface_y_, stamped_y_;
  int strip_width_ = 0, strip_depth_ = 0;
  double strip_density_ = 0;
  void prepareStrip();
  void fitStripToCurve();
  void drawImpacts(juce::Graphics&) const;
  juce::Rectangle<int> impacts_;
  ink::Paper paper_ = ink::Paper::White;
  double fixed_density_ = 0.0;
  bool needs_rebuild_ = true;
  double paint_ms_ = 0.0;
  juce::RectangleList<int> repaint_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InkCanvas)
};

} // namespace bounce::plugin
