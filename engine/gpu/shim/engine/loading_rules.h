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
/// Fast loading's own rate under the Live FPS clock, solo and in a party: well inside the clock's ceiling below, and few
/// enough frames to leave a small CPU to the loading threads. The player's frame limit still holds below it.
inline constexpr int kFastFps = 120;
/// The Live FPS clock's ceiling (its shortest step is 1/240 s): up to it game time still runs with the clock, while a load
/// without any pace can run game time ahead of it.
inline constexpr int kMaxFps = 240;

/// The loading screens' frame rate; 0 = no pace. BB_LOADING_UNPACED "1" / "on" / "true" = 0; BB_LOADING_FPS = that rate
/// (30..240); unset, empty or not a number = kFastFps, or the game's 30 without the Live FPS clock (the other frame-rate
/// patches' steps do not follow a frame shorter than their target).
inline int Fps(const char* fps, const char* unpaced, bool live_clock) {
    if (unpaced && (!std::strcmp(unpaced, "1") || !std::strcmp(unpaced, "on") || !std::strcmp(unpaced, "true"))) return 0;
    const int asked = fps ? std::atoi(fps) : 0;
    if (asked > 0) return std::clamp(asked, kGameFps, kMaxFps);
    return live_clock ? kFastFps : kGameFps;
}

/// The pacer's frame time target for a fast-loading screen: 0 = no frame pacing.
inline float Target(int fps) { return fps > 0 ? 1.0f / float(fps) : 0.0f; }

/// The Live FPS clock's interval for the pacer: the loading target while a fast-loading screen is up, else its own.
inline float Interval(float live_interval, bool fast_loading_pace, float loading_target) {
    return fast_loading_pace ? loading_target : live_interval;
}

}
