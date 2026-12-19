// SPDX-License-Identifier: GPL-3.0-or-later
// The frame limit options (Lantern 0.9.44 beta 1, ported): the launcher's custom frame limit and the
// background frame rate choices, as pure rules. A custom limit only changes the cap value (BB_FPS_LIMIT);
// the Live clock and the co-op present keep their own pacing. Test: ninja -C out/gpu fps-options-test.
#pragma once

#include <algorithm>
#include <cstdlib>

namespace BbEngine::FpsOptions {

/// The custom frame limit the launcher offers (BB_FPS=uncap + BB_FPS_LIMIT=n).
inline constexpr int CustomMin = 30, CustomMax = 1000;
inline bool ValidCustom(int fps) { return fps >= CustomMin && fps <= CustomMax; }
/// A limit text from the environment: the number when it is in range, else `fallback`.
inline int CustomOr(const char* text, int fallback) {
    const int value = text ? std::atoi(text) : 0;
    return ValidCustom(value) ? value : fallback;
}

/// BB_BACKGROUND_FPS: the rate while the window is in the background (0 = no limit). The launcher's list.
inline constexpr int BackgroundDefault = 30, BackgroundMax = 240;
inline constexpr int BackgroundChoices[] = {10, 15, 30, 60, 90, 120, 144, 240, 0};

/// The limit a BB_BACKGROUND_FPS text asks for; online play is never limited.
inline unsigned BackgroundLimit(const char* text, bool online) {
    if (online) return 0u;
    if (!text || !text[0]) return unsigned(BackgroundDefault);
    return unsigned(std::clamp(std::atoi(text), 0, BackgroundMax));
}

}  // namespace BbEngine::FpsOptions
