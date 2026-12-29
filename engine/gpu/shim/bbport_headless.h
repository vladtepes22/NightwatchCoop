// SPDX-License-Identifier: GPL-2.0-or-later
// Test mode: a hidden, unfocusable Vulkan surface; no presentation or graphics draws.
// Compute, guest memory, fences and game logic still run for multiplayer tests.
#pragma once
#include <cstdlib>
namespace BbHeadless {
inline bool On() {
    static const bool enabled=[] { const char* value=std::getenv("BB_HEADLESS"); return value && value[0]=='1'; }();
    return enabled;
}
/// BB_HEADLESS_DRAWS=1: a hidden run records and submits its graphics draws too (still nothing presented),
/// for counts and validation of what only draws reach.
inline bool SkipsDraws() {
    static const bool skips=[] { const char* value=std::getenv("BB_HEADLESS_DRAWS"); return On() && !(value && value[0]=='1'); }();
    return skips;
}
}
