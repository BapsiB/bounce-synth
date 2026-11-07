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

} // namespace bounce::plugin
