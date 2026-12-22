// SPDX-License-Identifier: GPL-3.0-or-later
// HUD bars at any frame rate: the pure rules (hud_bars.cpp). Unit test: ninja -C out/gpu hud-bars-test
//
// The bar update (0x1b58510: HP, stamina, enemies, bosses) takes 1/45 of the maximum (at least 1) off the yellow
// part each call, with no time in it: a 30 FPS value, so the part was gone in half the time at 60. The idea to
// step it by time with the rest carried is BB Vulkan's (lapothecary/bloodborne-pc-vulkan c1b77effd,
// StepHudGaugeFpsInvariant). Here the game still does the whole update; only its start value is moved so that its
// fixed step lands where this frame's share of it would.
//
// The update's other fixed step (a tenth of the maximum added to a fill below the value, then a 1 s hold) never
// runs: the fill equals the last value from the first update on, and then jumps with it. It is left alone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace BbEngine::HudBars {

/// The part of the bar object the update steps (+0x120).
struct State {
    std::int32_t value;  ///< +0x120 the last value
    std::int32_t fill;   ///< +0x124 the fill as shown
    std::int32_t yellow; ///< +0x128 the yellow part's end
    float hold;          ///< +0x12c seconds the yellow part waits
    std::int32_t max;    ///< +0x130
    float carry;         ///< +0x134 ours: the game zeroes it with the rest and never reads it
};
static_assert(sizeof(State) == 0x18 && offsetof(State, carry) == 0x14);

/// What the update is given.
struct Input {
    std::int32_t value;
    std::int32_t second; ///< 0 or more: the yellow part's end is given (the rally part), nothing drains
    std::int32_t max;
};

/// The game's step of the yellow part, a call.
inline std::int32_t GameStep(std::int32_t max) { return std::max(1, max / 45); }

/// How many 1/30 s a frame of `dt` s holds; 1 (the game's own step) for a time that cannot be right.
inline double Frames30(float dt) {
    if (!std::isfinite(dt) || dt <= 0.0f) return 1.0;
    return std::min(double(dt) * 30.0, 4.0);
}

/// Before the game's update: moves `yellow` so that after the game's step it has drained `frames` steps' worth in
/// whole points, the rest carried in the bar. `started`: the bar was drawn before (else the update resets it all).
/// True while the yellow part drains.
inline bool BeforeUpdate(State& bar, const Input& in, bool started, double frames) {
    if (!started) return false;
    if (in.second >= 0 || bar.fill != bar.value || bar.hold > 0.0f || bar.yellow <= in.value) {
        bar.carry = 0.0f;
        return false;
    }
    const std::int64_t step = GameStep(in.max), left = std::int64_t(bar.yellow) - in.value;
    const double kept = bar.carry > -0.01f && bar.carry < 1.0f ? bar.carry : 0.0; // (also not a number)
    const double due = double(step) * frames + kept;
    const auto drain = std::int64_t(std::floor(due + 1e-3)); // 1e-3: a third of a step three times is a step
    if (drain >= left) { // the game ends on the value itself when no more than its step is left
        if (left > step) bar.yellow = std::int32_t(in.value + step);
        bar.carry = 0.0f;
        return true;
    }
    const std::int64_t start = bar.yellow + step - drain;
    if (start > INT32_MAX) return true;
    bar.yellow = std::int32_t(start);
    bar.carry = float(due - double(drain));
    return true;
}

} // namespace BbEngine::HudBars
