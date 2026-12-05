// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace bounce::plugin {

// B5.7: true when the system asks for reduced motion (macOS: Accessibility, Display, Reduce
// motion). Message thread; cheap enough to ask about once a second.
bool system_prefers_reduced_motion();

// The system's double-click interval, in milliseconds (macOS: Keyboard / Mouse settings,
// "Double-click speed"; 500 ms by default). JUCE 8.0.4 counts double-clicks within a fixed
// 400 ms and never asks the system. Elsewhere, or when it cannot be read: 400 (JUCE's).
int system_double_click_ms();

} // namespace bounce::plugin
