// SPDX-License-Identifier: GPL-3.0-only
#include "ink_parts.hpp"

#include <algorithm>
#include <cmath>

namespace bounce::plugin {

namespace {

// Bit-for-bit equality without -Wfloat-equal.
bool same(float a, float b) { return !(a < b) && !(b < a); }

float textWidth(const juce::Font& f, const juce::String& s) {
  return juce::GlyphArrangement::getStringWidth(InkLookAndFeel::forText(f, s), s);
}

// 1 at `wall`, 0 `span` seconds later.
float fade(double now, double wall, double span) {
  return static_cast<float>(std::clamp(1.0 - (now - wall) / span, 0.0, 1.0));
}

// A ring as the canvas's handles: paper inside, ink around.
void ring(juce::Graphics& g, float x, float y, float r, juce::Colour paper, juce::Colour ink,
          float width = 1.3f) {
  g.setColour(paper);
  g.fillEllipse(x - r, y - r, 2.0f * r, 2.0f * r);
  g.setColour(ink);
  g.drawEllipse(x - r, y - r, 2.0f * r, 2.0f * r, width);
}

void dot(juce::Graphics& g, float x, float y, float r) {
  g.fillEllipse(x - r, y - r, 2.0f * r, 2.0f * r);
}

// For screen readers: a value read and set as text.
class TextValue final : public juce::AccessibilityTextValueInterface {
public:
  TextValue(std::function<juce::String()> get, std::function<void(const juce::String&)> set)
      : get_(std::move(get)), set_(std::move(set)) {}
  bool isReadOnly() const override { return false; }
  juce::String getCurrentValueAsString() const override { return get_(); }
  void setValueAsString(const juce::String& s) override { set_(s); }

private:
  std::function<juce::String()> get_;
  std::function<void(const juce::String&)> set_;
};

} // namespace

// ---- HitFeed ------------------------------------------------------------------------------

void HitFeed::push(const PartHit& h) noexcept {
  ring_[static_cast<std::size_t>(head_)] = h;
  head_ = (head_ + 1) % kCapacity;
  count_ = std::min(count_ + 1, kCapacity);
}

const PartHit& HitFeed::operator[](int i) const noexcept {
  const int at = ((head_ - count_ + i) % kCapacity + kCapacity) % kCapacity;
  return ring_[static_cast<std::size_t>(at)];
}

double HitFeed::newestWall() const noexcept {
  return count_ > 0 ? (*this)[count_ - 1].wall : -1e300;
}

// ---- ParamLink ----------------------------------------------------------------------------

float ParamLink::get() const { return p_->convertFrom0to1(p_->getValue()); }

void ParamLink::begin() {
  if (!active_) {
    edited_ = false;
    if (!local_) {
      p_->beginChangeGesture();
    }
    active_ = true;
  }
}

void ParamLink::set(float v) {
  const auto& r = p_->getNormalisableRange();
  if (!std::isfinite(v)) {
    return;
  }
  v = r.snapToLegalValue(std::clamp(v, r.start, r.end));
  const float n = p_->convertTo0to1(v);
  if (local_) {
    edited_ = true;
    local_(v, false);
  } else if (!same(n, p_->getValue())) {
    p_->setValueNotifyingHost(n);
  }
}

void ParamLink::end() {
  if (active_) {
    if (!local_) {
      p_->endChangeGesture();
    } else if (edited_) {
      local_(get(), true);
    }
    active_ = false;
  }
}

void ParamLink::setOnce(float v) {
  begin();
  set(v);
  end();
}

// ---- ImageCache ---------------------------------------------------------------------------

void ImageCache::drawTo(juce::Graphics& g) const {
  if (!image_.isValid() || !(scale_ > 0.0f)) {
    return;
  }
  // One image pixel to one device pixel: nothing to resample (the nearest pixel keeps the
  // text sharp where the area does not start on a device pixel). Images take the context's
  // opacity: the image's own alpha only.
  g.setOpacity(1.0f);
  g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
  g.drawImageTransformed(image_, juce::AffineTransform::scale(1.0f / scale_)
                                     .translated(static_cast<float>(area_.getX()),
                                                 static_cast<float>(area_.getY())));
}

// ---- InkPart ------------------------------------------------------------------------------

InkPart::InkPart(const InkLookAndFeel& look, const PartContext& ctx) : look_(look), ctx_(ctx) {
  setOpaque(false);
  setPaintingIsUnclipped(true); // B1.9: it draws only its images, inside its bounds
}

void InkPart::paint(juce::Graphics& g) {
  const auto area = getLocalBounds();
  const auto key = LookKey().add(still_serial_).add(stillKey()).value();
  const auto ground = drawing_ ? look_.paperColour() : juce::Colours::transparentBlack;
  if (still_.update(g, area, key, ground, [this](juce::Graphics& sg) { paintStill(sg); })) {
    ++still_draws_;
  }
  still_.drawTo(g);
  // The moving marks are drawn as they are: composed into an image they cost the message
  // thread more (hundreds of dots rasterized at every tick) than AppKit's replay of them
  // (B1.9, measured; L-73).
  paintMoving(g);
}

juce::Colour InkPart::ink(float alpha) const {
  return look_.inkColour(alpha * (isEnabled() ? 1.0f : 0.38f));
}

juce::Font InkPart::font(float height, bool bold) {
  return InkLookAndFeel::type(height, bold ? juce::Font::bold : juce::Font::plain);
}

void InkPart::focusRing(juce::Graphics& g, juce::Rectangle<float> r) const {
  g.setColour(accent());
  g.drawRoundedRectangle(r, 3.0f, 2.0f);
}

// ---- WordChoice ---------------------------------------------------------------------------

WordChoice::WordChoice(const InkLookAndFeel& look, const PartContext& ctx,
                       const juce::String& title, juce::StringArray words,
                       std::function<int()> get, std::function<void(int)> pick, float height)
    : InkPart(look, ctx), words_(std::move(words)), get_(std::move(get)),
      pick_(std::move(pick)), height_(height) {
  // The words' places, measured once: text measuring is what a paint would otherwise cost.
  const auto f = font(height_);
  const float pad = 2.0f * std::round(height_ * 0.34f);
  edges_.push_back(0.0f);
  for (const auto& w : words_) {
    edges_.push_back(edges_.back() + textWidth(f, w) + pad);
  }
  setTitle(title);
  setWantsKeyboardFocus(true);
  setMouseClickGrabsKeyboardFocus(false); // the ring is the keyboard's (the site's :focus-visible)
  shown_ = get_();
}

std::unique_ptr<WordChoice> WordChoice::onChoice(const InkLookAndFeel& look,
                                                 const PartContext& ctx,
                                                 const juce::String& title, ParamLink& link,
                                                 juce::StringArray words, float height) {
  auto* l = &link;
  auto w = std::make_unique<WordChoice>(
      look, ctx, title, std::move(words),
      [l] { return static_cast<int>(std::lround(l->get())); },
      [l](int i) { l->setOnce(static_cast<float>(i)); }, height);
  w->getProperties().set("param", link.param().getParameterID());
  return w;
}

float WordChoice::wordW(int i) const {
  return edges_[static_cast<std::size_t>(i + 1)] - edges_[static_cast<std::size_t>(i)];
}

float WordChoice::wordX(int i) const { return edges_[static_cast<std::size_t>(i)]; }

int WordChoice::idealWidth() const {
  return static_cast<int>(std::ceil(wordX(words_.size())));
}

int WordChoice::wordAt(float x) const {
  for (int i = 0; i < words_.size(); ++i) {
    if (x < edges_[static_cast<std::size_t>(i + 1)]) {
      return i;
    }
  }
  return words_.size() - 1;
}

void WordChoice::refresh() {
  const int s = get_();
  if (s != shown_) {
    shown_ = s;
    repaint();
    if (auto* h = getAccessibilityHandler()) {
      h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    }
  }
}

void WordChoice::choose(int i) {
  if (i < 0 || i >= words_.size() || !isEnabled()) {
    return;
  }
  if (i != shown_) {
    pick_(i);
  }
  refresh();
}

int WordChoice::hovered() const {
  return isMouseOver() && isEnabled() ? wordAt(getMouseXYRelative().toFloat().x) : -1;
}

std::uint64_t WordChoice::stillKey() const {
  return LookKey().add(shown_).add(hovered()).add(hasKeyboardFocus(false)).value();
}

void WordChoice::paintStill(juce::Graphics& g) {
  const auto f = font(height_);
  g.setFont(f);
  const float pad = std::round(height_ * 0.34f);
  const float h = static_cast<float>(getHeight());
  const int hover = hovered();
  for (int i = 0; i < words_.size(); ++i) {
    const float x = wordX(i);
    const float w = wordW(i);
    const bool on = i == shown_;
    g.setColour(ink(on || i == hover ? 1.0f : 0.42f));
    g.setFont(InkLookAndFeel::forText(f, words_[i]));
    g.drawText(words_[i], juce::Rectangle<float>(x, 0.0f, w, h - 2.0f),
               juce::Justification::centred, false);
    if (on) {
      const float y = 0.5f * h + 0.5f * f.getAscent() + 2.0f;
      g.fillRoundedRectangle(x + pad, std::min(y, h - 3.0f), w - 2.0f * pad, 2.0f, 1.0f);
    }
  }
  if (hasKeyboardFocus(false)) {
    focusRing(g, getLocalBounds().toFloat().reduced(1.0f));
  }
}

void WordChoice::mouseDown(const juce::MouseEvent& e) { choose(wordAt(e.position.x)); }

bool WordChoice::keyPressed(const juce::KeyPress& k) {
  const int code = k.getKeyCode();
  if (code == juce::KeyPress::leftKey || code == juce::KeyPress::upKey) {
    choose(std::max(0, shown_ - 1));
  } else if (code == juce::KeyPress::rightKey || code == juce::KeyPress::downKey) {
    choose(std::min(words_.size() - 1, shown_ + 1));
  } else if (code == juce::KeyPress::homeKey) {
    choose(0);
  } else if (code == juce::KeyPress::endKey) {
    choose(words_.size() - 1);
  } else {
    return false;
  }
  return true;
}

juce::String WordChoice::getTooltip() {
  if (tips_.isEmpty()) {
    return {};
  }
  const int i = wordAt(getMouseXYRelative().toFloat().x);
  return i >= 0 && i < tips_.size() ? tips_[i] : juce::String();
}

std::unique_ptr<juce::AccessibilityHandler> WordChoice::createAccessibilityHandler() {
  return std::make_unique<juce::AccessibilityHandler>(
      *this, juce::AccessibilityRole::comboBox, juce::AccessibilityActions(),
      juce::AccessibilityHandler::Interfaces(std::make_unique<TextValue>(
          [this] { return shown_ >= 0 && shown_ < words_.size() ? words_[shown_] : juce::String(); },
          [this](const juce::String& s) { choose(words_.indexOf(s, true)); })));
}

// ---- DragNumber ---------------------------------------------------------------------------

DragNumber::DragNumber(const InkLookAndFeel& look, const PartContext& ctx,
                       const juce::String& title, ParamLink& link, Spec spec)
    : InkPart(look, ctx), link_(link), spec_(std::move(spec)) {
  setTitle(title);
  setWantsKeyboardFocus(true); // a clicked number keeps the focus: its arrows go on working
  setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
  getProperties().set("param", link.param().getParameterID());
  shown_ = link_.get();
}

juce::String DragNumber::text() const {
  return spec_.format ? spec_.format(shown_) : link_.param().getCurrentValueAsText();
}

int DragNumber::idealWidth() const {
  const auto f = font(spec_.height);
  float w = textWidth(f, text());
  if (spec_.format) {
    const float lo = link_.min();
    const float hi = link_.max();
    for (const float v : {lo, hi, 0.5f * (lo + hi), std::min(hi, lo * 20.0f), std::min(hi, 999.0f)}) {
      w = std::max(w, textWidth(f, spec_.format(v)));
    }
  }
  return static_cast<int>(std::ceil(std::max(w + 8.0f, spec_.height * 1.8f)));
}

void DragNumber::refresh() {
  const float v = link_.get();
  if (!same(v, shown_) || shown_enabled_ != isEnabled()) {
    shown_ = v;
    shown_enabled_ = isEnabled();
    repaint();
    if (auto* h = getAccessibilityHandler()) {
      h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    }
  }
}

std::uint64_t DragNumber::stillKey() const {
  return LookKey()
      .add(text())
      .add((isMouseOver() || dragging_) && isEnabled())
      .add(hasKeyboardFocus(false))
      .add(editor_ != nullptr)
      .value();
}

void DragNumber::paintStill(juce::Graphics& g) {
  if (editor_ != nullptr) {
    return; // the typing field shows the value
  }
  const auto f = font(spec_.height);
  const auto r = getLocalBounds().toFloat();
  const auto t = text();
  g.setFont(InkLookAndFeel::forText(f, t));
  g.setColour(ink());
  g.drawText(t, r.withTrimmedBottom(2.0f), juce::Justification::centred, false);
  // A dotted rule under it; a firm one while it is pointed at or dragged.
  const float tw = std::min(r.getWidth() - 2.0f, textWidth(f, t) + 6.0f);
  const float x0 = r.getCentreX() - 0.5f * tw;
  const float y = std::min(r.getBottom() - 2.0f, r.getCentreY() + 0.5f * f.getAscent() + 3.0f);
  if ((isMouseOver() || dragging_) && isEnabled()) {
    g.setColour(ink(0.9f));
    g.fillRect(x0, y, tw, 1.0f);
  } else {
    g.setColour(ink(0.45f));
    for (float x = x0; x < x0 + tw; x += 2.5f) {
      g.fillRect(x, y, 1.0f, 1.0f);
    }
  }
  if (hasKeyboardFocus(false)) {
    focusRing(g, r.reduced(1.0f));
  }
}

float DragNumber::stepped(float from, int steps) const {
  if (spec_.log) {
    const float next = from * std::pow(1.06f, static_cast<float>(steps));
    // Near the bottom a 6 % step rounds to nothing: then one plain step.
    if (std::abs(next - from) < spec_.step) {
      return from + static_cast<float>(steps > 0 ? 1 : -1) * spec_.step;
    }
    return next;
  }
  return from + static_cast<float>(steps) * spec_.step;
}

void DragNumber::bump(int steps) {
  if (!isEnabled()) {
    return;
  }
  link_.setOnce(stepped(link_.get(), steps));
  refresh();
}

void DragNumber::mouseDown(const juce::MouseEvent&) {
  if (!isEnabled() || editor_ != nullptr) {
    return;
  }
  link_.begin();
  dragging_ = true;
  drag_v0_ = link_.get();
  repaint();
}

void DragNumber::mouseDrag(const juce::MouseEvent& e) {
  if (!dragging_) {
    return;
  }
  const int n = static_cast<int>(std::lround(-e.getDistanceFromDragStartY() / spec_.px_per_step));
  link_.set(n == 0 ? drag_v0_ : stepped(drag_v0_, n));
  refresh();
}

void DragNumber::mouseUp(const juce::MouseEvent&) {
  if (dragging_) {
    link_.end();
    dragging_ = false;
    repaint();
  }
}

void DragNumber::mouseDoubleClick(const juce::MouseEvent&) { startTyping(); }

void DragNumber::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) {
  const float d = std::abs(w.deltaY) > std::abs(w.deltaX) ? w.deltaY : -w.deltaX;
  if (std::abs(d) > 0.0f) {
    bump((d > 0.0f) != w.isReversed ? 1 : -1);
  }
}

bool DragNumber::keyPressed(const juce::KeyPress& k) {
  const int big = k.getModifiers().isShiftDown() ? 10 : 1;
  const int code = k.getKeyCode();
  if (code == juce::KeyPress::upKey || code == juce::KeyPress::rightKey) {
    bump(big);
  } else if (code == juce::KeyPress::downKey || code == juce::KeyPress::leftKey) {
    bump(-big);
  } else if (code == juce::KeyPress::pageUpKey) {
    bump(10);
  } else if (code == juce::KeyPress::pageDownKey) {
    bump(-10);
  } else if (code == juce::KeyPress::homeKey) {
    link_.setOnce(link_.min());
    refresh();
  } else if (code == juce::KeyPress::endKey) {
    link_.setOnce(link_.max());
    refresh();
  } else if (code == juce::KeyPress::returnKey) {
    startTyping();
  } else {
    return false;
  }
  return true;
}

void DragNumber::startTyping() {
  if (!isEnabled() || editor_ != nullptr) {
    return;
  }
  editor_ = std::make_unique<juce::TextEditor>(getTitle());
  editor_->setFont(font(spec_.height));
  editor_->setJustification(juce::Justification::centred);
  editor_->setText(link_.param().getCurrentValueAsText(), false);
  editor_->setSelectAllWhenFocused(true);
  editor_->setColour(juce::TextEditor::textColourId, look_.inkColour());
  editor_->setColour(juce::TextEditor::backgroundColourId, look_.paperColour());
  editor_->setColour(juce::TextEditor::highlightColourId, look_.accentColour().withAlpha(0.25f));
  editor_->setIndents(2, 0);
  editor_->addListener(this);
  addAndMakeVisible(*editor_);
  editor_->setBounds(getLocalBounds());
  editor_->grabKeyboardFocus();
  repaint();
}

void DragNumber::finishTyping(bool commit, bool refocus) {
  if (editor_ == nullptr || !editor_->isVisible()) {
    return;
  }
  editor_->setVisible(false); // once: the focus leaving it calls back here
  if (commit) {
    auto& p = link_.param();
    const float n = p.getValueForText(editor_->getText().trim());
    if (std::isfinite(n)) {
      link_.setOnce(p.convertFrom0to1(std::clamp(n, 0.0f, 1.0f)));
    }
  }
  // Deleted after its own callback has returned.
  juce::MessageManager::callAsync([safe = juce::Component::SafePointer<DragNumber>(this)] {
    if (safe != nullptr) {
      safe->editor_.reset();
      safe->refresh();
      safe->repaint();
    }
  });
  if (refocus) {
    grabKeyboardFocus();
  }
}

std::unique_ptr<juce::AccessibilityHandler> DragNumber::createAccessibilityHandler() {
  return std::make_unique<juce::AccessibilityHandler>(
      *this, juce::AccessibilityRole::slider, juce::AccessibilityActions(),
      juce::AccessibilityHandler::Interfaces(std::make_unique<TextValue>(
          [this] { return text(); },
          [this](const juce::String& s) {
            auto& p = link_.param();
            link_.setOnce(p.convertFrom0to1(std::clamp(p.getValueForText(s), 0.0f, 1.0f)));
            refresh();
          })));
}

// ---- Caption ------------------------------------------------------------------------------

Caption::Caption(const InkLookAndFeel& look, const PartContext& ctx, juce::String text,
                 float height, float alpha)
    : InkPart(look, ctx), text_(std::move(text)), height_(height), alpha_(alpha) {
  setInterceptsMouseClicks(false, false);
}

void Caption::setText(const juce::String& t) {
  if (t != text_) {
    text_ = t;
    repaint();
  }
}

int Caption::idealWidth() const {
  return static_cast<int>(std::ceil(textWidth(font(height_), text_) + 2.0f));
}

std::uint64_t Caption::stillKey() const { return LookKey().add(text_).value(); }

void Caption::paintStill(juce::Graphics& g) {
  g.setFont(InkLookAndFeel::forText(font(height_), text_));
  g.setColour(ink(alpha_));
  g.drawText(text_, getLocalBounds().toFloat().withTrimmedBottom(2.0f), just_, true);
}

// ---- GlyphButton --------------------------------------------------------------------------

GlyphButton::GlyphButton(const InkLookAndFeel& look, Kind kind)
    : juce::Button({}), look_(look), kind_(kind) {
  setMouseClickGrabsKeyboardFocus(false);
  setPaintingIsUnclipped(true); // B1.9: it draws only its image, inside its bounds
  setTitle(kind == Kind::PlayPause ? "Play"
           : kind == Kind::Reset   ? "Reset"
           : kind == Kind::Shapes  ? "Line shapes"
                                   : "Orbit trace");
  if (kind == Kind::Trace) {
    setClickingTogglesState(true);
  }
}

void GlyphButton::setPlaying(bool playing) {
  if (playing != playing_) {
    playing_ = playing;
    setTitle(playing ? "Pause" : "Play");
    repaint();
  }
}

void GlyphButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  const auto key = LookKey()
                       .add(highlighted)
                       .add(down)
                       .add(isEnabled())
                       .add(hasKeyboardFocus(false))
                       .add(getToggleState())
                       .add(playing_)
                       .value();
  cache_.update(g, getLocalBounds(), key, juce::Colours::transparentBlack,
                [&](juce::Graphics& ig) { paintGlyph(ig, highlighted, down); });
  cache_.drawTo(g);
}

void InkToggle::paintButton(juce::Graphics& g, bool highlighted, bool down) {
  const auto key = LookKey()
                       .add(highlighted)
                       .add(down)
                       .add(isEnabled())
                       .add(hasKeyboardFocus(false))
                       .add(getToggleState())
                       .add(getButtonText())
                       .value();
  cache_.update(g, getLocalBounds(), key, juce::Colours::transparentBlack, [&](juce::Graphics& ig) {
    getLookAndFeel().drawToggleButton(ig, *this, highlighted, down);
  });
  cache_.drawTo(g);
}

void GlyphButton::paintGlyph(juce::Graphics& g, bool highlighted, bool down) {
  const float a = isEnabled() ? 1.0f : 0.35f;
  const auto pen = (highlighted || down) && isEnabled() ? look_.accentColour()
                                                         : look_.inkColour(a);
  const auto r = getLocalBounds().toFloat();
  if (hasKeyboardFocus(false)) {
    g.setColour(look_.accentColour());
    g.drawRoundedRectangle(r.reduced(1.0f), 4.0f, 2.0f);
  }
  const juce::PathStrokeType thin(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
  if (kind_ == Kind::PlayPause) {
    const float c = 0.5f * r.getHeight();
    const float cx = 0.5f * r.getWidth();
    g.setColour(pen);
    g.drawEllipse(cx - 17.0f, c - 17.0f, 34.0f, 34.0f, 1.3f);
    if (playing_) {
      g.fillRoundedRectangle(cx - 4.5f, c - 6.0f, 2.0f, 12.0f, 1.0f);
      g.fillRoundedRectangle(cx + 2.5f, c - 6.0f, 2.0f, 12.0f, 1.0f);
    } else {
      juce::Path tri;
      tri.addTriangle(cx - 3.0f, c - 7.0f, cx + 7.5f, c, cx - 3.0f, c + 7.0f);
      g.strokePath(tri, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved,
                                             juce::PathStrokeType::rounded));
    }
  } else if (kind_ == Kind::Reset) {
    // The mock's arrow (a 30 px box), centred.
    const auto box = r.withSizeKeepingCentre(30.0f, 30.0f);
    g.setColour(look_.inkColour(0.25f * a));
    g.drawEllipse(box.reduced(1.0f), 1.0f);
    auto arc = juce::Drawable::parseSVGPath("M20.5 11.5 A6.8 6.8 0 1 0 21.6 16.5");
    auto head = juce::Drawable::parseSVGPath("M21.4 7.6 L20.8 11.9 L16.6 11.2");
    const auto at = juce::AffineTransform::translation(box.getX(), box.getY());
    g.setColour(pen);
    g.strokePath(arc, thin, at);
    g.strokePath(head, thin, at);
  } else if (kind_ == Kind::Shapes) {
    // B7.5: a line's figure (a hollow, a step, a wall), then the word.
    const auto box = juce::Rectangle<float>(r.getX() + 4.0f, r.getCentreY() - 11.0f, 30.0f, 22.0f);
    auto figure = juce::Drawable::parseSVGPath("M3 4 Q 6 18 13 17 L 13 12 L 20 12 L 20 8 L 27 8 L 27 3");
    figure.applyTransform(juce::AffineTransform::translation(box.getX(), box.getY()));
    g.setColour(pen);
    g.strokePath(figure, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved,
                                              juce::PathStrokeType::rounded));
    g.setFont(InkLookAndFeel::type(part_type::kSmall));
    g.setColour(highlighted ? look_.inkColour(a) : look_.inkColour(0.6f * a));
    g.drawText("Shapes", r.withTrimmedLeft(box.getRight() - r.getX() + 6.0f),
               juce::Justification::centredLeft, false);
  } else {
    // A trace's figure: dotted while on; faint and struck through while off.
    const bool on = getToggleState();
    const auto box = juce::Rectangle<float>(r.getX() + 4.0f, r.getCentreY() - 11.0f, 30.0f, 22.0f);
    auto figure = juce::Drawable::parseSVGPath("M3 17 Q 9 -4 15 11 Q 21 26 27 5");
    figure.applyTransform(juce::AffineTransform::translation(box.getX(), box.getY()));
    g.setColour(on ? pen : pen.withMultipliedAlpha(0.35f));
    if (on) {
      const float dashes[] = {1.2f, 2.2f};
      juce::Path dashed;
      juce::PathStrokeType(1.3f).createDashedStroke(dashed, figure, dashes, 2);
      g.fillPath(dashed);
    } else {
      g.strokePath(figure, juce::PathStrokeType(1.3f));
      g.setColour(pen);
      g.drawLine(box.getX() + 5.0f, box.getY() + 19.0f, box.getX() + 25.0f, box.getY() + 3.0f, 1.2f);
    }
    g.setFont(InkLookAndFeel::type(part_type::kSmall));
    g.setColour(highlighted ? look_.inkColour(a) : look_.inkColour(0.6f * a));
    g.drawText("Trace", r.withTrimmedLeft(box.getRight() - r.getX() + 6.0f),
               juce::Justification::centredLeft, false);
  }
}

// ---- BallRings ----------------------------------------------------------------------------

namespace {
constexpr int kRingsPerRow = 50;
constexpr float kRingRowH = 9.0f;
constexpr double kRingFlash = 0.22; // s
} // namespace

BallRings::BallRings(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& balls)
    : InkPart(look, ctx), link_(balls) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Ball count: drag across the rings");
  setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
}

void BallRings::refresh() {
  const int n = static_cast<int>(std::lround(link_.get()));
  const bool lit = ctx_.hits.newestWall() > ctx_.now - kRingFlash;
  if (n != shown_) {
    shown_ = n;
    stillChanged();
    repaint();
  } else if (lit || lit_) {
    repaint();
  }
  lit_ = lit;
}

namespace {
struct RingPlace {
  float x, y, r;
};
RingPlace ring_place(int i, int width) {
  const float sx = (static_cast<float>(width) - 4.0f) / kRingsPerRow;
  return {2.0f + sx * (static_cast<float>(i % kRingsPerRow) + 0.5f),
          6.5f + static_cast<float>(i / kRingsPerRow) * kRingRowH, std::min(sx * 0.36f, 3.1f)};
}
} // namespace

void BallRings::paintStill(juce::Graphics& g) {
  for (int i = 0; i < 100; ++i) {
    const auto p = ring_place(i, getWidth());
    const bool on = i < shown_;
    g.setColour(ink(on ? 0.9f : 0.16f));
    g.drawEllipse(p.x - p.r, p.y - p.r, 2.0f * p.r, 2.0f * p.r, on ? 1.1f : 0.8f);
  }
}

void BallRings::paintMoving(juce::Graphics& g) {
  std::array<float, 100> lit{};
  for (int i = ctx_.hits.size() - 1; i >= 0; --i) {
    const auto& h = ctx_.hits[i];
    if (h.wall < ctx_.now - kRingFlash) {
      break;
    }
    if (h.ball >= 0 && h.ball < 100) {
      auto& l = lit[static_cast<std::size_t>(h.ball)];
      l = std::max(l, fade(ctx_.now, h.wall, kRingFlash));
    }
  }
  for (int i = 0; i < 100; ++i) {
    if (const float l = lit[static_cast<std::size_t>(i)]; l > 0.0f) {
      const auto p = ring_place(i, getWidth());
      g.setColour(ink(l));
      dot(g, p.x, p.y, p.r + 0.4f);
    }
  }
}

int BallRings::countAt(juce::Point<float> p) const {
  const float sx = (static_cast<float>(getWidth()) - 4.0f) / kRingsPerRow;
  const int col = std::clamp(static_cast<int>(std::floor((p.x - 2.0f) / sx)), 0, kRingsPerRow - 1);
  const int row = std::clamp(static_cast<int>(std::floor((p.y - 2.0f) / kRingRowH)), 0, 1);
  return row * kRingsPerRow + col + 1;
}

void BallRings::mouseDown(const juce::MouseEvent& e) {
  link_.begin();
  mouseDrag(e);
}

void BallRings::mouseDrag(const juce::MouseEvent& e) {
  link_.set(static_cast<float>(countAt(e.position)));
  refresh();
}

// ---- FallDrawing --------------------------------------------------------------------------

namespace {
constexpr float kFallX0 = 26.0f;
constexpr float kFallTop = 12.0f;
const char* const kFallWords[] = {"\xc2\xbc", "\xc2\xbd", "1", "2", "4"}; // ¼ ½ 1 2 4
} // namespace

FallDrawing::FallDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& gravity,
                         ParamLink& lock, ParamLink& fall)
    : InkPart(look, ctx), gravity_(gravity), lock_(lock), fall_(fall) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Fall: the drop from the ball line to the line");
  setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
}

double FallDrawing::fallSeconds() const {
  const double h = ctx_.fall.ok() ? ctx_.fall.height : 0.0;
  if (lock_.get() > 0.5f) {
    return fall_beats_from_index(static_cast<int>(std::lround(fall_.get()))) * 60.0 /
           std::max(1.0, ctx_.bpm);
  }
  const double g = gravity_.get();
  return h > 0.0 && g > 0.0 ? std::sqrt(2.0 * h / g) : 0.0;
}

void FallDrawing::refresh() {
  const juce::String key = juce::String(gravity_.get()) + "|" + juce::String(lock_.get()) + "|" +
                           juce::String(fall_.get()) + "|" + juce::String(ctx_.bpm) + "|" +
                           juce::String(ctx_.fall.height) + "|" + juce::String(ctx_.calm ? 1 : 0);
  if (key != key_) {
    key_ = key;
    stillChanged();
    repaint();
  } else if (!ctx_.calm) {
    repaint(); // the dropping ball moves at every tick (not with reduced motion)
  }
}

void FallDrawing::paintMoving(juce::Graphics& g) {
  const double t_fall = fallSeconds();
  if (!(t_fall > 0.0)) {
    return;
  }
  const float y0 = kFallTop;
  const float y1 = static_cast<float>(getHeight()) - 14.0f;
  const float x0 = kFallX0;
  // The ball, dropping in real time (with reduced motion: resting on the ball line).
  float yb = y0 + 5.5f;
  if (!ctx_.calm) {
    const double per = t_fall + 0.6;
    const double ph = std::fmod(ctx_.now, per);
    yb = ph < t_fall ? y0 + (y1 - y0) * static_cast<float>(std::pow(ph / t_fall, 2.0)) : y1;
    if (ph >= t_fall && ph < t_fall + 0.25) {
      const float a = static_cast<float>(1.0 - (ph - t_fall) / 0.25);
      g.setColour(ink(0.6f * a));
      for (const float dx : {-9.0f, -5.0f, 5.0f, 9.0f}) {
        g.drawLine(x0 + dx * 0.6f, y1 - 4.0f, x0 + dx, y1 - 9.0f - std::abs(dx) * 0.3f, 1.0f);
      }
    }
  }
  ring(g, x0, std::min(yb, y1 - 6.0f), 5.5f, paper(), ink(), 1.3f);
}

void FallDrawing::paintStill(juce::Graphics& g) {
  const float h = static_cast<float>(getHeight());
  const float y0 = kFallTop;
  const float y1 = h - 14.0f;
  const float x0 = kFallX0;
  const bool locked = lock_.get() > 0.5f;
  const double t_fall = fallSeconds();

  // The ball line (the accent, dashed) and a bit of the line, curving under the drop.
  {
    juce::Path ball_line;
    ball_line.startNewSubPath(6.0f, y0);
    ball_line.lineTo(x0 + 22.0f, y0);
    const float dashes[] = {3.0f, 3.0f};
    juce::Path dashed;
    juce::PathStrokeType(1.2f).createDashedStroke(dashed, ball_line, dashes, 2);
    g.setColour(accent().withMultipliedAlpha(isEnabled() ? 1.0f : 0.4f));
    g.fillPath(dashed);
    juce::Path line;
    line.startNewSubPath(4.0f, y1 - 7.0f);
    line.quadraticTo(x0, y1 + 7.0f, x0 + 44.0f, y1 - 7.0f);
    g.setColour(ink());
    g.strokePath(line, juce::PathStrokeType(2.0f));
    g.setColour(ink(0.3f));
    for (float y = y0; y < y1; y += 4.0f) {
      g.fillRect(x0 - 0.5f, y, 1.0f, 1.0f);
    }
  }

  // Time ticks, bunched at the top as the ball speeds up.
  if (t_fall > 0.0) {
    const double unit = locked ? 60.0 / ctx_.bpm / 4.0 : 0.1;
    const int major = locked ? 4 : 5;
    g.setFont(font(part_type::kTiny));
    for (int k = 1; k < 400 && k * unit < t_fall - 1e-9; ++k) {
      const float y = y0 + (y1 - y0) * static_cast<float>(std::pow(k * unit / t_fall, 2.0));
      const bool big = k % major == 0;
      g.setColour(ink(big ? 0.75f : 0.35f));
      g.drawLine(x0 + 5.0f, y, x0 + (big ? 17.0f : 10.0f), y, 1.0f);
      if (big && y1 - y > 8.0f) {
        g.setColour(ink(0.5f));
        const auto label = locked ? juce::String(k / 4) : juce::String(k * unit, 1) + "s";
        g.drawText(label, juce::Rectangle<float>(x0 + 20.0f, y - 6.0f, 30.0f, 12.0f),
                   juce::Justification::centredLeft, false);
      }
    }
  }

  // What it means, beside it.
  const float tx = x0 + 64.0f;
  const float tw = static_cast<float>(getWidth()) - tx;
  auto line_at = [&](float y, const juce::String& s, float size, float alpha) {
    g.setFont(InkLookAndFeel::forText(font(size), s));
    g.setColour(ink(alpha));
    g.drawText(s, juce::Rectangle<float>(tx, y - size, tw, size + 4.0f),
               juce::Justification::bottomLeft, true);
  };
  if (!ctx_.fall.ok()) {
    line_at(y0 + 18.0f, "no fall to measure", part_type::kBody, 1.0f);
    line_at(y0 + 36.0f, "no line under the ball line", part_type::kSmall, 0.6f);
    line_at(y0 + 51.0f, "at the centre", part_type::kSmall, 0.6f);
    return;
  }
  if (locked) {
    const int i = std::clamp(static_cast<int>(std::lround(fall_.get())), 0, 4);
    const double beats = fall_beats_from_index(i);
    line_at(0.5f * h + 6.0f, juce::String(kFallWords[i]) + (beats > 1.0 ? " beats" : " beat"),
            part_type::kBig, 1.0f);
  } else {
    line_at(y0 + 20.0f, "g " + juce::String(gravity_.get(), 1), part_type::kBig, 1.0f);
    line_at(y0 + 38.0f, "the drop takes " + juce::String(t_fall, 2) + " s", part_type::kSmall,
            0.6f);
    line_at(y0 + 53.0f, juce::String::fromUTF8("drag \xe2\x86\x95 heavier / lighter"),
            part_type::kSmall, 0.4f);
  }
}

void FallDrawing::mouseDown(const juce::MouseEvent& e) {
  drag_y_ = e.position.y;
  if (lock_.get() > 0.5f) {
    fall_.begin();
    drag_v0_ = fall_.get();
  } else {
    gravity_.begin();
    drag_v0_ = gravity_.get();
  }
}

void FallDrawing::mouseDrag(const juce::MouseEvent& e) {
  const float dy = e.position.y - drag_y_;
  if (lock_.get() > 0.5f) {
    fall_.set(drag_v0_ + std::round(dy / 26.0f)); // down: a longer fall
  } else {
    gravity_.set(std::round((drag_v0_ + dy * 0.08f) * 10.0f) / 10.0f); // down: heavier
  }
  refresh();
}

void FallDrawing::mouseUp(const juce::MouseEvent&) {
  fall_.end();
  gravity_.end();
}

// ---- KeysDrawing --------------------------------------------------------------------------

namespace {
constexpr float kKeysTop = 16.0f;   // the bracket above the keys
constexpr float kKeysLabels = 13.0f; // the octaves' names below
constexpr double kKeyLit = 0.6;     // s
} // namespace

KeysDrawing::KeysDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& root,
                         ParamLink& range, ParamLink& transpose,
                         std::function<void(std::uint16_t)> set_custom)
    : InkPart(look, ctx), root_(root), range_(range), transpose_(transpose),
      set_custom_(std::move(set_custom)) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Pitch: the played range on a keyboard");
  setMouseCursor(juce::MouseCursor::PointingHandCursor);
  setDescription("Up and down change the root. Hold Shift to change octaves or Alt to transpose.");
}

bool KeysDrawing::customEditable() const {
  return isEnabled() && ctx_.pitch.source == PitchSource::Position &&
         ctx_.pitch.scale == ScaleKind::Custom;
}

int KeysDrawing::noteOfSemitone(int s) const {
  // The Root as it sounds, then up (not zone 0's note: that one may be set by hand).
  return fold_into_midi_range(sounding_root(ctx_.pitch)) + std::clamp(s, 0, 11);
}

juce::Rectangle<float> KeysDrawing::keyBounds(int note) const {
  const auto geo = geometry();
  const int k = note - geo.start;
  if (k < 0 || k > 60) {
    return {};
  }
  const float kh = static_cast<float>(getHeight()) - kKeysLabels - kKeysTop;
  const float x = geo.x[static_cast<std::size_t>(k)];
  return isBlack(note) ? juce::Rectangle<float>(x, kKeysTop, geo.white_w * 0.62f, kh * 0.6f)
                       : juce::Rectangle<float>(x, kKeysTop, geo.white_w, kh);
}

void KeysDrawing::toggleSemitone(int s) {
  if (!customEditable()) {
    return;
  }
  cursor_ = std::clamp(s, 0, 11);
  const std::uint16_t next = toggle_custom_semitone(mask_, s); // the Root stays on
  if (next != mask_) {
    mask_ = next;
    if (set_custom_) {
      set_custom_(next);
    }
    if (auto* h = getAccessibilityHandler()) {
      h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    }
  }
  repaint();
}

bool KeysDrawing::keyPressed(const juce::KeyPress& k) {
  if (!isEnabled() || ctx_.pitch.source != PitchSource::Position) {
    return false;
  }
  const int code = k.getKeyCode();
  if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) {
    auto& param = k.getModifiers().isShiftDown() ? range_
                  : k.getModifiers().isAltDown() ? transpose_ : root_;
    param.setOnce(param.get() + (code == juce::KeyPress::upKey ? 1.0f : -1.0f));
    return true;
  }
  if (!customEditable()) {
    return false;
  }
  if (code == juce::KeyPress::leftKey) {
    cursor_ = (cursor_ + 11) % 12;
  } else if (code == juce::KeyPress::rightKey) {
    cursor_ = (cursor_ + 1) % 12;
  } else if (code == juce::KeyPress::homeKey) {
    cursor_ = 0;
  } else if (code == juce::KeyPress::endKey) {
    cursor_ = 11;
  } else if (code == juce::KeyPress::spaceKey || code == juce::KeyPress::returnKey) {
    toggleSemitone(cursor_);
    return true;
  } else {
    return false;
  }
  repaint();
  if (auto* h = getAccessibilityHandler()) {
    h->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  }
  return true;
}

std::unique_ptr<juce::AccessibilityHandler> KeysDrawing::createAccessibilityHandler() {
  return std::make_unique<juce::AccessibilityHandler>(
      *this, juce::AccessibilityRole::group, juce::AccessibilityActions(),
      juce::AccessibilityHandler::Interfaces(std::make_unique<TextValue>(
          [this] {
            if (!customEditable()) {
              const auto geo = geometry();
              return geo.classic ? juce::String("Classic")
                                 : juce::String(note_name(geo.lo).c_str()) + " to " +
                                       note_name(geo.hi).c_str();
            }
            juce::String on;
            for (int s = 0; s < 12; ++s) {
              if ((mask_ >> s) & 1u) {
                on << (on.isEmpty() ? "" : " ") << note_name(noteOfSemitone(s)).c_str();
              }
            }
            return "notes " + on + "; at " + note_name(noteOfSemitone(cursor_)).c_str() +
                   (((mask_ >> cursor_) & 1u) != 0 ? ", on" : ", off");
          },
          [](const juce::String&) {})));
}

bool KeysDrawing::isBlack(int note) {
  const int pc = ((note % 12) + 12) % 12;
  return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

KeysDrawing::Geometry KeysDrawing::geometry() const {
  Geometry geo;
  const PitchMap& m = ctx_.pitch;
  geo.classic = m.source == PitchSource::Classic;
  const int n = zone_count(m);
  geo.lo = 127;
  geo.hi = 0;
  for (int z = 0; z < n; ++z) {
    const int p = zone_pitch(m, z);
    geo.lo = std::min(geo.lo, p);
    geo.hi = std::max(geo.hi, p);
  }
  geo.start = geo.classic ? 48
              : geo.lo >= 36 && geo.hi <= 96
                  ? 36
                  : std::clamp(12 * (geo.lo / 12), 0, 67);
  int whites = 0;
  for (int k = 0; k <= 60; ++k) {
    whites += isBlack(geo.start + k) ? 0 : 1;
  }
  geo.white_w = (static_cast<float>(getWidth()) - 2.0f) / static_cast<float>(whites);
  int w = 0;
  for (int k = 0; k <= 60; ++k) {
    const int note = geo.start + k;
    if (isBlack(note)) {
      geo.x[static_cast<std::size_t>(k)] =
          (k > 0 ? geo.x[static_cast<std::size_t>(k - 1)] : 1.0f) + geo.white_w * 0.69f;
    } else {
      geo.x[static_cast<std::size_t>(k)] = 1.0f + static_cast<float>(w++) * geo.white_w;
    }
  }
  return geo;
}

int KeysDrawing::keyAt(float x, float y, const Geometry& geo) const {
  const float bw = geo.white_w * 0.62f;
  const float kh = static_cast<float>(getHeight()) - kKeysLabels - kKeysTop;
  if (y < kKeysTop + kh * 0.6f) {
    for (int k = 0; k <= 60; ++k) {
      const float kx = geo.x[static_cast<std::size_t>(k)];
      if (isBlack(geo.start + k) && x >= kx && x <= kx + bw) {
        return geo.start + k;
      }
    }
  }
  for (int k = 0; k <= 60; ++k) {
    const float kx = geo.x[static_cast<std::size_t>(k)];
    if (!isBlack(geo.start + k) && x >= kx && x < kx + geo.white_w) {
      return geo.start + k;
    }
  }
  return x < 1.0f ? geo.start : geo.start + 60;
}

void KeysDrawing::refresh() {
  const PitchMap& m = ctx_.pitch;
  mask_ = m.custom_mask; // B7.3: the processor's, once it has taken a toggle
  const juce::String key = juce::String(static_cast<int>(m.source)) + "|" + juce::String(m.root) +
                           "|" + juce::String(static_cast<int>(m.scale)) + "|" +
                           juce::String(m.range_octaves) + "|" + juce::String(m.transpose) + "|" +
                           juce::String(m.custom_mask) + "|" + juce::String(isEnabled() ? 1 : 0) +
                           "|" + juce::String(getWidth());
  const bool lit = ctx_.hits.newestWall() > ctx_.now - kKeyLit;
  if (key != key_) {
    key_ = key;
    setWantsKeyboardFocus(m.source == PitchSource::Position);
    setTitle(customEditable() ? "Custom notes" : "Pitch: the played range on a keyboard");
    setTooltip(m.source == PitchSource::Classic ? juce::String()
        : (customEditable() ? juce::String("Click keys to toggle notes. ") : juce::String()) +
          "Drag the root or range ring. Up/down moves the root, Shift changes octaves, Alt transposes.");
    stillChanged();
    repaint();
  } else if (lit || lit_) {
    repaint();
  }
  lit_ = lit;
}

// The keys a hit lit, over the still keyboard: a white key inked, a black one paled.
void KeysDrawing::paintMoving(juce::Graphics& g) {
  // B7.3: the keyboard's place among the Custom notes.
  if (hasKeyboardFocus(false) && !customEditable()) {
    focusRing(g, getLocalBounds().toFloat().reduced(1.0f));
  } else if (hasKeyboardFocus(false)) {
    if (const auto r = keyBounds(noteOfSemitone(cursor_)); !r.isEmpty()) {
      focusRing(g, r.expanded(1.0f));
    }
  }
  if (ctx_.hits.newestWall() < ctx_.now - kKeyLit) {
    return;
  }
  const auto geo = geometry();
  const float kh = static_cast<float>(getHeight()) - kKeysLabels - kKeysTop;
  const float bw = geo.white_w * 0.62f;
  std::array<float, 128> lit{};
  for (int i = ctx_.hits.size() - 1; i >= 0; --i) {
    const auto& h = ctx_.hits[i];
    if (h.wall < ctx_.now - kKeyLit) {
      break;
    }
    auto& l = lit[static_cast<std::size_t>(std::clamp(h.note, 0, 127))];
    l = std::max(l, fade(ctx_.now, h.wall, kKeyLit));
  }
  for (int k = 0; k <= 60; ++k) {
    const int note = geo.start + k;
    const float l = lit[static_cast<std::size_t>(note)];
    if (!(l > 0.0f)) {
      continue;
    }
    const float x = geo.x[static_cast<std::size_t>(k)];
    if (isBlack(note)) {
      g.setColour(paper().withAlpha(0.8f * l));
      g.fillRect(x + 1.2f, kKeysTop + 1.2f, bw - 2.4f, kh * 0.6f - 2.4f);
    } else {
      // Below the black keys only: they stay as they are.
      g.setColour(ink(0.55f * l));
      g.fillRect(x + 0.5f, kKeysTop + kh * 0.6f, geo.white_w - 1.0f, kh * 0.4f - 0.5f);
      juce::RectangleList<float> upper(juce::Rectangle<float>(x + 0.5f, kKeysTop + 0.5f,
                                                              geo.white_w - 1.0f, kh * 0.6f));
      for (const int nb : {note - 1, note + 1}) {
        if (nb >= geo.start && nb <= geo.start + 60 && isBlack(nb)) {
          upper.subtract({geo.x[static_cast<std::size_t>(nb - geo.start)], kKeysTop, bw, kh * 0.6f});
        }
      }
      g.fillRectList(upper);
      if (l > 0.3f && !geo.classic) {
        g.setColour(paper());
        dot(g, x + 0.5f * geo.white_w, kKeysTop + kh - 5.0f, 1.7f);
      }
    }
  }
}

void KeysDrawing::paintStill(juce::Graphics& g) {
  const auto geo = geometry();
  const float kh = static_cast<float>(getHeight()) - kKeysLabels - kKeysTop;
  const float bw = geo.white_w * 0.62f;
  const float ka = geo.classic ? 0.35f : 1.0f;
  std::array<bool, 128> played{};
  if (!geo.classic) {
    for (int z = 0; z < zone_count(ctx_.pitch); ++z) {
      played[static_cast<std::size_t>(zone_pitch(ctx_.pitch, z))] = true;
    }
  }
  g.setFont(font(part_type::kTiny));
  for (int k = 0; k <= 60; ++k) {
    const int note = geo.start + k;
    if (isBlack(note)) {
      continue;
    }
    const float x = geo.x[static_cast<std::size_t>(k)];
    const juce::Rectangle<float> key(x, kKeysTop, geo.white_w, kh);
    g.setColour(ink(0.45f * ka));
    g.drawRect(key, 0.8f);
    if (played[static_cast<std::size_t>(note)]) {
      g.setColour(ink(0.85f));
      dot(g, x + 0.5f * geo.white_w, kKeysTop + kh - 5.0f, 1.7f);
    }
    if (note % 12 == 0) {
      g.setColour(ink(0.45f));
      g.drawText(note_name(note).c_str(),
                 juce::Rectangle<float>(x + 0.5f * geo.white_w - 15.0f, kKeysTop + kh + 1.0f,
                                        30.0f, kKeysLabels - 1.0f),
                 juce::Justification::centred, false);
    }
  }
  for (int k = 0; k <= 60; ++k) {
    const int note = geo.start + k;
    if (!isBlack(note)) {
      continue;
    }
    const float x = geo.x[static_cast<std::size_t>(k)];
    g.setColour(ink(0.85f * ka));
    g.fillRect(x, kKeysTop, bw, kh * 0.6f);
    if (played[static_cast<std::size_t>(note)]) {
      g.setColour(paper().withAlpha(0.95f));
      dot(g, x + 0.5f * bw, kKeysTop + kh * 0.6f - 4.0f, 1.5f);
    }
  }
  // B7.3: the Custom notes that are off, in the Root's octave: a ring where a dot would be,
  // so a click can put it back.
  if (customEditable()) {
    const std::uint16_t mask = scale_mask(ctx_.pitch);
    for (int st = 1; st < 12; ++st) {
      const int note = noteOfSemitone(st);
      const int k = note - geo.start;
      if (((mask >> st) & 1u) != 0 || k < 0 || k > 60) {
        continue;
      }
      const float x = geo.x[static_cast<std::size_t>(k)];
      if (isBlack(note)) {
        g.setColour(paper().withAlpha(0.9f));
        g.drawEllipse(x + 0.5f * bw - 1.9f, kKeysTop + kh * 0.6f - 5.9f, 3.8f, 3.8f, 0.9f);
      } else {
        g.setColour(ink(0.7f));
        g.drawEllipse(x + 0.5f * geo.white_w - 2.1f, kKeysTop + kh - 7.1f, 4.2f, 4.2f, 0.9f);
      }
    }
  }
  if (geo.classic) {
    g.setColour(ink(0.6f));
    g.setFont(font(part_type::kTiny));
    g.drawText("Classic: each ball has its own note (C4 + its number)",
               juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(getWidth()), kKeysTop - 2.0f),
               juce::Justification::centred, true);
    return;
  }
  const auto at = [&](int note) {
    return geo.x[static_cast<std::size_t>(std::clamp(note - geo.start, 0, 60))];
  };
  const float xl = at(geo.lo);
  const float xr = at(geo.hi) + (isBlack(geo.hi) ? bw : geo.white_w);
  const float y = 7.0f;
  g.setColour(ink(0.9f));
  g.drawLine(xl, y, xr, y, 1.4f);
  g.drawLine(xl, y - 4.0f, xl, y + 5.0f, 1.4f);
  g.setColour(ink(0.6f));
  for (int o = 1; o < ctx_.pitch.range_octaves; ++o) {
    const float p = at(geo.lo + 12 * o);
    g.drawLine(p, y - 2.0f, p, y + 2.0f, 1.0f);
  }
  ring(g, xr, y, 4.0f, paper(), ink(), 1.3f);
}

void KeysDrawing::mouseDown(const juce::MouseEvent& e) {
  grab_geo_ = geometry();
  grab_ = Grab::None;
  if (grab_geo_.classic || !isEnabled()) {
    return;
  }
  const float bw = grab_geo_.white_w * 0.62f;
  const float xr = grab_geo_.x[static_cast<std::size_t>(std::clamp(grab_geo_.hi - grab_geo_.start, 0, 60))] +
                   (isBlack(grab_geo_.hi) ? bw : grab_geo_.white_w);
  if (std::abs(e.position.x - xr) < 9.0f && e.position.y < kKeysTop + 2.0f) {
    grab_ = Grab::Range;
    range_.begin();
  } else if (customEditable() && e.position.y >= kKeysTop) {
    // B7.3: a click on a key turns its note on or off; a drag moves the Root (mouseDrag).
    grab_ = Grab::Pending;
    press_ = e.position;
    press_note_ = keyAt(e.position.x, e.position.y, grab_geo_);
  } else {
    grab_ = Grab::Root;
    root_.begin();
    dragTo(e.position);
  }
}

void KeysDrawing::dragTo(juce::Point<float> p) {
  if (grab_ == Grab::Range) {
    const int note = keyAt(p.x, kKeysTop + 30.0f, grab_geo_);
    range_.set(std::round(static_cast<float>(note - grab_geo_.lo) / 12.0f));
  } else if (grab_ == Grab::Root) {
    const int note = keyAt(p.x, p.y < kKeysTop ? kKeysTop + 30.0f : p.y, grab_geo_);
    root_.set(static_cast<float>(note - ctx_.pitch.transpose));
  }
}

void KeysDrawing::mouseDrag(const juce::MouseEvent& e) {
  if (grab_ == Grab::Pending) {
    if (e.position.getDistanceFrom(press_) < 4.0f) {
      return;
    }
    grab_ = Grab::Root;
    root_.begin();
  }
  dragTo(e.position);
}

void KeysDrawing::mouseUp(const juce::MouseEvent&) {
  if (grab_ == Grab::Pending && press_note_ >= 0) {
    toggleSemitone(custom_semitone_of_note(ctx_.pitch, press_note_));
  }
  root_.end();
  range_.end();
  grab_ = Grab::None;
}

// ---- LengthDrawing ------------------------------------------------------------------------

namespace {
// One ball's hits over two seconds, closing in as it settles.
constexpr std::array<double, 7> kLengthHits{0.0, 0.52, 0.92, 1.22, 1.46, 1.66, 1.82};
constexpr double kLengthSpan = 2.0; // s
} // namespace

LengthDrawing::LengthDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& mode,
                             ParamLink& length_ms, ParamLink& air)
    : InkPart(look, ctx), mode_(mode), length_ms_(length_ms), air_(air) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Note length: one ball's notes over two seconds");
  setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
}

void LengthDrawing::refresh() {
  const juce::String key = juce::String(mode_.get()) + "|" + juce::String(length_ms_.get()) + "|" +
                           juce::String(air_.get()) + "|" + juce::String(ctx_.calm ? 1 : 0);
  if (key != key_) {
    key_ = key;
    stillChanged();
    repaint();
  } else if (!ctx_.calm) {
    repaint(); // the playhead runs (not with reduced motion)
  }
}

namespace {
// Where note i of the strip ends, and whether the next hit cuts it.
struct LengthBar {
  double start, end;
  bool cut;
};
LengthBar length_bar(std::size_t i, int mode, double len, double air) {
  const double p = kLengthHits[i];
  const double next = i + 1 < kLengthHits.size() ? kLengthHits[i + 1] : kLengthSpan + kLengthHits[0];
  const double e = mode == static_cast<int>(LengthMode::Fixed)     ? p + len
                   : mode == static_cast<int>(LengthMode::NextHit) ? next
                                                                   : p + air * (next - p);
  return {p, std::min(e, next), mode == static_cast<int>(LengthMode::Fixed) && p + len > next};
}
} // namespace

// The playhead, and the note it is in inked.
void LengthDrawing::paintMoving(juce::Graphics& g) {
  if (ctx_.calm) {
    return;
  }
  const float lp = 6.0f;
  const float rp = static_cast<float>(getWidth()) - 6.0f;
  const auto X = [&](double t) { return lp + static_cast<float>(t / kLengthSpan) * (rp - lp); };
  const int mode = static_cast<int>(std::lround(mode_.get()));
  const double ph = std::fmod(ctx_.now, kLengthSpan);
  const float yb = 20.0f;
  const float bh = 9.0f;
  for (std::size_t i = 0; i < kLengthHits.size(); ++i) {
    const auto bar = length_bar(i, mode, length_ms_.get() / 1000.0, air_.get() / 100.0);
    if (ph >= bar.start && ph < bar.end) {
      g.setColour(ink(0.67f));
      g.fillRoundedRectangle(X(bar.start), yb, std::max(1.5f, X(std::min(bar.end, kLengthSpan)) - X(bar.start)),
                             bh, 1.0f);
    }
  }
  g.setColour(accent().withMultipliedAlpha(0.9f));
  g.drawLine(X(ph), 0.0f, X(ph), yb + bh + 4.0f, 1.0f);
}

void LengthDrawing::paintStill(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth());
  const float h = static_cast<float>(getHeight());
  const float lp = 6.0f;
  const float rp = w - 6.0f;
  const auto X = [&](double t) { return lp + static_cast<float>(t / kLengthSpan) * (rp - lp); };
  const int mode = static_cast<int>(std::lround(mode_.get()));
  const double len = length_ms_.get() / 1000.0;
  const double air = air_.get() / 100.0;
  const float yb = 20.0f;
  const float bh = 9.0f;
  g.setColour(ink(0.15f));
  g.drawLine(lp, yb + bh + 6.0f, rp, yb + bh + 6.0f, 1.0f);
  for (std::size_t i = 0; i < kLengthHits.size(); ++i) {
    const double p = kLengthHits[i];
    const double next = i + 1 < kLengthHits.size() ? kLengthHits[i + 1] : kLengthSpan + kLengthHits[0];
    double e = mode == static_cast<int>(LengthMode::Fixed)     ? p + len
               : mode == static_cast<int>(LengthMode::NextHit) ? next
                                                               : p + air * (next - p);
    const bool cut = mode == static_cast<int>(LengthMode::Fixed) && p + len > next;
    e = std::min(e, next);
    const float x0 = X(p);
    const float x1 = X(std::min(e, kLengthSpan));
    g.setColour(ink(0.5f));
    g.drawLine(x0, 3.0f + 2.6f, x0, yb - 3.0f, 1.0f);
    g.setColour(ink());
    g.drawEllipse(x0 - 2.6f, 6.0f - 2.6f, 5.2f, 5.2f, 1.0f);
    const juce::Rectangle<float> bar(x0, yb, std::max(1.5f, x1 - x0), bh);
    g.setColour(ink(0.1f));
    g.fillRoundedRectangle(bar, 1.0f);
    g.setColour(ink(0.8f));
    g.drawRoundedRectangle(bar, 1.0f, 0.9f);
    if (cut && e <= kLengthSpan) {
      g.drawLine(x1 + 1.5f, yb - 2.0f, x1 - 1.5f, yb + bh + 2.0f, 1.2f);
    }
    if (i == 0 && mode != static_cast<int>(LengthMode::NextHit)) {
      ring(g, x1, yb + 0.5f * bh, 3.6f, paper(), ink(), 1.3f);
    }
  }
  g.setFont(font(part_type::kTiny));
  g.setColour(ink(0.4f));
  const juce::Rectangle<float> labels(lp, h - 11.0f, rp - lp, 11.0f);
  g.drawText("0", labels, juce::Justification::centredLeft, false);
  g.drawText("1 s", labels, juce::Justification::centred, false);
  g.drawText("2 s", labels, juce::Justification::centredRight, false);
}

void LengthDrawing::dragTo(float x) {
  const float lp = 6.0f;
  const float rp = static_cast<float>(getWidth()) - 6.0f;
  const double t = std::clamp(static_cast<double>((x - lp) / (rp - lp)) * kLengthSpan, 0.0, kLengthSpan);
  const int mode = static_cast<int>(std::lround(mode_.get()));
  if (mode == static_cast<int>(LengthMode::Fixed)) {
    length_ms_.set(static_cast<float>(std::round(t * 1000.0)));
  } else if (mode == static_cast<int>(LengthMode::AirTime)) {
    air_.set(static_cast<float>(std::round(t / kLengthHits[1] * 100.0)));
  }
  refresh();
}

void LengthDrawing::mouseDown(const juce::MouseEvent& e) {
  const int mode = static_cast<int>(std::lround(mode_.get()));
  if (mode == static_cast<int>(LengthMode::Fixed)) {
    length_ms_.begin();
  } else if (mode == static_cast<int>(LengthMode::AirTime)) {
    air_.begin();
  }
  dragTo(e.position.x);
}

void LengthDrawing::mouseDrag(const juce::MouseEvent& e) { dragTo(e.position.x); }

void LengthDrawing::mouseUp(const juce::MouseEvent&) {
  length_ms_.end();
  air_.end();
}

// ---- VelocityDrawing ----------------------------------------------------------------------

namespace {
constexpr double kVelDots = 2.5;  // s
constexpr double kVelTick = 0.25; // s
} // namespace

VelocityDrawing::VelocityDrawing(const InkLookAndFeel& look, const PartContext& ctx,
                                 ParamLink& vmin, ParamLink& vmax, ParamLink& curve)
    : InkPart(look, ctx), vmin_(vmin), vmax_(vmax), curve_(curve) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Velocity curve: impact speed to velocity");
  setMouseCursor(juce::MouseCursor::DraggingHandCursor);
}

juce::Rectangle<float> VelocityDrawing::plot() const {
  return {26.0f, 8.0f, static_cast<float>(getWidth()) - 34.0f,
          static_cast<float>(getHeight()) - 26.0f};
}

void VelocityDrawing::refresh() {
  const juce::String key = juce::String(vmin_.get()) + "|" + juce::String(vmax_.get()) + "|" +
                           juce::String(curve_.get());
  const bool lit = ctx_.hits.newestWall() > ctx_.now - kVelDots;
  if (key != key_) {
    key_ = key;
    stillChanged();
    repaint();
  } else if (lit || lit_) {
    repaint();
  }
  lit_ = lit;
}

// Every recent hit as a dot on the curve (and a tick on the axis), the handles over them.
void VelocityDrawing::paintMoving(juce::Graphics& g) {
  if (ctx_.hits.newestWall() < ctx_.now - kVelDots) {
    return;
  }
  const auto r = plot();
  const auto X = [&](double u) { return r.getX() + static_cast<float>(u) * r.getWidth(); };
  const auto Y = [&](double v) {
    return r.getBottom() - static_cast<float>((v - 1.0) / 126.0) * r.getHeight();
  };
  for (int i = ctx_.hits.size() - 1; i >= 0; --i) {
    const auto& h = ctx_.hits[i];
    if (h.wall < ctx_.now - kVelDots) {
      break;
    }
    const float a = fade(ctx_.now, h.wall, kVelDots);
    g.setColour(ink(0.75f * a));
    dot(g, X(h.strength), Y(h.velocity), 2.3f);
    if (ctx_.now - h.wall < kVelTick) {
      g.setColour(ink(fade(ctx_.now, h.wall, kVelTick)));
      g.drawLine(r.getX(), Y(h.velocity), r.getX() + 6.0f, Y(h.velocity), 2.0f);
    }
  }
  const double lo = vmin_.get();
  const double hi = vmax_.get();
  const double c = curve_.get();
  const double mid = !(c < 0.0) && !(c > 0.0) ? 0.5 : std::pow(0.5, std::pow(4.0, -c));
  ring(g, X(0.0), Y(lo), 4.5f, paper(), ink());
  ring(g, X(1.0), Y(hi), 4.5f, paper(), ink());
  ring(g, X(0.5), Y(lo + (hi - lo) * mid), 3.5f, paper(), ink());
}

void VelocityDrawing::paintStill(juce::Graphics& g) {
  const auto r = plot();
  const auto X = [&](double u) { return r.getX() + static_cast<float>(u) * r.getWidth(); };
  const auto Y = [&](double v) {
    return r.getBottom() - static_cast<float>((v - 1.0) / 126.0) * r.getHeight();
  };
  g.setColour(ink(0.35f));
  g.drawLine(r.getX(), r.getBottom(), r.getRight(), r.getBottom(), 1.0f);
  g.drawLine(r.getX(), r.getY(), r.getX(), r.getBottom(), 1.0f);
  g.setColour(ink(0.12f));
  for (float x = r.getX(); x < r.getRight(); x += 5.0f) {
    g.fillRect(x, Y(64.0), 2.0f, 1.0f);
  }
  g.setFont(font(part_type::kTiny));
  g.setColour(ink(0.45f));
  g.drawText("127", juce::Rectangle<float>(0.0f, r.getY() - 5.0f, r.getX() - 5.0f, 11.0f),
             juce::Justification::centredRight, false);
  g.drawText("1", juce::Rectangle<float>(0.0f, r.getBottom() - 6.0f, r.getX() - 5.0f, 11.0f),
             juce::Justification::centredRight, false);
  const juce::Rectangle<float> under(r.getX(), static_cast<float>(getHeight()) - 12.0f,
                                     r.getWidth(), 12.0f);
  g.drawText("soft hit", under, juce::Justification::centredLeft, false);
  g.drawText("hard hit", under, juce::Justification::centredRight, false);

  const double lo = vmin_.get();
  const double hi = vmax_.get();
  const double c = curve_.get();
  const double e = std::pow(4.0, -c);
  const auto vel = [&](double u) { return lo + (hi - lo) * (!(c < 0.0) && !(c > 0.0) ? u : std::pow(u, e)); };
  juce::Path curve;
  for (int i = 0; i <= 48; ++i) {
    const double u = i / 48.0;
    if (i == 0) {
      curve.startNewSubPath(X(u), Y(vel(u)));
    } else {
      curve.lineTo(X(u), Y(vel(u)));
    }
  }
  g.setColour(ink());
  g.strokePath(curve, juce::PathStrokeType(1.6f));

  ring(g, X(0.0), Y(lo), 4.5f, paper(), ink());
  ring(g, X(1.0), Y(hi), 4.5f, paper(), ink());
  ring(g, X(0.5), Y(vel(0.5)), 3.5f, paper(), ink());
}

void VelocityDrawing::mouseDown(const juce::MouseEvent& e) {
  const auto r = plot();
  const float u = (e.position.x - r.getX()) / r.getWidth();
  grab_ = u < 0.3f ? Grab::Min : u > 0.7f ? Grab::Max : Grab::Curve;
  drag_y_ = e.position.y;
  if (grab_ == Grab::Curve) {
    curve_.begin();
    drag_v0_ = curve_.get();
  } else {
    (grab_ == Grab::Min ? vmin_ : vmax_).begin();
    mouseDrag(e);
  }
}

void VelocityDrawing::mouseDrag(const juce::MouseEvent& e) {
  const auto r = plot();
  if (grab_ == Grab::Curve) {
    curve_.set(std::round((drag_v0_ + (drag_y_ - e.position.y) * 0.015f) * 100.0f) / 100.0f);
  } else if (grab_ != Grab::None) {
    const float v = std::round(1.0f + (r.getBottom() - e.position.y) / r.getHeight() * 126.0f);
    (grab_ == Grab::Min ? vmin_ : vmax_).set(v);
  }
  refresh();
}

void VelocityDrawing::mouseUp(const juce::MouseEvent&) {
  vmin_.end();
  vmax_.end();
  curve_.end();
  grab_ = Grab::None;
}

// ---- GridDrawing --------------------------------------------------------------------------

namespace {
constexpr double kGridDots = 2.2; // s
} // namespace

GridDrawing::GridDrawing(const InkLookAndFeel& look, const PartContext& ctx, ParamLink& quantize,
                         ParamLink& swing)
    : InkPart(look, ctx), quantize_(quantize), swing_(swing) {
  setDrawing(); // its still image on paper (B5.9 made it opaque; B1.9: no longer, see InkPart)
  setTitle("Quantize: one bar of the grid, with each hit and where it lands");
  setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
}

void GridDrawing::refresh() {
  const juce::String key = juce::String(quantize_.get()) + "|" + juce::String(swing_.get());
  const bool lit = ctx_.hits.newestWall() > ctx_.now - kGridDots;
  if (key != key_) {
    key_ = key;
    stillChanged();
    repaint();
  } else if (lit || lit_) {
    repaint();
  }
  lit_ = lit;
}

// Each recent hit: a dot where it fell in the bar, a thread down to the line it waits for.
void GridDrawing::paintMoving(juce::Graphics& g) {
  if (ctx_.hits.newestWall() < ctx_.now - kGridDots) {
    return;
  }
  const float lp = 6.0f;
  const float rp = static_cast<float>(getWidth()) - 6.0f;
  const auto X = [&](double b) { return lp + static_cast<float>(b / 4.0) * (rp - lp); };
  const float yt = 8.0f;
  const float yg = static_cast<float>(getHeight()) - 16.0f;
  const double step = grid_step_beats(static_cast<int>(std::lround(quantize_.get())));
  const double swing = swing_.get();
  for (int i = ctx_.hits.size() - 1; i >= 0; --i) {
    const auto& hit = ctx_.hits[i];
    if (hit.wall < ctx_.now - kGridDots) {
      break;
    }
    const float a = fade(ctx_.now, hit.wall, kGridDots);
    const double bar = std::floor(hit.beat / 4.0) * 4.0;
    const double beat = hit.beat - bar;
    const double q = step > 0.0 ? next_grid_line(hit.beat, step, swing) - bar : beat;
    g.setColour(ink(0.5f * a));
    dot(g, X(beat), yt + 4.0f, 2.0f);
    g.setColour(ink(0.25f * a));
    g.drawLine(X(beat), yt + 6.0f, X(q), yg - 9.0f, 1.0f);
    g.setColour(ink(0.85f * a));
    dot(g, X(q), yg - 10.0f, 2.4f);
  }
}

void GridDrawing::paintStill(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth());
  const float h = static_cast<float>(getHeight());
  const float lp = 6.0f;
  const float rp = w - 6.0f;
  const auto X = [&](double b) { return lp + static_cast<float>(b / 4.0) * (rp - lp); };
  const float yt = 8.0f;
  const float yg = h - 16.0f;
  const double step = grid_step_beats(static_cast<int>(std::lround(quantize_.get())));
  const double swing = swing_.get();
  for (int b = 0; b <= 4; ++b) {
    g.setColour(ink(b % 4 == 0 ? 0.6f : 0.3f));
    g.drawLine(X(b), yt - 4.0f, X(b), yg + 4.0f, 1.0f);
  }
  if (step > 0.0) {
    for (int k = 0; k * step < 4.0 - 1e-9; ++k) {
      const bool odd = k % 2 == 1;
      const double pos = k * step + (odd ? step * (2.0 * swing / 100.0 - 1.0) : 0.0);
      g.setColour(ink(odd ? 0.95f : 0.6f));
      g.drawLine(X(pos), yg - 7.0f, X(pos), yg + 3.0f, odd && swing > 50.0 ? 1.6f : 1.0f);
    }
  }
  g.setColour(ink(0.5f));
  g.drawLine(lp, yg + 3.0f, rp, yg + 3.0f, 1.0f);
  g.setFont(font(part_type::kTiny));
  g.setColour(ink(0.4f));
  for (int b = 0; b < 4; ++b) {
    g.drawText(juce::String(b + 1), juce::Rectangle<float>(X(b) + 3.0f, h - 12.0f, 20.0f, 12.0f),
               juce::Justification::centredLeft, false);
  }
}

void GridDrawing::mouseDown(const juce::MouseEvent& e) {
  drag_x_ = e.position.x;
  drag_v0_ = swing_.get();
  if (grid_step_beats(static_cast<int>(std::lround(quantize_.get()))) > 0.0) {
    swing_.begin();
  }
}

void GridDrawing::mouseDrag(const juce::MouseEvent& e) {
  if (grid_step_beats(static_cast<int>(std::lround(quantize_.get()))) > 0.0) {
    swing_.set(std::round(drag_v0_ + (e.position.x - drag_x_) * 0.15f));
    refresh();
  }
}

} // namespace bounce::plugin
