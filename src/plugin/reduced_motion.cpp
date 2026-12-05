// SPDX-License-Identifier: GPL-3.0-only
#include "reduced_motion.hpp"

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace bounce::plugin {

// B5.7: macOS's "Reduce motion" (System Settings, Accessibility, Display), read through the
// Objective-C runtime so this stays a C++ file: [[NSWorkspace sharedWorkspace]
// accessibilityDisplayShouldReduceMotion] (macOS 10.12 and later). JUCE 8.0.4 has no call
// for it. Elsewhere: false until a platform's setting is wired.
bool system_prefers_reduced_motion() {
#if defined(__APPLE__)
  Class workspace_class = objc_getClass("NSWorkspace");
  if (workspace_class == nullptr) {
    return false;
  }
  using GetObject = id (*)(Class, SEL);
  id workspace = reinterpret_cast<GetObject>(objc_msgSend)(workspace_class,
                                                           sel_registerName("sharedWorkspace"));
  SEL query = sel_registerName("accessibilityDisplayShouldReduceMotion");
  if (workspace == nullptr || !class_respondsToSelector(object_getClass(workspace), query)) {
    return false;
  }
  using GetBool = BOOL (*)(id, SEL);
  return reinterpret_cast<GetBool>(objc_msgSend)(workspace, query) != NO;
#else
  return false;
#endif
}

int system_double_click_ms() {
  constexpr int kJuce = 400; // juce::MouseEvent's own
#if defined(__APPLE__)
  // [NSEvent doubleClickInterval], seconds (a class property, macOS 10.6 and later).
  Class event_class = objc_getClass("NSEvent");
  SEL query = sel_registerName("doubleClickInterval");
  if (event_class == nullptr || class_getClassMethod(event_class, query) == nullptr) {
    return kJuce;
  }
  using GetDouble = double (*)(Class, SEL);
  const double s = reinterpret_cast<GetDouble>(objc_msgSend)(event_class, query);
  if (!(s >= 0.1 && s <= 5.0)) { // the settings' slider spans about 0.15 … 5 s
    return kJuce;
  }
  return static_cast<int>(s * 1000.0 + 0.5);
#else
  return kJuce;
#endif
}

} // namespace bounce::plugin
