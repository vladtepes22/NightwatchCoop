// SPDX-License-Identifier: GPL-3.0-or-later
// Loading screen pace rules (loading.cpp). The unpaced idea is Lantern 0.9.44 beta 1 (a4b92fcc6, item F8d,
// loading_rules.h Target); ours is the pacer-target half only, behind BB_LOADING_UNPACED. Unit test: ninja -C out/gpu loading-rules-test
#pragma once

#include <algorithm>
#include <cstring>

namespace BbEngine::LoadingRules {

/// The game's own loading frame time (1/30 s): what fast loading holds a loading screen at by default.
inline constexpr float kGamePace = 1.0f / 30.0f;

/// BB_LOADING_UNPACED: "1" / "on" / "true" = unpaced; unset, empty or anything else = the 30 FPS pace.
inline bool ParseUnpaced(const char* v) {
    return v && (!std::strcmp(v, "1") || !std::strcmp(v, "on") || !std::strcmp(v, "true"));
}

/// The pacer's frame time target for a fast-loading screen: 0 (no frame pacing) when unpaced, else 1/30.
inline float Target(bool unpaced) { return unpaced ? 0.0f : kGamePace; }

/// The Live FPS clock's interval for the pacer while a fast-loading screen is up: the loading target
/// (never faster than 1/30 when paced, 0 when unpaced); the live interval otherwise.
inline float Interval(float live_interval, bool fast_loading_pace, bool unpaced) {
    if (!fast_loading_pace) return live_interval;
    return unpaced ? 0.0f : std::max(live_interval, kGamePace);
}

}
