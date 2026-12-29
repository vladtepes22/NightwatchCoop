// SPDX-License-Identifier: GPL-3.0-or-later
// Loading screen pace rules (loading.cpp). The unpaced idea is Lantern 0.9.44 beta 1 (a4b92fcc6, item F8d,
// loading_rules.h Target); ours is the pacer-target half only (BB_LOADING_FPS). Unit test: ninja -C out/gpu loading-rules-test
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace BbEngine::LoadingRules {

/// The game's own loading frame rate: a load is a chain of steps that each take whole frames, so this rate sets much of
/// its length.
inline constexpr int kGameFps = 30;
/// The Live FPS clock's ceiling (its shortest step is 1/240 s): up to it game time still runs with the clock, while a load
/// without any pace can run game time ahead of it.
inline constexpr int kMaxFps = 240;

/// The loading screens' frame rate; 0 = no pace. BB_LOADING_UNPACED "1" / "on" / "true" = 0; BB_LOADING_FPS = that rate
/// (30..240); unset, empty or not a number = the game's 30.
inline int Fps(const char* fps, const char* unpaced) {
    if (unpaced && (!std::strcmp(unpaced, "1") || !std::strcmp(unpaced, "on") || !std::strcmp(unpaced, "true"))) return 0;
    const int asked = fps ? std::atoi(fps) : 0;
    return asked > 0 ? std::clamp(asked, kGameFps, kMaxFps) : kGameFps;
}

/// The pacer's frame time target for a fast-loading screen: 0 = no frame pacing.
inline float Target(int fps) { return fps > 0 ? 1.0f / float(fps) : 0.0f; }

/// The Live FPS clock's interval for the pacer: the loading target while a fast-loading screen is up, else its own.
inline float Interval(float live_interval, bool fast_loading_pace, float loading_target) {
    return fast_loading_pace ? loading_target : live_interval;
}

}
