// SPDX-License-Identifier: GPL-3.0-or-later
// Effect emitters at the 30 FPS pace: the pure rule (bbport_effect_pace.cpp). Unit test: effect-pace-test.
#pragma once

#include <algorithm>
#include <cmath>

namespace BbEffectPace {

constexpr float kFrame30 = 1.0f / 30.0f;

/// An effect emitter emits when its node's time has reached the next emission, and then sets that to now + the
/// interval (0x284eb2d). At 30 FPS the node's time only takes whole steps of 1/30 s x the effect's speed, so an
/// emission waits for the first step at or past its time: an interval of 0 is 30 a second, one of 1/20 s is 15. With
/// shorter steps, or steps of 0, the same data emit more often. This is the time of the step the emission would have
/// had at 30, a little early against rounding, and always at least one such step after `now`.
/// (The idea of a 1/30 s floor for these emitters: BB Vulkan 45c722499, GPL; the step grid is ours.)
inline float NextEmission(float now, float interval, float speed) {
    const float plain = now + interval;
    if (!std::isfinite(plain) || !(interval >= 0.0f) || !(now >= 0.0f)) return plain;
    if (!std::isfinite(speed) || !(speed > 0.0f)) return plain;
    const double step = double(kFrame30) * double(speed);
    const double first = std::floor(double(now) / step + 0.05) + 1.0;
    const double due = std::ceil(double(plain) / step - 0.05);
    return float((std::max(first, due) - 0.05) * step);
}

/// The frame is shorter than the game's 1/30 s (else nothing is changed).
inline bool ShortFrame(float dt) { return std::isfinite(dt) && dt > 0.0f && dt < kFrame30 * 0.98f; }

} // namespace BbEffectPace
