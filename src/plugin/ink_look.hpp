// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.7: the controls in ink. The editor's paper (white; the dark paper was dropped by the
// user), its ink and the house accent. The controls' type is a conventional sans
// serif (Helvetica Neue on macOS: the user found IM Fell "too hard to read"); IM Fell English
// (D35, SIL Open Font Licence, vendored in assets/fonts and built into the binary) is kept for
// the header's name. Buttons are words, underlined, as the site's links; toggles a small
// inked box; sliders a hairline, firmer up to the value, with a ring for a thumb (the canvas's
// handles); combo boxes a word over a faint rule. The control with the keyboard focus gets
// the site's focus ring (2 px in the accent, set off from the control).

#include "ink_buffer.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

namespace bounce::plugin {

class InkLookAndFeel final : public juce::LookAndFeel_V4 {
public:
  InkLookAndFeel();

  // Sets every colour for the paper; the caller repaints (sendLookAndFeelChange).
  void setPaper(ink::Paper paper);
  ink::Paper paper() const noexcept { return paper_; }

  juce::Colour paperColour() const noexcept { return paper_colour_; }
  juce::Colour inkColour(float alpha = 1.0f) const { return ink_colour_.withAlpha(alpha); }
  juce::Colour accentColour() const noexcept { return accent_; }

  // The controls' type at a JUCE height (px): a conventional sans serif (Helvetica Neue on
  // macOS); `style` is juce::Font's style flags.
  static juce::Font type(float height, int style = juce::Font::plain);
  // The house type, IM Fell English (D35), kept for the header's name only.
  static juce::Font brand(float height, bool italic = false);
  // B1.9: `f` for drawing or measuring `text`, with JUCE's font fallback off when `f` has a
  // glyph for every character of it (fallback would pick `f` for all of them anyway: the same
  // glyphs, the same places). JUCE 8.0.4 checks fallback by making a CoreText font for every
  // character of every text drawn (`isFontSuitableForCodepoint` → `getFontPtr`, L-73); here each
  // character is checked once per typeface. Message thread only.
  static juce::Font forText(juce::Font f, const juce::String& text);

  juce::Font getLabelFont(juce::Label&) override;
  juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
  juce::Font getComboBoxFont(juce::ComboBox&) override;
  juce::Font getPopupMenuFont() override;
  juce::Font getSliderPopupFont(juce::Slider&) override;

  void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& background,
                            bool highlighted, bool down) override;
  void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
  void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted,
                        bool down) override;

  void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                        float minSliderPos, float maxSliderPos, juce::Slider::SliderStyle,
                        juce::Slider&) override;
  juce::Label* createSliderTextBox(juce::Slider&) override;

  void drawComboBox(juce::Graphics&, int width, int height, bool down, int buttonX, int buttonY,
                    int buttonW, int buttonH, juce::ComboBox&) override;
  void positionComboBoxText(juce::ComboBox&, juce::Label&) override;

  void drawPopupMenuBackground(juce::Graphics&, int width, int height) override;
  void drawPopupMenuItem(juce::Graphics&, const juce::Rectangle<int>& area, bool separator,
                         bool active, bool highlighted, bool ticked, bool hasSubMenu,
                         const juce::String& text, const juce::String& shortcut,
                         const juce::Drawable* icon, const juce::Colour* textColour) override;
  void drawPopupMenuSectionHeaderWithOptions(juce::Graphics&, const juce::Rectangle<int>& area,
                                             const juce::String& name,
                                             const juce::PopupMenu::Options&) override;

  juce::Rectangle<int> getTooltipBounds(const juce::String& tip, juce::Point<int> screenPos,
                                        juce::Rectangle<int> parentArea) override;
  void drawTooltip(juce::Graphics&, const juce::String& text, int width, int height) override;

  void drawCornerResizer(juce::Graphics&, int w, int h, bool mouseOver, bool dragging) override;
  void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
  void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;

private:
  // The site's focus ring: 2 px in the accent, `gap` px outside `r`.
  void focusRing(juce::Graphics&, juce::Rectangle<float> r, float gap = 3.0f) const;

  ink::Paper paper_ = ink::Paper::White;
  juce::Colour paper_colour_;
  juce::Colour ink_colour_;
  juce::Colour accent_;
};

} // namespace bounce::plugin
