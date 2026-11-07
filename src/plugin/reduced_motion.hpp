// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace bounce::plugin {

// B5.7: true when the system asks for reduced motion (macOS: Accessibility, Display, Reduce
// motion). Message thread; cheap enough to ask about once a second.
bool system_prefers_reduced_motion();

} // namespace bounce::plugin
