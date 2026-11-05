// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "InkCanvas.hpp"
#include "PluginProcessor.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>

namespace bounce::plugin {

class BounceAudioProcessorEditor : public juce::AudioProcessorEditor,
                                   private juce::Timer,
                                   private juce::Button::Listener {
public:
  explicit BounceAudioProcessorEditor(BounceAudioProcessor&);
  ~BounceAudioProcessorEditor() override;

  void paint(juce::Graphics&) override;
  // B5.2: the guides, zones and handles, over the ink canvas.
  void paintOverChildren(juce::Graphics&) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent&) override;
  void mouseDrag(const juce::MouseEvent&) override;
  void mouseUp(const juce::MouseEvent&) override;

  // B5.2: one frame of the ink canvas (the line and the balls as they are now). Called at
  // each vertical blank of the display; public so a tool can drive it without a window.
  // `now`: seconds on a monotonic clock (B5.3: the line's grains are raked in time).
  InkCanvas::FrameStats inkFrame(double now);
  InkCanvas& inkCanvas() noexcept { return ink_canvas_; }
  // B5.5 (bench): the Orbit trace switch, set as a click would.
  void setOrbitTrace(bool on) { trace_btn_.setToggleState(on, juce::dontSendNotification); }
  // B5.6: the struck zone lit on the line (on; off only for the bench's A/B).
  void setZoneGlow(bool on) { zone_glow_ = on; }

private:
  void timerCallback() override;
  // B1.3: edit_setup_ takes Gravity and Balls as the parameters hold them now.
  void syncFromParameters();
  void buttonClicked(juce::Button*) override;

  struct Viewport {
    double x_min = -6.5;
    double x_max = 6.5;
    double y_min = -1.0;
    double y_max = 8.0;
  };

  // Line mode: individual ball drag disabled; only endpoints + Bézier handles.
  struct HandleId {
    bool is_line_end = false;
    int line_end = -1; // 0 = P0, 1 = P1
    int segment = -1;
    int control = -1;
    bool valid() const {
      return is_line_end ? (line_end == 0 || line_end == 1)
                         : (segment >= 0 && control >= 0);
    }
  };

  void paintPitchZones(juce::Graphics& g) const; // B2.2
  // B5.2: the paper's ink at `alpha` (0 … 1), for what is drawn over the canvas.
  juce::Colour overlayInk(float alpha) const;
  // B5.2: the zones, the centre guide and the frame (cached in static_overlay_).
  void paintStaticOverlay(juce::Graphics& g) const;
  void worldToScreen(double wx, double wy, float& sx, float& sy) const;
  void screenToWorld(float sx, float sy, double& wx, double& wy) const;
  HandleId hitTestHandle(float mx, float my) const;
  void applyDrag(HandleId id, double wx, double wy);
  juce::Rectangle<int> canvasBounds() const;
  juce::Rectangle<int> panelBounds() const; // B2.7
  // B2.7: one labelled slider or combo box on a host parameter, keyboard-focusable.
  void setUpPanelSlider(juce::Label& label, juce::Slider& slider, const char* name,
                        const char* param, std::unique_ptr<
                            juce::AudioProcessorValueTreeState::SliderAttachment>& attachment,
                        const char* tooltip);
  void setUpPanelBox(juce::Label& label, juce::ComboBox& box, const char* name,
                     const char* param,
                     std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>&
                         attachment,
                     const char* tooltip);
  // Fixed x=0 center (decision 26) + 6-px snap thresholds.
  double curveCenterX() const;
  double snapThresholdWorldX() const;
  double snapThresholdWorldY() const;
  double maybeSnapX(double wx) const;

  BounceAudioProcessor& proc_;
  // B5.2: the paper (behind every other child; clicks go through to the editor).
  InkCanvas ink_canvas_;
  std::array<ink::BallSpot, kMaxLiveBalls> spots_{};
  // B5.4: the hits pulled from the processor this frame, and those drawn.
  std::array<HitMark, kHitRing> hit_marks_{};
  std::array<ink::Strike, kHitRing> strikes_{};
  // What the overlays were last drawn for: they are repainted when it changes.
  bool overlay_playing_ = false;
  PitchMap overlay_pitch_{};
  // What static_overlay_ was drawn for; drawn again when any of it changes.
  struct StaticOverlayKey {
    PitchMap pitch{};
    ink::Paper paper = ink::Paper::White;
    int width = 0;
    int height = 0;
    double density = 0.0;
    bool operator==(const StaticOverlayKey&) const = default;
  };
  StaticOverlayKey static_overlay_key_{};
  juce::Image static_overlay_;
  // The ink's cost on this thread (stamping, tiles, painting), over the last frames.
  int ink_frames_ = 0;
  double ink_ms_sum_ = 0.0;
  double ink_ms_worst_ = 0.0;
  juce::String ink_stats_;
  LiveSetup edit_setup_;
  std::uint64_t seen_setup_serial_ = 0; // processor's setupSerial() edit_setup_ came from
  Viewport vp_{};
  HandleId drag_{};
  bool playing_local_ = false;
  double play_anchor_ms_ = 0.0;
  double play_anchor_t_ = 0.0;
  bool snapped_last_drag_ = false;
  // Optional light feedback while a curve peer snap is active (C-004-T4).
  bool peer_snap_active_ = false;
  bool peer_snap_show_y_ = false;
  bool peer_snap_show_x_ = false;
  double peer_snap_guide_y_ = 0.0;
  double peer_snap_guide_x_ = 0.0;

  juce::TextButton play_btn_{"Play"};
  juce::TextButton pause_btn_{"Pause"};
  juce::TextButton reset_btn_{"Reset"};
  juce::Slider gravity_slider_;
  juce::Label gravity_label_;
  juce::Slider balls_slider_;
  juce::Label balls_label_;
  juce::Label status_label_;
  // B1.4: Follow host and Restart every (hidden in the Standalone app: no host transport).
  juce::ToggleButton follow_btn_{"Follow host"};
  juce::Label restart_label_;
  juce::ComboBox restart_box_;
  bool show_transport_ = true;
  // B2.6: Tempo lock, Fall, Tempo (used when the host gives none), Quantize, Swing.
  juce::ToggleButton lock_btn_{"Tempo lock"};
  juce::Label fall_label_;
  juce::ComboBox fall_box_;
  juce::Label tempo_label_;
  juce::Slider tempo_slider_;
  // B5.2: white or dark paper (D33). Not saved yet: B5.7 styles it and saves it with the
  // editor's state.
  juce::ToggleButton paper_btn_{"Dark paper"};
  // B5.5: the orbit trace on or off (not saved yet either).
  juce::ToggleButton trace_btn_{"Orbit trace"};
  bool zone_glow_ = true; // B5.6
  // B2.7: the mapping panel, right of the canvas: Pitch, Notes (Dynamics), Rhythm. Plain
  // JUCE controls on the host parameters; styled in B5.7.
  juce::Label pitch_header_;
  juce::Label source_label_;
  juce::ComboBox source_box_;
  juce::Label root_label_;
  juce::Slider root_slider_;
  juce::Label scale_label_;
  juce::ComboBox scale_box_;
  juce::Label range_label_;
  juce::Slider range_slider_;
  juce::Label transpose_label_;
  juce::Slider transpose_slider_;
  juce::Label notes_header_;
  juce::Label length_mode_label_;
  juce::ComboBox length_mode_box_;
  juce::Label length_ms_label_;
  juce::Slider length_ms_slider_;
  juce::Label air_label_;
  juce::Slider air_slider_;
  juce::Label vel_min_label_;
  juce::Slider vel_min_slider_;
  juce::Label vel_max_label_;
  juce::Slider vel_max_slider_;
  juce::Label vel_curve_label_;
  juce::Slider vel_curve_slider_;
  juce::Label rhythm_header_;
  juce::Label quantize_label_;
  juce::ComboBox quantize_box_;
  juce::Label swing_label_;
  juce::Slider swing_slider_;
  // B1.3: the sliders are the host parameters (after the sliders: destroyed first).
  using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
  std::unique_ptr<SliderAttachment> gravity_attachment_;
  std::unique_ptr<SliderAttachment> balls_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> follow_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> restart_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lock_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> fall_attachment_;
  std::unique_ptr<SliderAttachment> tempo_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> quantize_attachment_;
  std::unique_ptr<SliderAttachment> swing_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> source_attachment_;
  std::unique_ptr<SliderAttachment> root_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> scale_attachment_;
  std::unique_ptr<SliderAttachment> range_attachment_;
  std::unique_ptr<SliderAttachment> transpose_attachment_;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> length_mode_attachment_;
  std::unique_ptr<SliderAttachment> length_ms_attachment_;
  std::unique_ptr<SliderAttachment> air_attachment_;
  std::unique_ptr<SliderAttachment> vel_min_attachment_;
  std::unique_ptr<SliderAttachment> vel_max_attachment_;
  std::unique_ptr<SliderAttachment> vel_curve_attachment_;
  // B5.2: last, so it stops calling inkFrame() before anything else goes.
  juce::VBlankAttachment vblank_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BounceAudioProcessorEditor)
};

} // namespace bounce::plugin
