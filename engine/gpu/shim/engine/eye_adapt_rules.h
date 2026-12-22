// SPDX-License-Identifier: GPL-3.0-or-later
// The time a frame gives the picture's eye adaptation: the pure rule (eye_adapt.cpp). Unit test: eye-adapt-test.
#pragma once
#include <algorithm>
#include <cmath>

namespace BbEngine::EyeAdapt {
constexpr float kFrame30 = 1.0f / 30.0f;
/// Never 0: YEBIS takes a time of 0 as a halted picture (0xbe96ee) and divides by it (0xbe4bf4, 0xbe5c92).
constexpr float kShortest = 1.0f / 1000.0f;

/// `game`: the time the game hands over each frame (1/60 s, half of its 1/30 s frame). `frame`: the frame's measured
/// length. The same share of a frame of any length, so a second adapts as much as at 30 FPS. A frame of 1/30 s or
/// longer (a dip, the first one after a load) gives the game's own value, as the console does; so does a frame time
/// that is not known.
inline float Step(float game, float frame) {
    if (!std::isfinite(game) || !std::isfinite(frame) || !(frame > 0.0f) || frame >= kFrame30) return game;
    return game * (std::max(frame, kShortest) / kFrame30);
}
} // namespace BbEngine::EyeAdapt
