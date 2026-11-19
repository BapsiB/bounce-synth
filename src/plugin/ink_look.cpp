// SPDX-License-Identifier: GPL-3.0-only
#include "ink_look.hpp"

#include "BinaryData.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>

namespace bounce::plugin {

namespace {

// The house accent (site.css: links on hover, the focus ring); lighter on dark paper.
juce::Colour accent_for(ink::Paper p) {
  return p == ink::Paper::Dark ? juce::Colour(0xff9cba86) : juce::Colour(0xff4c6b3c);
}

juce::Colour colour_of(const ink::Rgb& c) { return juce::Colour(c.r, c.g, c.b); }

const juce::Typeface::Ptr& fell_roman() {
  static const juce::Typeface::Ptr face = juce::Typeface::createSystemTypefaceFor(
      BinaryData::IMFeENrm28P_ttf, static_cast<size_t>(BinaryData::IMFeENrm28P_ttfSize));
  return face;
}

const juce::Typeface::Ptr& fell_italic() {
  static const juce::Typeface::Ptr face = juce::Typeface::createSystemTypefaceFor(
      BinaryData::IMFeENit28P_ttf, static_cast<size_t>(BinaryData::IMFeENit28P_ttfSize));
  return face;
}

// The controls' type: Helvetica Neue where it is installed (every Mac), else the system's
// sans serif. The user, on IM Fell for the controls: "too hard to read. try something more
// conventional".
const juce::String& ui_face() {
  static const juce::String name = [] {
    const auto names = juce::Font::findAllTypefaceNames();
    return names.contains("Helvetica Neue") ? juce::String("Helvetica Neue")
                                            : juce::Font::getDefaultSansSerifFontName();
  }();
  return name;
}

float alpha_for(const juce::Component& c) { return c.isEnabled() ? 1.0f : 0.38f; }

} // namespace

InkLookAndFeel::InkLookAndFeel() { setPaper(ink::Paper::White); }

juce::Font InkLookAndFeel::type(float height, int style) {
  return juce::Font(juce::FontOptions(ui_face(), height, style));
}

juce::Font InkLookAndFeel::brand(float height, bool italic) {
  const auto& face = italic ? fell_italic() : fell_roman();
  if (face == nullptr) {
    return juce::Font(juce::FontOptions(juce::Font::getDefaultSerifFontName(), height,
                                        italic ? juce::Font::italic : juce::Font::plain));
  }
  return juce::Font(juce::FontOptions(face).withHeight(height));
}

juce::Font InkLookAndFeel::forText(juce::Font f, const juce::String& text) {
  const auto face = f.getTypefacePtr();
  if (face == nullptr || !f.getFallbackEnabled()) {
    return f;
  }
  // Whether the typeface has each character, as JUCE's fallback would judge it: asked once.
  static std::map<juce::String, std::unordered_map<juce::juce_wchar, bool>> covered;
  auto& has = covered[face->getName() + "|" + face->getStyle()];
  for (auto p = text.getCharPointer(); !p.isEmpty();) {
    const juce::juce_wchar c = p.getAndAdvance();
    auto it = has.find(c);
    if (it == has.end()) {
      const auto pick = f.findSuitableFontForText(juce::String::charToString(c));
      const auto pick_face = pick.getTypefacePtr();
      const bool same = pick_face == face ||
                        (pick_face != nullptr && pick_face->getName() == face->getName() &&
                         pick_face->getStyle() == face->getStyle());
      it = has.emplace(c, same).first;
    }
    if (!it->second) {
      return f; // a character from another font: JUCE's fallback finds it
    }
  }
  f.setFallbackEnabled(false);
  return f;
}

void InkLookAndFeel::setPaper(ink::Paper paper) {
  paper_ = paper;
  const auto& style = ink::paper_style(paper);
  paper_colour_ = colour_of(style.paper);
  ink_colour_ = colour_of(style.ink);
  accent_ = accent_for(paper);
  const auto clear = juce::Colours::transparentBlack;

  setColour(juce::ResizableWindow::backgroundColourId, paper_colour_);
  setColour(juce::Label::textColourId, ink_colour_);
  setColour(juce::Label::backgroundColourId, clear);
  setColour(juce::Label::outlineColourId, clear);
  setColour(juce::Label::textWhenEditingColourId, ink_colour_);
  setColour(juce::Label::backgroundWhenEditingColourId, paper_colour_);
  setColour(juce::Label::outlineWhenEditingColourId, accent_);
  setColour(juce::TextButton::buttonColourId, clear);
  setColour(juce::TextButton::buttonOnColourId, clear);
  setColour(juce::TextButton::textColourOffId, ink_colour_);
  setColour(juce::TextButton::textColourOnId, ink_colour_);
  setColour(juce::ToggleButton::textColourId, ink_colour_);
  setColour(juce::ToggleButton::tickColourId, ink_colour_);
  setColour(juce::ToggleButton::tickDisabledColourId, ink_colour_.withAlpha(0.38f));
  setColour(juce::Slider::textBoxTextColourId, ink_colour_);
  setColour(juce::Slider::textBoxBackgroundColourId, clear);
  setColour(juce::Slider::textBoxOutlineColourId, clear);
  setColour(juce::Slider::textBoxHighlightColourId, ink_colour_.withAlpha(0.15f));
  setColour(juce::Slider::thumbColourId, ink_colour_);
  setColour(juce::Slider::trackColourId, ink_colour_);
  setColour(juce::Slider::backgroundColourId, ink_colour_.withAlpha(0.35f));
  setColour(juce::ComboBox::textColourId, ink_colour_);
  setColour(juce::ComboBox::backgroundColourId, clear);
  setColour(juce::ComboBox::outlineColourId, ink_colour_.withAlpha(0.45f));
  setColour(juce::ComboBox::arrowColourId, ink_colour_);
  setColour(juce::ComboBox::focusedOutlineColourId, accent_);
  setColour(juce::PopupMenu::backgroundColourId, paper_colour_);
  setColour(juce::PopupMenu::textColourId, ink_colour_);
  setColour(juce::PopupMenu::highlightedBackgroundColourId, ink_colour_.withAlpha(0.08f));
  setColour(juce::PopupMenu::highlightedTextColourId, accent_);
  setColour(juce::PopupMenu::headerTextColourId, ink_colour_);
  setColour(juce::TextEditor::backgroundColourId, paper_colour_);
  setColour(juce::TextEditor::textColourId, ink_colour_);
  setColour(juce::TextEditor::highlightColourId, ink_colour_.withAlpha(0.15f));
  setColour(juce::TextEditor::highlightedTextColourId, ink_colour_);
  setColour(juce::TextEditor::outlineColourId, ink_colour_.withAlpha(0.45f));
  setColour(juce::TextEditor::focusedOutlineColourId, accent_);
  setColour(juce::CaretComponent::caretColourId, ink_colour_);
  setColour(juce::TooltipWindow::backgroundColourId, paper_colour_);
  setColour(juce::TooltipWindow::textColourId, ink_colour_);
  setColour(juce::TooltipWindow::outlineColourId, ink_colour_);
}

void InkLookAndFeel::focusRing(juce::Graphics& g, juce::Rectangle<float> r, float gap) const {
  g.setColour(accent_);
  g.drawRoundedRectangle(r.expanded(gap), 3.0f, 2.0f);
}

// ---- type --------------------------------------------------------------------------------

juce::Font InkLookAndFeel::getLabelFont(juce::Label& label) {
  const auto f = label.getFont();
  return type(f.getHeight(), f.getStyleFlags());
}

juce::Font InkLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight) {
  return type(std::min(15.0f, static_cast<float>(buttonHeight) * 0.62f));
}

juce::Font InkLookAndFeel::getComboBoxFont(juce::ComboBox& box) {
  return type(std::min(15.0f, static_cast<float>(box.getHeight()) * 0.62f));
}

juce::Font InkLookAndFeel::getPopupMenuFont() { return type(15.0f); }

juce::Font InkLookAndFeel::getSliderPopupFont(juce::Slider&) { return type(13.0f); }

// ---- buttons: words, as the site's links ------------------------------------------------

void InkLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&,
                                          bool, bool) {
  if (b.hasKeyboardFocus(false)) {
    focusRing(g, b.getLocalBounds().toFloat().reduced(4.0f), 1.0f);
  }
}

void InkLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool highlighted,
                                    bool down) {
  const auto font = getTextButtonFont(b, b.getHeight());
  const auto colour = (highlighted || down) && b.isEnabled() ? accent_ : ink_colour_;
  g.setColour(colour.withMultipliedAlpha(alpha_for(b)));
  g.setFont(font);
  const auto area = b.getLocalBounds().toFloat();
  const auto text = b.getButtonText();
  g.drawText(text, area, juce::Justification::centred, false);
  // Underlined, 5 px under the text's baseline at the site's size (text-underline-offset).
  const float w = juce::GlyphArrangement::getStringWidth(font, text);
  const float base = area.getCentreY() + font.getAscent() * 0.5f - font.getDescent() * 0.5f;
  const float y = std::round(base + 3.0f) + 0.5f;
  g.fillRect(juce::Rectangle<float>(area.getCentreX() - 0.5f * w, y - 0.5f, w,
                                    down ? 1.5f : 1.0f));
}

void InkLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool highlighted,
                                      bool down) {
  const float a = alpha_for(b);
  const auto area = b.getLocalBounds().toFloat();
  const float side = 13.0f;
  const juce::Rectangle<float> box(area.getX() + 4.0f, area.getCentreY() - side * 0.5f, side,
                                   side);
  if (b.hasKeyboardFocus(false)) {
    focusRing(g, area.reduced(1.0f, 4.0f), 1.0f);
  }
  const auto pen = (highlighted || down) && b.isEnabled() ? accent_ : ink_colour_;
  g.setColour(paper_colour_);
  g.fillRect(box);
  g.setColour(pen.withMultipliedAlpha(a));
  g.drawRect(box, 1.1f);
  if (b.getToggleState()) {
    // A tick, as a pen would make it.
    juce::Path tick;
    tick.startNewSubPath(box.getX() + side * 0.18f, box.getY() + side * 0.52f);
    tick.lineTo(box.getX() + side * 0.42f, box.getY() + side * 0.80f);
    tick.lineTo(box.getX() + side * 0.88f, box.getY() + side * 0.14f);
    g.strokePath(tick, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));
  }
  g.setColour(ink_colour_.withMultipliedAlpha(a));
  g.setFont(forText(type(std::min(15.0f, area.getHeight() * 0.62f)), b.getButtonText()));
  g.drawText(b.getButtonText(), area.withTrimmedLeft(side + 11.0f),
             juce::Justification::centredLeft, true);
}

// ---- sliders: a line of grains and a ring ------------------------------------------------

void InkLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                      float sliderPos, float minSliderPos, float maxSliderPos,
                                      juce::Slider::SliderStyle style, juce::Slider& s) {
  if (style != juce::Slider::LinearHorizontal) {
    LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minSliderPos,
                                     maxSliderPos, style, s);
    return;
  }
  const float a = alpha_for(s);
  const float cy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
  const float x0 = static_cast<float>(x);
  const float x1 = static_cast<float>(x + width);
  const float thumb = std::clamp(sliderPos, x0, x1);

  // The track: a hairline along the whole length, a firmer line up to the value (the user:
  // "sliders should be made of continuous lines instead of particles").
  g.setColour(ink_colour_.withAlpha(0.3f * a));
  g.fillRect(juce::Rectangle<float>(x0, cy - 0.5f, x1 - x0, 1.0f));
  g.setColour(ink_colour_.withAlpha(0.9f * a));
  g.fillRect(juce::Rectangle<float>(x0, cy - 1.0f, thumb - x0, 2.0f));

  // The thumb: a paper ring, as the canvas's handles.
  const bool active = s.isEnabled() && (s.isMouseOverOrDragging() || s.isMouseButtonDown());
  const float r = 6.0f;
  const juce::Rectangle<float> ring(thumb - r, cy - r, 2.0f * r, 2.0f * r);
  g.setColour(paper_colour_);
  g.fillEllipse(ring);
  g.setColour((active ? accent_ : ink_colour_).withMultipliedAlpha(a));
  g.drawEllipse(ring, active ? 1.8f : 1.3f);
  if (s.hasKeyboardFocus(false)) {
    g.setColour(accent_);
    g.drawEllipse(ring.expanded(3.5f), 2.0f);
  }
}

juce::Label* InkLookAndFeel::createSliderTextBox(juce::Slider& s) {
  auto* l = LookAndFeel_V4::createSliderTextBox(s);
  // On the Tab path after its slider (a value can be typed: "C3" for the Root): named for
  // screen readers.
  l->setTitle(s.getTitle().isNotEmpty() ? s.getTitle() + " value" : juce::String("Value"));
  l->setFont(juce::FontOptions(16.0f));
  l->setColour(juce::Label::outlineColourId, juce::Colours::transparentBlack);
  l->setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
  l->setColour(juce::Label::textColourId, ink_colour_);
  l->setColour(juce::Label::outlineWhenEditingColourId, accent_);
  l->setColour(juce::Label::backgroundWhenEditingColourId, paper_colour_);
  l->setColour(juce::TextEditor::backgroundColourId, paper_colour_);
  l->setColour(juce::TextEditor::textColourId, ink_colour_);
  l->setColour(juce::TextEditor::highlightColourId, ink_colour_.withAlpha(0.15f));
  l->setColour(juce::TextEditor::focusedOutlineColourId, accent_);
  l->setColour(juce::TextEditor::outlineColourId, ink_colour_.withAlpha(0.45f));
  l->setColour(juce::CaretComponent::caretColourId, ink_colour_);
  return l;
}

// ---- combo boxes: a word over a faint rule -----------------------------------------------

void InkLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool down, int, int,
                                  int, int, juce::ComboBox& box) {
  const float a = alpha_for(box);
  const auto area = juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width),
                                           static_cast<float>(height));
  if (box.hasKeyboardFocus(true)) {
    focusRing(g, area.reduced(1.0f, 2.0f), 0.0f);
  }
  const bool active = box.isEnabled() && (down || box.isMouseOver(true));
  const auto pen = active ? accent_ : ink_colour_;
  // The rule: a dotted line of grains under the word.
  g.setColour(pen.withAlpha((active ? 0.9f : 0.45f) * a));
  const float ry = area.getBottom() - 4.0f;
  for (float px = 4.0f; px < area.getRight() - 4.0f; px += 2.5f) {
    g.fillEllipse(px, ry, 1.1f, 1.1f);
  }
  // The arrow, a small pen stroke.
  const float cx = area.getRight() - 11.0f;
  const float cy = area.getCentreY();
  juce::Path arrow;
  arrow.startNewSubPath(cx - 4.0f, cy - 2.0f);
  arrow.lineTo(cx, cy + 2.5f);
  arrow.lineTo(cx + 4.0f, cy - 2.0f);
  g.setColour(pen.withMultipliedAlpha(a));
  g.strokePath(arrow, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved,
                                           juce::PathStrokeType::rounded));
}

void InkLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
  label.setBounds(2, 0, box.getWidth() - 22, box.getHeight() - 2);
  label.setFont(getComboBoxFont(box));
  label.setColour(juce::Label::textColourId, ink_colour_); // dimmed by the label when disabled
}

// ---- popup menus and tooltips: paper with an ink edge, as the site's dialog -------------

void InkLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height) {
  g.fillAll(paper_colour_);
  g.setColour(ink_colour_);
  g.drawRect(0, 0, width, height, 1);
}

void InkLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                       bool separator, bool active, bool highlighted, bool ticked,
                                       bool hasSubMenu, const juce::String& text,
                                       const juce::String& shortcut, const juce::Drawable* icon,
                                       const juce::Colour* textColour) {
  if (separator) { // B6.1: a hairline, as the rack's rules
    g.setColour(ink_colour_.withAlpha(0.15f));
    g.fillRect(juce::Rectangle<float>(area.toFloat().getX() + 10.0f, area.getCentreY() - 0.5f,
                                      static_cast<float>(area.getWidth()) - 20.0f, 1.0f));
    return;
  }
  if (hasSubMenu || icon != nullptr) {
    LookAndFeel_V4::drawPopupMenuItem(g, area, separator, active, highlighted, ticked,
                                      hasSubMenu, text, shortcut, icon, textColour);
    return;
  }
  auto r = area.toFloat().reduced(1.0f, 0.0f);
  if (highlighted && active) {
    g.setColour(ink_colour_.withAlpha(0.08f));
    g.fillRect(r);
  }
  const auto pen = highlighted && active ? accent_ : ink_colour_;
  g.setColour(pen.withMultipliedAlpha(active ? 1.0f : 0.38f));
  if (ticked) {
    const float d = 5.0f;
    g.fillEllipse(r.getX() + 9.0f, r.getCentreY() - d * 0.5f, d, d);
  }
  g.setFont(getPopupMenuFont());
  auto text_area = r.withTrimmedLeft(24.0f).withTrimmedRight(12.0f);
  // B6.1: the item's hint (a preset's about), small and faint at the right.
  if (shortcut.isNotEmpty()) {
    const auto hint = forText(type(12.5f), shortcut);
    const float hw = juce::GlyphArrangement::getStringWidth(hint, shortcut);
    const float name_w = juce::GlyphArrangement::getStringWidth(getPopupMenuFont(), text);
    const auto hint_area = text_area.withTrimmedLeft(std::min(name_w + 24.0f, text_area.getWidth()));
    g.drawText(text, text_area, juce::Justification::centredLeft, true);
    g.setColour(ink_colour_.withAlpha(active ? 0.5f : 0.25f));
    g.setFont(hint);
    g.drawText(shortcut, hint_area.withLeft(std::max(hint_area.getX(), hint_area.getRight() - hw)),
               juce::Justification::centredRight, true);
    return;
  }
  g.drawText(text, text_area, juce::Justification::centredLeft, true);
}

// B6.1: a section's title in small spaced capitals, as the rack's panel titles.
void InkLookAndFeel::drawPopupMenuSectionHeaderWithOptions(juce::Graphics& g,
                                                           const juce::Rectangle<int>& area,
                                                           const juce::String& name,
                                                           const juce::PopupMenu::Options&) {
  const auto f = type(10.5f, juce::Font::bold).withExtraKerningFactor(0.14f);
  g.setColour(ink_colour_.withAlpha(0.5f));
  g.setFont(forText(f, name.toUpperCase()));
  g.drawText(name.toUpperCase(), area.toFloat().withTrimmedLeft(24.0f).withTrimmedTop(6.0f),
             juce::Justification::centredLeft, false);
}

juce::Rectangle<int> InkLookAndFeel::getTooltipBounds(const juce::String& tip,
                                                      juce::Point<int> screenPos,
                                                      juce::Rectangle<int> parentArea) {
  const auto font = type(14.0f);
  juce::AttributedString s;
  s.append(tip, font, ink_colour_);
  juce::TextLayout layout;
  layout.createLayoutWithBalancedLineLengths(s, 320.0f);
  const int w = static_cast<int>(std::ceil(layout.getWidth())) + 22;
  const int h = static_cast<int>(std::ceil(layout.getHeight())) + 14;
  return juce::Rectangle<int>(screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12)
                                                                     : screenPos.x + 24,
                              screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6)
                                                                     : screenPos.y + 6,
                              w, h)
      .constrainedWithin(parentArea);
}

void InkLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width,
                                 int height) {
  g.fillAll(paper_colour_);
  g.setColour(ink_colour_);
  g.drawRect(0, 0, width, height, 1);
  juce::AttributedString s;
  s.append(text, type(14.0f), ink_colour_);
  juce::TextLayout layout;
  layout.createLayoutWithBalancedLineLengths(s, 320.0f);
  layout.draw(g, juce::Rectangle<float>(11.0f, 7.0f, static_cast<float>(width) - 22.0f,
                                        static_cast<float>(height) - 14.0f));
}

// ---- the rest ----------------------------------------------------------------------------

void InkLookAndFeel::drawCornerResizer(juce::Graphics& g, int w, int h, bool mouseOver,
                                       bool dragging) {
  // Three short hatches of grains in the corner.
  g.setColour((mouseOver || dragging ? accent_ : ink_colour_).withAlpha(0.6f));
  const float fw = static_cast<float>(w);
  const float fh = static_cast<float>(h);
  for (int i = 1; i <= 3; ++i) {
    const float k = static_cast<float>(i) * 0.25f;
    for (float t = 0.0f; t <= 1.0f; t += 0.12f) {
      const float px = fw - 2.0f - (fw - 2.0f) * k * t;
      const float py = fh - 2.0f - (fh - 2.0f) * k * (1.0f - t);
      g.fillEllipse(px - 0.6f, py - 0.6f, 1.2f, 1.2f);
    }
  }
}

void InkLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int, int, juce::TextEditor&) {
  g.fillAll(paper_colour_);
}

void InkLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height,
                                           juce::TextEditor& ed) {
  g.setColour(ed.hasKeyboardFocus(true) ? accent_ : ink_colour_.withAlpha(0.45f));
  g.drawRect(0, 0, width, height, ed.hasKeyboardFocus(true) ? 2 : 1);
}

} // namespace bounce::plugin
