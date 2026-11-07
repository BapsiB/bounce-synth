// SPDX-License-Identifier: GPL-3.0-only
#include "PluginEditor.hpp"

#include "reduced_motion.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin {

namespace {
constexpr float kHitPx = 12.0f;
constexpr float kCenterSnapPx = 6.0f; // screen pixels → world X via viewport

// B5.2: the house accent (study.css), for the ball line and the snap guides.
juce::Colour accent_for(ink::Paper p) {
  return p == ink::Paper::Dark ? juce::Colour(0xff9cba86) : juce::Colour(0xff4c6b3c);
}

juce::Colour paper_colour(ink::Paper p) {
  const auto& c = ink::paper_style(p).paper;
  return juce::Colour(c.r, c.g, c.b);
}
} // namespace

BounceView::BounceView(BounceAudioProcessor& p, InkLookAndFeel& look)
    : proc_(p), look_(look) {
  setTitle("Bounce");
  setOpaque(true);
  seen_setup_serial_ = proc_.setupSerial(); // before the copy: a restore in between reloads
  edit_setup_ = proc_.getSetup();
  sync_shared_controls(edit_setup_);
  recompute_domain(edit_setup_);
  if (edit_setup_.balls.empty() ||
      static_cast<int>(edit_setup_.balls.size()) != edit_setup_.line_count) {
    regenerate_line_balls(edit_setup_);
    proc_.setSetup(edit_setup_);
  }

  addAndMakeVisible(ink_canvas_); // first: behind every other child
  addAndMakeVisible(play_btn_);
  addAndMakeVisible(pause_btn_);
  addAndMakeVisible(reset_btn_);
  addAndMakeVisible(gravity_slider_);
  addAndMakeVisible(gravity_label_);
  addAndMakeVisible(balls_slider_);
  addAndMakeVisible(balls_label_);
  addAndMakeVisible(status_label_);

  play_btn_.setTitle("Play"); // B5.7: every control named for screen readers
  pause_btn_.setTitle("Pause");
  reset_btn_.setTitle("Reset");
  play_btn_.addListener(this);
  pause_btn_.addListener(this);
  reset_btn_.addListener(this);

  // B1.3: the sliders drive the host parameters (range, value and automation gestures
  // come from the attachment); the timer brings the setup in line with them.
  gravity_label_.setText("Gravity", juce::dontSendNotification);
  gravity_slider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
  gravity_slider_.setTitle("Gravity");
  gravity_attachment_ = std::make_unique<SliderAttachment>(proc_.parameters(),
                                                           param_id::kGravity, gravity_slider_);
  gravity_slider_.setNumDecimalPlacesToDisplay(2);

  balls_label_.setText("Balls", juce::dontSendNotification);
  balls_slider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 20);
  balls_slider_.setSliderStyle(juce::Slider::LinearHorizontal);
  balls_slider_.setTitle("Balls");
  balls_attachment_ =
      std::make_unique<SliderAttachment>(proc_.parameters(), param_id::kBalls, balls_slider_);

  // B1.4: the host's transport. The Standalone app has none, so it keeps Play and Pause.
  show_transport_ = proc_.wrapperType != juce::AudioProcessor::wrapperType_Standalone;
  follow_btn_.setTitle("Follow host");
  follow_btn_.setTooltip("Start, stop and restart with the host's transport");
  follow_attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
      proc_.parameters(), param_id::kFollowHost, follow_btn_);
  restart_label_.setText("Restart", juce::dontSendNotification);
  restart_box_.setTitle("Restart every");
  restart_box_.addItemList({"Off", "1 bar", "2 bars", "4 bars", "8 bars"}, 1);
  restart_attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
      proc_.parameters(), param_id::kRestartBars, restart_box_);
  if (show_transport_) {
    addAndMakeVisible(follow_btn_);
    addAndMakeVisible(restart_label_);
    addAndMakeVisible(restart_box_);
  }

  // B2.6: tempo. Attachments fill the combo boxes' items from the parameters' choices.
  using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
  lock_btn_.setTitle("Tempo lock");
  lock_btn_.setTooltip("Gravity from the tempo: a ball dropped from the ball line at the centre "
                       "falls for the Fall's beats, and the balls follow tempo changes");
  lock_attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
      proc_.parameters(), param_id::kTempoLock, lock_btn_);
  fall_label_.setText("Fall", juce::dontSendNotification);
  fall_box_.setTitle("Fall");
  for (std::size_t i = 0; i < kFallChoices.size(); ++i) {
    fall_box_.addItem(juce::String(std::string(kFallChoices[i].label)), static_cast<int>(i) + 1);
  }
  fall_attachment_ =
      std::make_unique<ComboAttachment>(proc_.parameters(), param_id::kFall, fall_box_);
  tempo_label_.setText("Tempo", juce::dontSendNotification);
  tempo_slider_.setTitle("Tempo");
  tempo_slider_.setTooltip("Used when the host gives no tempo (the Standalone app)");
  tempo_slider_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
  tempo_attachment_ =
      std::make_unique<SliderAttachment>(proc_.parameters(), param_id::kTempo, tempo_slider_);
  tempo_slider_.setNumDecimalPlacesToDisplay(1);
  for (juce::Component* c : std::initializer_list<juce::Component*>{
           &lock_btn_, &fall_label_, &fall_box_, &tempo_label_, &tempo_slider_}) {
    addAndMakeVisible(c);
  }

  // B5.2's Dark paper switch is gone (the user: "remove dark paper"): white paper
  // only (D33 amended).
  // B5.5: the orbit trace (D33), on by default. Off lifts it; on again starts a new one.
  trace_btn_.setTitle("Orbit trace");
  trace_btn_.setTooltip("Each flight leaves a faint trace: a periodic orbit prints one figure, "
                        "a chaotic one a fog");
  trace_btn_.onClick = [this] { storeView(); };
  addAndMakeVisible(trace_btn_);

  // B2.7: the mapping panel. Every control is a host parameter, reachable by Tab and moved
  // by the arrow keys (Return opens a combo box's list).
  for (auto* h : {&pitch_header_, &notes_header_, &rhythm_header_}) {
    h->setFont(juce::FontOptions(17.0f, juce::Font::bold)); // B5.7: the group titles
    h->setBorderSize(juce::BorderSize<int>(0, 2, 0, 0));
    addAndMakeVisible(h);
  }
  pitch_header_.setText("Pitch", juce::dontSendNotification);
  notes_header_.setText("Notes", juce::dontSendNotification);
  rhythm_header_.setText("Rhythm", juce::dontSendNotification);
  setUpPanelBox(source_label_, source_box_, "Source", param_id::kPitchSource, source_attachment_,
                "Position: the note follows where a ball lands (the bands). Classic: each ball "
                "has its own note");
  setUpPanelSlider(root_label_, root_slider_, "Root", param_id::kRoot, root_attachment_,
                   "The note at the centre; type a number or a name (C3, F#4)");
  setUpPanelBox(scale_label_, scale_box_, "Scale", param_id::kScale, scale_attachment_,
                "The notes from the centre outward; Custom is the setup's own (all twelve unless "
                "the setup says otherwise)");
  setUpPanelSlider(range_label_, range_slider_, "Range", param_id::kRange, range_attachment_,
                   "Octaves from the centre to the field's edge");
  setUpPanelSlider(transpose_label_, transpose_slider_, "Transpose", param_id::kTranspose,
                   transpose_attachment_, "Semitones added to every Position note");
  setUpPanelBox(length_mode_label_, length_mode_box_, "Length", param_id::kNoteLength,
                length_mode_attachment_,
                "Fixed: the time below. Until next hit: to the ball's next hit. Air time: a "
                "share of the flight to its next hit");
  setUpPanelSlider(length_ms_label_, length_ms_slider_, "Fixed", param_id::kLengthMs,
                   length_ms_attachment_,
                   "Fixed note length; also used when a ball's next hit is not known");
  setUpPanelSlider(air_label_, air_slider_, "Air share", param_id::kAirPercent, air_attachment_,
                   "Air time: the share of the flight a note lasts");
  setUpPanelSlider(vel_min_label_, vel_min_slider_, "Vel min", param_id::kVelocityMin,
                   vel_min_attachment_, "Velocity of the softest hit");
  setUpPanelSlider(vel_max_label_, vel_max_slider_, "Vel max", param_id::kVelocityMax,
                   vel_max_attachment_, "Velocity of the hardest hit");
  setUpPanelSlider(vel_curve_label_, vel_curve_slider_, "Vel curve", param_id::kVelocityCurve,
                   vel_curve_attachment_, "0: linear; above 0 favours loud hits, below soft ones");
  setUpPanelBox(quantize_label_, quantize_box_, "Quantize", param_id::kQuantize,
                quantize_attachment_, "Delay each note to the next line of the host's beat grid");
  setUpPanelSlider(swing_label_, swing_slider_, "Swing", param_id::kSwing, swing_attachment_,
                   "Where every second grid line falls in its pair (50 %: straight)");
  length_ms_slider_.setNumDecimalPlacesToDisplay(0);
  air_slider_.setNumDecimalPlacesToDisplay(0);
  vel_curve_slider_.setNumDecimalPlacesToDisplay(2);
  swing_slider_.setNumDecimalPlacesToDisplay(1);

  // Keyboard: Tab runs through the toolbars, then the panel from top to bottom.
  setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
  for (auto* sl : {&gravity_slider_, &balls_slider_, &tempo_slider_}) {
    sl->setWantsKeyboardFocus(true);
  }
  {
    int order = 1;
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &trace_btn_, &play_btn_, &pause_btn_, &reset_btn_, &gravity_slider_,
             &balls_slider_, &follow_btn_, &restart_box_, &lock_btn_, &fall_box_,
             &tempo_slider_, &source_box_,
             &root_slider_, &scale_box_, &range_slider_, &transpose_slider_, &length_mode_box_,
             &length_ms_slider_, &air_slider_, &vel_min_slider_, &vel_max_slider_,
             &vel_curve_slider_, &quantize_box_, &swing_slider_}) {
      c->setExplicitFocusOrder(order++);
    }
  }

  // B5.7: the labels in the house type (the LookAndFeel sets the face; this, the size).
  for (auto* l : {&gravity_label_, &balls_label_, &restart_label_, &fall_label_, &tempo_label_,
                  &source_label_, &root_label_, &scale_label_, &range_label_, &transpose_label_,
                  &length_mode_label_, &length_ms_label_, &air_label_, &vel_min_label_,
                  &vel_max_label_, &vel_curve_label_, &quantize_label_, &swing_label_}) {
    l->setFont(juce::FontOptions(15.0f));
  }
  status_label_.setFont(juce::FontOptions(13.0f));
  // A click on a button, a switch or a list does not leave a focus ring behind (the site's
  // :focus-visible): only the keyboard moves the ring onto them. A clicked slider keeps
  // the focus, so its arrow keys go on working.
  for (juce::Component* c : std::initializer_list<juce::Component*>{
           &play_btn_, &pause_btn_, &reset_btn_, &follow_btn_, &restart_box_, &lock_btn_,
           &fall_box_, &trace_btn_, &source_box_, &scale_box_, &length_mode_box_,
           &quantize_box_}) {
    c->setMouseClickGrabsKeyboardFocus(false);
  }

  status_label_.setJustificationType(juce::Justification::centredLeft);
  status_label_.setText(
      "Edit: drag line ends / Bézier. Balls N=1..100 on line (individual ball drag off).",
      juce::dontSendNotification);

  applyView(proc_.viewPrefs()); // B5.7: as the setup was last seen
  calm_ = system_prefers_reduced_motion();
  setSize(kBaseWidth, kBaseHeight);
  // B5.2: the timer keeps the status line and the controls; the canvas moves at the
  // display's vertical blank, and only when something on it moved.
  overlay_playing_ = proc_.isPlaying();
  overlay_pitch_ = edit_setup_.pitch;
  startTimerHz(30);
  // Our own clock, not the vblank's: its time base is per display (B5.3 rakes in time).
  vblank_ = juce::VBlankAttachment(
      this, [this] { inkFrame(juce::Time::getMillisecondCounterHiRes() * 1.0e-3); });
}

BounceView::~BounceView() {
  play_btn_.removeListener(this);
  pause_btn_.removeListener(this);
  reset_btn_.removeListener(this);
  stopTimer();
}

namespace {
constexpr int kPanelWidth = 250; // B2.7
}

namespace {
constexpr int kHeaderHeight = 52; // B5.7
constexpr int kBodyTop = kHeaderHeight + 84; // the header, then the two toolbar rows
} // namespace

juce::Rectangle<int> BounceView::canvasBounds() const {
  return getLocalBounds()
      .withTrimmedTop(kBodyTop)
      .withTrimmedBottom(28)
      .withTrimmedRight(kPanelWidth)
      .reduced(8);
}

juce::Rectangle<int> BounceView::panelBounds() const {
  return getLocalBounds()
      .withTrimmedTop(kBodyTop)
      .withTrimmedBottom(28)
      .removeFromRight(kPanelWidth)
      .reduced(8);
}

void BounceView::setUpPanelSlider(
    juce::Label& label, juce::Slider& slider, const char* name, const char* param,
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>& attachment,
    const char* tooltip) {
  label.setText(name, juce::dontSendNotification);
  label.attachToComponent(&slider, true);
  slider.setSliderStyle(juce::Slider::LinearHorizontal);
  slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
  slider.setTitle(name);
  slider.setTooltip(tooltip);
  slider.setWantsKeyboardFocus(true);
  attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
      proc_.parameters(), param, slider);
  addAndMakeVisible(slider);
}

void BounceView::setUpPanelBox(
    juce::Label& label, juce::ComboBox& box, const char* name, const char* param,
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& attachment,
    const char* tooltip) {
  label.setText(name, juce::dontSendNotification);
  label.attachToComponent(&box, true);
  box.setTitle(name);
  box.setTooltip(tooltip);
  if (box.getNumItems() == 0) {
    if (auto* choice =
            dynamic_cast<juce::AudioParameterChoice*>(proc_.parameters().getParameter(param))) {
      box.addItemList(choice->choices, 1);
    }
  }
  attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
      proc_.parameters(), param, box);
  addAndMakeVisible(box);
}

void BounceView::worldToScreen(double wx, double wy, float& sx, float& sy) const {
  const auto r = canvasBounds().toFloat();
  const double u = (wx - vp_.x_min) / (vp_.x_max - vp_.x_min);
  const double v = (wy - vp_.y_min) / (vp_.y_max - vp_.y_min);
  sx = r.getX() + static_cast<float>(u) * r.getWidth();
  sy = r.getBottom() - static_cast<float>(v) * r.getHeight();
}

void BounceView::screenToWorld(float sx, float sy, double& wx, double& wy) const {
  const auto r = canvasBounds().toFloat();
  const double u = static_cast<double>((sx - r.getX()) / r.getWidth());
  const double v = static_cast<double>((r.getBottom() - sy) / r.getHeight());
  wx = vp_.x_min + u * (vp_.x_max - vp_.x_min);
  wy = vp_.y_min + v * (vp_.y_max - vp_.y_min);
}

double BounceView::curveCenterX() const {
  // Decision 26 / C-004-T4: fixed world x=0 (not domain midpoint).
  return curve_center_x(edit_setup_);
}

double BounceView::snapThresholdWorldX() const {
  const auto r = canvasBounds().toFloat();
  return snap_threshold_world_x(vp_.x_min, vp_.x_max, r.getWidth(), kCenterSnapPx);
}

double BounceView::snapThresholdWorldY() const {
  const auto r = canvasBounds().toFloat();
  return snap_threshold_world_y(vp_.y_min, vp_.y_max, r.getHeight(), kCenterSnapPx);
}

double BounceView::maybeSnapX(double wx) const {
  return maybe_snap_x(wx, curveCenterX(), snapThresholdWorldX());
}

void BounceView::syncFromParameters() {
  edit_setup_.pitch = proc_.pitchMap(); // B2.7: the zones follow the Pitch parameters
  const double g = proc_.gravity();
  if (edit_setup_.gravity != g) {
    edit_setup_.gravity = g;
    for (auto& b : edit_setup_.balls) {
      b.init.g = g;
    }
  }
  if (const int n = proc_.ballCount(); n != static_cast<int>(edit_setup_.balls.size())) {
    // The audio thread places the same balls (restart_with) at the next start, or at once
    // while stopped at t = 0.
    edit_setup_.line_count = n;
    regenerate_line_balls(edit_setup_);
  }
}

BounceView::HandleId BounceView::hitTestHandle(
    float mx, float my) const {
  HandleId best{};
  float best_d2 = kHitPx * kHitPx;

  if (!proc_.isPlaying()) {
    // Line endpoints (priority over Bézier when overlapping).
    const bounce::core::curve::Vec2 ends[2] = {edit_setup_.line_p0, edit_setup_.line_p1};
    for (int e = 0; e < 2; ++e) {
      float sx = 0.0f, sy = 0.0f;
      worldToScreen(ends[e].x, ends[e].y, sx, sy);
      const float dx = sx - mx;
      const float dy = sy - my;
      const float d2 = dx * dx + dy * dy;
      if (d2 <= best_d2) {
        best_d2 = d2;
        best = {};
        best.is_line_end = true;
        best.line_end = e;
      }
    }

    for (std::size_t si = 0; si < edit_setup_.curve.segments.size(); ++si) {
      const auto& seg = edit_setup_.curve.segments[si];
      for (int c = 0; c < 3; ++c) {
        float sx = 0.0f, sy = 0.0f;
        worldToScreen(seg.control[static_cast<std::size_t>(c)].x,
                      seg.control[static_cast<std::size_t>(c)].y, sx, sy);
        const float dx = sx - mx;
        const float dy = sy - my;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
          best_d2 = d2;
          best = {};
          best.segment = static_cast<int>(si);
          best.control = c;
        }
      }
    }
  }
  // Individual ball drag disabled in line mode (PACKET 125 interaction choice).
  return best;
}

void BounceView::applyDrag(HandleId id, double wx, double wy) {
  if (!id.valid()) {
    return;
  }
  if (id.is_line_end) {
    if (id.line_end == 0) {
      edit_setup_.line_p0.x = wx;
      edit_setup_.line_p0.y = wy;
    } else {
      edit_setup_.line_p1.x = wx;
      edit_setup_.line_p1.y = wy;
    }
    regenerate_line_balls(edit_setup_);
  } else {
    auto& seg = edit_setup_.curve.segments[static_cast<std::size_t>(id.segment)];
    seg.control[static_cast<std::size_t>(id.control)].x = wx;
    seg.control[static_cast<std::size_t>(id.control)].y = wy;
    // Keep C0 junctions shared.
    if (id.control == 2 && id.segment + 1 < static_cast<int>(edit_setup_.curve.segments.size())) {
      edit_setup_.curve.segments[static_cast<std::size_t>(id.segment + 1)].control[0] =
          seg.control[2];
    }
    if (id.control == 0 && id.segment > 0) {
      edit_setup_.curve.segments[static_cast<std::size_t>(id.segment - 1)].control[2] =
          seg.control[0];
    }
  }
  sync_shared_controls(edit_setup_);
  recompute_domain(edit_setup_);
  proc_.setSetup(edit_setup_);
}

void BounceView::paint(juce::Graphics& g) {
  // B5.7: the whole editor is paper; the canvas is the ink canvas (an opaque child) and the
  // overlays come after the children.
  g.fillAll(look_.paperColour());
  paintHeader(g);
  // The mapping panel's groups, each over a faint rule of grains.
  g.setColour(look_.inkColour(0.35f));
  for (const auto* h : {&pitch_header_, &notes_header_, &rhythm_header_}) {
    const auto r = h->getBounds().toFloat();
    for (float x = r.getX() + 2.0f; x < r.getRight(); x += 2.5f) {
      g.fillEllipse(x, r.getBottom() - 2.0f, 1.0f, 1.0f);
    }
  }
}

// B5.7: as the site's header (cuicui-instruments.com): the name large in IM Fell, the beta
// mark in a thin box, the house's name in italic after it. The switches sit on the right.
void BounceView::paintHeader(juce::Graphics& g) const {
  const auto ink = look_.inkColour();
  const float base = 40.0f; // the baseline of the name
  float x = 20.0f;
  const auto name = InkLookAndFeel::brand(38.0f); // the name keeps the site's IM Fell
  g.setColour(ink);
  g.setFont(name);
  g.drawSingleLineText("Bounce", static_cast<int>(x), static_cast<int>(base));
  x += juce::GlyphArrangement::getStringWidth(name, "Bounce") + 9.0f;

  const auto beta = InkLookAndFeel::brand(14.0f, true);
  const float bw = juce::GlyphArrangement::getStringWidth(beta, "beta") + 14.0f;
  const juce::Rectangle<float> badge(x, base - 24.0f, bw, 17.0f);
  g.drawRoundedRectangle(badge, 3.0f, 1.0f);
  g.setFont(beta);
  g.drawText("beta", badge.translated(0.0f, -0.5f), juce::Justification::centred, false);
  x += bw + 22.0f;

  g.setColour(ink.withAlpha(0.75f));
  g.setFont(InkLookAndFeel::brand(21.0f, true));
  g.drawSingleLineText("Cuicui Instruments", static_cast<int>(x), static_cast<int>(base));
}

juce::Colour BounceView::overlayInk(float alpha) const {
  const auto& c = ink::paper_style(ink_canvas_.paper()).ink;
  return juce::Colour(c.r, c.g, c.b).withAlpha(alpha);
}

// B5.2: what is drawn over the paper, in the paper's ink: the zones, the centre guide, the
// snap guides, the handles while editing, and the canvas's frame. The line and the balls are
// grains in the ink canvas.
void BounceView::paintOverChildren(juce::Graphics& g) {
  const auto canvas = canvasBounds();
  if (!g.clipRegionIntersects(canvas)) {
    return; // a control repainted elsewhere
  }
  const juce::Graphics::ScopedSaveState saved(g);
  g.reduceClipRegion(canvas);
  const auto paper = ink_canvas_.paper();
  const auto accent = accent_for(paper);

  // What changes only with the Pitch settings, the paper or the size (the zones and their
  // names, the centre guide, the frame) is drawn once into an image at the canvas's density;
  // each frame then costs one blit, not dozens of fills and texts.
  {
    const double k = ink_canvas_.density();
    const StaticOverlayKey key{edit_setup_.pitch, paper, canvas.getWidth(), canvas.getHeight(), k};
    if (!static_overlay_.isValid() || !(key == static_overlay_key_)) {
      static_overlay_key_ = key;
      static_overlay_ = juce::Image(juce::Image::ARGB,
                                    std::max(1, static_cast<int>(std::lround(canvas.getWidth() * k))),
                                    std::max(1, static_cast<int>(std::lround(canvas.getHeight() * k))),
                                    true, juce::NativeImageType());
      juce::Graphics og(static_overlay_);
      og.addTransform(juce::AffineTransform::translation(static_cast<float>(-canvas.getX()),
                                                         static_cast<float>(-canvas.getY()))
                          .scaled(static_cast<float>(k)));
      paintStaticOverlay(og);
    }
    g.drawImage(static_overlay_, canvas.toFloat());
  }

  // Optional peer-snap feedback guides (C-004-T4).
  if (peer_snap_active_) {
    g.setColour(accent.withAlpha(0.6f));
    if (peer_snap_show_y_) {
      float sx0 = 0.0f, sy = 0.0f, sx1 = 0.0f, sy_unused = 0.0f;
      worldToScreen(vp_.x_min, peer_snap_guide_y_, sx0, sy);
      worldToScreen(vp_.x_max, peer_snap_guide_y_, sx1, sy_unused);
      g.drawLine(sx0, sy, sx1, sy, 1.0f);
    }
    if (peer_snap_show_x_) {
      float sx = 0.0f, sy0 = 0.0f, sy1 = 0.0f, sx_unused = 0.0f;
      worldToScreen(peer_snap_guide_x_, vp_.y_min, sx, sy0);
      worldToScreen(peer_snap_guide_x_, vp_.y_max, sx_unused, sy1);
      g.drawLine(sx, sy0, sx, sy1, 1.0f);
    }
  }

  // Handles (edit mode): paper-filled rings, as in the style studies. The ball line and its
  // ends in the accent and larger; the line's Bézier handles in ink.
  if (!proc_.isPlaying()) {
    const auto ring = [&](float x, float y, float r, juce::Colour c, float w) {
      g.setColour(paper_colour(paper));
      g.fillEllipse(x - r, y - r, 2.0f * r, 2.0f * r);
      g.setColour(c);
      g.drawEllipse(x - r, y - r, 2.0f * r, 2.0f * r, w);
    };
    {
      float x0, y0, x1, y1;
      worldToScreen(edit_setup_.line_p0.x, edit_setup_.line_p0.y, x0, y0);
      worldToScreen(edit_setup_.line_p1.x, edit_setup_.line_p1.y, x1, y1);
      g.setColour(accent.withAlpha(0.7f));
      // One dashed path filled once (B5.3: drawDashedLine fills each dash on its own, about
      // 140 fills across the canvas, in every frame of a drag).
      const float dashes[] = {4.0f, 3.0f};
      juce::Path ball_line;
      ball_line.startNewSubPath(x0, y0);
      ball_line.lineTo(x1, y1);
      juce::PathStrokeType(1.2f).createDashedStroke(ball_line, ball_line, dashes, 2);
      g.fillPath(ball_line);
      ring(x0, y0, 6.0f, accent, 1.8f);
      ring(x1, y1, 6.0f, accent, 1.8f);
    }
    for (const auto& seg : edit_setup_.curve.segments) {
      // Control polygon.
      float x0, y0, x1, y1, x2, y2;
      worldToScreen(seg.control[0].x, seg.control[0].y, x0, y0);
      worldToScreen(seg.control[1].x, seg.control[1].y, x1, y1);
      worldToScreen(seg.control[2].x, seg.control[2].y, x2, y2);
      g.setColour(overlayInk(0.25f));
      g.drawLine(x0, y0, x1, y1, 1.0f);
      g.drawLine(x1, y1, x2, y2, 1.0f);
    }
    for (const auto& seg : edit_setup_.curve.segments) {
      for (int c = 0; c < 3; ++c) {
        float sx = 0.0f, sy = 0.0f;
        worldToScreen(seg.control[static_cast<std::size_t>(c)].x,
                      seg.control[static_cast<std::size_t>(c)].y, sx, sy);
        ring(sx, sy, 5.0f, overlayInk(0.8f), 1.2f);
      }
    }
  }

}

// B5.2: the overlays that stay put while the balls run, drawn into static_overlay_.
void BounceView::paintStaticOverlay(juce::Graphics& g) const {
  const auto canvas = canvasBounds();
  paintPitchZones(g);

  // Center-X align guide (thin vertical clip at fixed world x=0).
  {
    const double xc = curveCenterX();
    float sx = 0.0f, sy_unused = 0.0f;
    worldToScreen(xc, 0.0, sx, sy_unused);
    g.setColour(overlayInk(0.3f));
    g.drawLine(sx, static_cast<float>(canvas.getY()), sx,
               static_cast<float>(canvas.getBottom()), 1.0f);
  }

  g.setColour(overlayInk(0.5f));
  g.drawRect(canvas, 1);
}

// B5.2: the ink canvas's frame: the balls where the audio thread last put them (B1.1), or
// their start positions until it shows the program Play just started, and the line.
InkCanvas::FrameStats BounceView::inkFrame(double now) {
  const auto& shown = proc_.pullDisplay();
  const bool live = proc_.isPlaying() && proc_.displayIsCurrent();
  const int n = std::clamp(live ? shown.ball_count : static_cast<int>(edit_setup_.balls.size()),
                           0, static_cast<int>(spots_.size()));
  for (int i = 0; i < n; ++i) {
    auto& spot = spots_[static_cast<std::size_t>(i)];
    if (live) {
      const auto& pose = shown.poses[static_cast<std::size_t>(i)];
      spot = {pose.pos.x, pose.pos.y, pose.settled};
    } else {
      const auto& init = edit_setup_.balls[static_cast<std::size_t>(i)].init;
      spot = {init.x0, init.y0, false};
    }
  }
  // B5.4: the hits since the last frame. Only those of the program shown, and recent
  // (a closed editor leaves a backlog, or the hits of a run that has since restarted).
  int n_strikes = 0;
  for (;;) {
    const int got = proc_.pullHits(hit_marks_.data(), static_cast<int>(hit_marks_.size()));
    for (int i = 0; i < got; ++i) {
      const HitMark& h = hit_marks_[static_cast<std::size_t>(i)];
      if (!live || h.serial != shown.serial || !(std::abs(h.t - shown.play_time) <= 0.5) ||
          n_strikes >= static_cast<int>(strikes_.size())) {
        continue;
      }
      const auto seed = static_cast<std::uint32_t>(h.seq) * 2654435761u ^
                        static_cast<std::uint32_t>(h.ball) * 40503u ^
                        static_cast<std::uint32_t>(h.serial);
      strikes_[static_cast<std::size_t>(n_strikes++)] = {
          h.x, h.y, h.nx, h.ny, h.speed, shown.gravity, seed, h.ball, h.t};
    }
    if (got < static_cast<int>(hit_marks_.size())) {
      break;
    }
  }
  // B5.5: how the balls run, for the orbit trace. A new program starts a new trace; the
  // host's restarts (its loops, N-bar sections) replay the same paths over it.
  ink::Motion motion;
  motion.live = live;
  motion.run = shown.serial;
  motion.leg = shown.restarts;
  motion.t = shown.play_time;
  motion.gravity = shown.gravity;
  motion.trace = trace_btn_.getToggleState();
  // B5.6: a hit lights its zone's stretches of the line (Position source only: in Classic
  // the note follows the ball, not the place).
  {
    const PitchMap m = sanitized(edit_setup_.pitch);
    ink::Zones zones;
    if (zone_glow_ && m.source == PitchSource::Position) {
      zones.count = zone_count(m);
      zones.half_width = m.field_half_width;
    }
    ink_canvas_.setZones(zones);
  }
  const ink::View world{vp_.x_min, vp_.x_max, vp_.y_min, vp_.y_max};
  // B5.7: with reduced motion the bank jumps to its new shape and dust lies where it lands.
  const auto st = ink_canvas_.frame(world, edit_setup_.curve, spots_.data(), n, now, calm_,
                                    strikes_.data(), n_strikes, &motion);
  if (st.changed) {
    // This thread's share of a frame: stamping, the tiles, and the last paint of the image.
    const double ms = st.update_ms + st.flush_ms + ink_canvas_.lastPaintMs();
    ink_ms_sum_ += ms;
    ink_ms_worst_ = std::max(ink_ms_worst_, ms);
    if (++ink_frames_ == 60) {
      ink_stats_ = "  ink " + juce::String(ink_ms_sum_ / ink_frames_, 2) + " ms/frame (worst " +
                   juce::String(ink_ms_worst_, 2) + ", " + juce::String(ink_canvas_.density(), 2) +
                   "x)";
      ink_frames_ = 0;
      ink_ms_sum_ = 0.0;
      ink_ms_worst_ = 0.0;
    }
  }
  return st;
}

// B2.2: the Position zones (PITCH_MAP.md), mirrored about x = 0, zone z from
// zone_lower_bound(z) to zone_lower_bound(z + 1) on each side (the same edges the audio
// thread uses); the top zone runs on past the field's edge, as it sounds. B5.6 (D33): no
// bands on the paper any more; a hit lights its zone's stretches of the line itself
// (ink_glow.hpp). What stays is each zone's note name along the bottom, where it fits (else
// only on the Root's octaves).
void BounceView::paintPitchZones(juce::Graphics& g) const {
  const PitchMap m = sanitized(edit_setup_.pitch);
  if (m.source != PitchSource::Position) {
    return; // Classic: the note follows the ball, not the place
  }
  const auto canvas = canvasBounds().toFloat();
  const int n = zone_count(m);
  const int k = notes_per_octave(scale_mask(m));
  const double w = m.field_half_width;
  const float bottom = canvas.getBottom() - 1.0f;
  const float label_h = 16.0f;
  g.setFont(InkLookAndFeel::type(12.0f)); // B5.7: the controls' type

  auto screen_x = [&](double wx) {
    float sx = 0.0f, sy = 0.0f;
    worldToScreen(wx, 0.0, sx, sy);
    return std::clamp(sx, canvas.getX(), canvas.getRight());
  };

  for (int z = 0; z < n; ++z) {
    const double lo = zone_lower_bound(w, n, z);
    const double hi = z + 1 < n ? zone_lower_bound(w, n, z + 1)
                                : std::max({w, std::abs(vp_.x_min), std::abs(vp_.x_max)});
    const bool octave = z % k == 0;
    const auto name = note_name(zone_pitch(m, z));
    const juce::String label(name.c_str());

    for (int side = 0; side < 2; ++side) {
      if (z == 0 && side == 1) {
        break; // the centre zone is one stretch across x = 0
      }
      const double a = z == 0 ? -hi : (side == 0 ? lo : -hi);
      const double b = z == 0 ? hi : (side == 0 ? hi : -lo);
      const float x0 = screen_x(a);
      const float x1 = screen_x(b);
      if (x1 - x0 <= 0.0f) {
        continue;
      }
      const float text_w = static_cast<float>(label.length()) * 7.0f + 4.0f;
      if (x1 - x0 >= text_w || (octave && text_w <= 40.0f)) {
        g.setColour(overlayInk(octave ? 0.8f : 0.53f));
        const float box_w = std::max(x1 - x0, text_w);
        g.drawText(label,
                   juce::Rectangle<float>(0.5f * (x0 + x1 - box_w), bottom - label_h, box_w,
                                          label_h),
                   juce::Justification::centred, false);
      }
    }
  }
}

void BounceView::resized() {
  // B5.7: the header: the switches at its right end.
  {
    auto head = getLocalBounds().removeFromTop(kHeaderHeight).reduced(14, 12);
    trace_btn_.setBounds(head.removeFromRight(122)); // B5.5
  }
  auto top = getLocalBounds().withTrimmedTop(kHeaderHeight).removeFromTop(48).reduced(8, 6);
  play_btn_.setBounds(top.removeFromLeft(72));
  top.removeFromLeft(6);
  pause_btn_.setBounds(top.removeFromLeft(72));
  top.removeFromLeft(6);
  reset_btn_.setBounds(top.removeFromLeft(72));
  top.removeFromLeft(16);
  gravity_label_.setBounds(top.removeFromLeft(58));
  gravity_slider_.setBounds(top.removeFromLeft(show_transport_ ? 150 : 200));
  top.removeFromLeft(12);
  balls_label_.setBounds(top.removeFromLeft(42));
  balls_slider_.setBounds(top.removeFromLeft(show_transport_ ? 150 : 200));
  if (show_transport_) {
    top.removeFromLeft(12);
    follow_btn_.setBounds(top.removeFromLeft(100));
    top.removeFromLeft(4);
    restart_label_.setBounds(top.removeFromLeft(54));
    restart_box_.setBounds(top.removeFromLeft(90).withSizeKeepingCentre(90, 24));
  }

  // B2.6: the tempo row.
  auto row = getLocalBounds().withTrimmedTop(kHeaderHeight + 44).removeFromTop(40).reduced(8, 6);
  lock_btn_.setBounds(row.removeFromLeft(110));
  row.removeFromLeft(4);
  fall_label_.setBounds(row.removeFromLeft(34));
  fall_box_.setBounds(row.removeFromLeft(96).withSizeKeepingCentre(96, 24));
  row.removeFromLeft(16);
  tempo_label_.setBounds(row.removeFromLeft(50));
  tempo_slider_.setBounds(row.removeFromLeft(200));

  ink_canvas_.setBounds(canvasBounds()); // B5.2

  // B2.7: the mapping panel; each label sits left of its control (attachToComponent).
  auto panel = panelBounds();
  constexpr int kLabelW = 72;
  constexpr int kRowH = 28;
  auto header = [&](juce::Label& h) {
    h.setBounds(panel.removeFromTop(22));
  };
  auto line = [&](juce::Component& c) {
    auto r = panel.removeFromTop(kRowH).withTrimmedLeft(kLabelW).reduced(0, 2);
    c.setBounds(r);
  };
  header(pitch_header_);
  line(source_box_);
  line(root_slider_);
  line(scale_box_);
  line(range_slider_);
  line(transpose_slider_);
  panel.removeFromTop(10);
  header(notes_header_);
  line(length_mode_box_);
  line(length_ms_slider_);
  line(air_slider_);
  line(vel_min_slider_);
  line(vel_max_slider_);
  line(vel_curve_slider_);
  panel.removeFromTop(10);
  header(rhythm_header_);
  line(quantize_box_);
  line(swing_slider_);

  auto bottom = getLocalBounds().removeFromBottom(26).reduced(8, 2);
  status_label_.setBounds(bottom);
}

void BounceView::mouseDown(const juce::MouseEvent& e) {
  if (proc_.isPlaying()) {
    return;
  }
  drag_ = hitTestHandle(static_cast<float>(e.x), static_cast<float>(e.y));
}

void BounceView::mouseDrag(const juce::MouseEvent& e) {
  if (!drag_.valid() || proc_.isPlaying()) {
    return;
  }
  double wx = 0.0, wy = 0.0;
  screenToWorld(static_cast<float>(e.x), static_cast<float>(e.y), wx, wy);
  const double wx_before = wx;
  const double wy_before = wy;
  peer_snap_active_ = false;
  peer_snap_show_y_ = false;
  peer_snap_show_x_ = false;

  // Peer snaps (C-004-T4 Bézier; C-004-T5 line ends): same Y / same X / mirror −X / center.
  std::vector<bounce::core::curve::Vec2> peers;
  if (drag_.is_line_end) {
    peers.push_back(drag_.line_end == 0 ? edit_setup_.line_p1 : edit_setup_.line_p0);
  } else {
    peers = collect_bezier_peers(edit_setup_, drag_.segment, drag_.control);
  }
  const auto snap =
      apply_curve_peer_snaps(wx, wy, peers, snapThresholdWorldX(), snapThresholdWorldY());
  wx = snap.x;
  wy = snap.y;
  snapped_last_drag_ = (std::abs(wx - wx_before) > 0.0) || (std::abs(wy - wy_before) > 0.0);
  peer_snap_active_ = snap.snapped_x || snap.snapped_y;
  peer_snap_show_y_ = snap.snapped_y;
  peer_snap_show_x_ = snap.snapped_x && !snap.snapped_center; // center already has main guide
  peer_snap_guide_y_ = snap.guide_y;
  peer_snap_guide_x_ = snap.guide_x;
  if (snapped_last_drag_) {
    DBG("C-004-T5 peer: before=(" << wx_before << "," << wy_before << ") after=(" << wx << ","
                                  << wy << ") x_center=" << curveCenterX()
                                  << " thr_x=" << snapThresholdWorldX()
                                  << " thr_y=" << snapThresholdWorldY()
                                  << (drag_.is_line_end ? " line_end" : " bezier")
                                  << (snap.snapped_same_x ? " same_x" : "")
                                  << (snap.snapped_mirror ? " mirror" : "")
                                  << (snap.snapped_center ? " center" : "")
                                  << (snap.snapped_y ? " same_y" : ""));
  }
  applyDrag(drag_, wx, wy);
  repaint(canvasBounds()); // the handles and guides; the line's grains follow at the next frame
}

void BounceView::mouseUp(const juce::MouseEvent&) {
  drag_ = {};
  peer_snap_active_ = false;
  peer_snap_show_y_ = false;
  peer_snap_show_x_ = false;
  repaint(canvasBounds());
}

void BounceView::timerCallback() {
  // The host restored a state (B1.2): show and edit the restored setup.
  if (const auto serial = proc_.setupSerial(); serial != seen_setup_serial_) {
    seen_setup_serial_ = serial;
    edit_setup_ = proc_.getSetup();
    drag_ = {};
    peer_snap_active_ = false;
    applyView(edit_setup_.view); // B5.7: the restored trace and size
    if (onViewRestored) {
      onViewRestored(edit_setup_.view);
    }
    repaint(canvasBounds());
  }
  // B5.7: the system's reduced motion, about once a second (the timer runs at 30 Hz).
  if (!calm_fixed_ && ++calm_poll_ >= 30) {
    calm_poll_ = 0;
    calm_ = system_prefers_reduced_motion();
  }
  syncFromParameters();
  // B5.2: the overlays are repainted when what they show changes (the handles come and go
  // with play; the zones follow the Pitch settings). The canvas repaints its own tiles.
  if (proc_.isPlaying() != overlay_playing_ || !(edit_setup_.pitch == overlay_pitch_)) {
    overlay_playing_ = proc_.isPlaying();
    overlay_pitch_ = edit_setup_.pitch;
    repaint(canvasBounds());
  }
  playing_local_ = proc_.isPlaying();
  const auto& shown = proc_.pullDisplay();

  // Nothing changes without a visible reason: a ball count set while running waits for
  // the next Play (or the host's next start or restart), and says so.
  juce::String waiting;
  if (proc_.isPlaying() && proc_.displayIsCurrent() && shown.running &&
      shown.ball_count != edit_setup_.line_count) {
    waiting = "  (Balls " + juce::String(edit_setup_.line_count) +
              (shown.host_in_charge ? " from the next restart)" : " from the next Play)");
  }
  // B1.4: who drives the balls. While the host does, Play and Pause are not used.
  juce::String transport;
  if (shown.host_in_charge) {
    transport = shown.host_playing
                    ? "  host: playing, bar " + juce::String(shown.host_bar)
                    : "  host: stopped (start the host to play)";
    if (const int bars = proc_.restartBars(); bars > 0) {
      transport += ", restart every " + juce::String(bars) + (bars == 1 ? " bar" : " bars");
    }
  }
  // B2.6: the tempo in use; while the lock is on, the gravity it sets (or why it cannot).
  juce::String tempo = "  " + juce::String(shown.bpm, 1) + " BPM" +
                       (shown.bpm_from_host ? " (host)" : "");
  if (shown.lock_on) {
    tempo += shown.lock_active
                 ? "  locked: g=" + juce::String(shown.gravity, 2)
                 : "  lock off: no line under the ball line at the centre";
  }
  // B2.7: what does not apply now is greyed (it keeps its value): Root, Scale, Range and
  // Transpose in Classic; Air share outside Air time; Swing without a quantize grid.
  {
    const PitchMap pm = proc_.pitchMap();
    const bool position = pm.source == PitchSource::Position;
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &root_slider_, &scale_box_, &range_slider_, &transpose_slider_}) {
      c->setEnabled(position);
    }
    const auto* mode = proc_.parameters().getParameter(param_id::kNoteLength);
    air_slider_.setEnabled(mode != nullptr &&
                           static_cast<int>(std::lround(mode->convertFrom0to1(
                               mode->getValue()))) == static_cast<int>(LengthMode::AirTime));
    swing_slider_.setEnabled(quantize_box_.getSelectedItemIndex() > 0);
  }
  tempo_slider_.setEnabled(!shown.bpm_from_host);
  gravity_slider_.setEnabled(!shown.lock_active);
  play_btn_.setEnabled(!shown.host_in_charge);
  pause_btn_.setEnabled(!shown.host_in_charge);
  status_label_.setText(
      "t=" + juce::String(shown.play_time, 3) + "s  collisions=" +
          juce::String(shown.collision_count) + "  N=" + juce::String(shown.running ? shown.ball_count : edit_setup_.line_count) +
          (shown.lock_active ? juce::String() : "  g=" + juce::String(edit_setup_.gravity, 2)) +
          (proc_.isPlaying() ? "  [PLAY MIDI]" : "  [EDIT line]") + tempo + transport + waiting +
          ink_stats_,
      juce::dontSendNotification);
}

void BounceView::buttonClicked(juce::Button* b) {
  // B1.3: Play and Pause set the Run parameter (a host sees and can record them).
  if (b == &play_btn_) {
    proc_.play();
    playing_local_ = false;
  } else if (b == &pause_btn_) {
    proc_.pause();
    playing_local_ = false;
  } else if (b == &reset_btn_) {
    proc_.resetPlay();
    playing_local_ = false;
    edit_setup_ = proc_.getSetup();
  }
  repaint();
}

// B5.7: the Orbit trace switch as the setup's view says.
void BounceView::applyView(const ViewPrefs& view) {
  trace_btn_.setToggleState(view.orbit_trace, juce::dontSendNotification);
}

void BounceView::storeView() {
  ViewPrefs v = proc_.viewPrefs();
  v.orbit_trace = trace_btn_.getToggleState();
  proc_.setViewPrefs(v);
}

// ---- the editor ---------------------------------------------------------------------------

BounceAudioProcessorEditor::BounceAudioProcessorEditor(BounceAudioProcessor& p)
    : AudioProcessorEditor(&p), proc_(p), view_(p, look_) {
  const double saved_scale = proc_.viewPrefs().scale; // before the limits resize us
  setOpaque(true);
  addAndMakeVisible(view_);
  setLookAndFeel(&look_); // after the view is a child: its controls take it at once
  view_.onViewRestored = [this](const ViewPrefs& v) { setScale(v.scale); };
  // B5.7: resizable from 0.75 to 2 times the base size, in its proportions.
  constexpr double w = BounceView::kBaseWidth;
  constexpr double h = BounceView::kBaseHeight;
  setResizeLimits(static_cast<int>(std::lround(w * kMinViewScale)),
                  static_cast<int>(std::lround(h * kMinViewScale)),
                  static_cast<int>(std::lround(w * kMaxViewScale)),
                  static_cast<int>(std::lround(h * kMaxViewScale)));
  if (auto* c = getConstrainer()) {
    c->setFixedAspectRatio(w / h);
  }
  setResizable(true, true);
  setScale(saved_scale);
  sizing_done_ = true; // from now on a new size is the user's (or the host's): saved
}

BounceAudioProcessorEditor::~BounceAudioProcessorEditor() { setLookAndFeel(nullptr); }

void BounceAudioProcessorEditor::setScale(double scale) {
  scale = std::clamp(std::isfinite(scale) ? scale : 1.0, kMinViewScale, kMaxViewScale);
  setSize(static_cast<int>(std::lround(BounceView::kBaseWidth * scale)),
          static_cast<int>(std::lround(BounceView::kBaseHeight * scale)));
}

void BounceAudioProcessorEditor::paint(juce::Graphics& g) { g.fillAll(look_.paperColour()); }

void BounceAudioProcessorEditor::resized() {
  // The view keeps its base size and is scaled to fit the editor (the constrainer keeps the
  // proportions; a host that sizes the window its own way gets the view fitted inside).
  const double sx = static_cast<double>(getWidth()) / BounceView::kBaseWidth;
  const double sy = static_cast<double>(getHeight()) / BounceView::kBaseHeight;
  scale_ = std::clamp(std::min(sx, sy), 0.25, 4.0);
  view_.setBounds(0, 0, BounceView::kBaseWidth, BounceView::kBaseHeight);
  view_.setTransform(juce::AffineTransform::scale(static_cast<float>(scale_)));
  if (!sizing_done_) {
    return; // the constructor's own sizing (the limits, then the saved size)
  }
  ViewPrefs v = proc_.viewPrefs();
  const double saved = std::clamp(scale_, kMinViewScale, kMaxViewScale);
  if (!(std::abs(v.scale - saved) <= 0.0)) { // any change, bit for bit (no -Wfloat-equal)
    v.scale = saved;
    proc_.setViewPrefs(v);
  }
}

} // namespace bounce::plugin
