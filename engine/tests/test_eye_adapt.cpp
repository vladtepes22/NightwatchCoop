// SPDX-License-Identifier: GPL-3.0-or-later
// The eye adaptation's time a frame (gpu/shim/engine/eye_adapt_rules.h), run through the game's own two formulas.
#include "eye_adapt_rules.h"
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace E = BbEngine::EyeAdapt;

constexpr float kGame = 1.0f / 60.0f;

/// The exposure after `seconds` of frames of `frame` s, from 0 towards 1, as at 0xbe52b7 (x 0.5, T 0.3).
static double Adapt(double seconds, float frame, bool fixed) {
    double at = 0.0;
    const int frames = int(std::lround(seconds / frame));
    for (int i = 0; i < frames; ++i) {
        const double t = fixed ? E::Step(kGame, frame) : kGame;
        at += (1.0 - at) * (1.0 - std::pow(0.5, t / 0.3));
    }
    return at;
}

int main() {
    // 30 FPS: the game's value to the bit; also below 30 and after a load.
    for (const float frame : {1.0f / 30, 0.05f, 0.5f, 10.0f}) assert(E::Step(kGame, frame) == kGame);
    // A frame time not known (nothing measured yet, or nonsense): the game's value.
    for (const float frame : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        assert(E::Step(kGame, frame) == kGame);
    // Never 0: that halts the picture.
    assert(E::Step(kGame, 1e-9f) > 0.0f);
    // Half of real time at every rate, as on the console.
    for (const float rate : {31.0f, 60.0f, 90.0f, 144.0f, 240.0f, 480.0f})
        assert(std::fabs(E::Step(kGame, 1.0f / rate) * rate - 0.5f) < 1e-4f);
    // The adaptation after half a second: the same at 30, 60, 120, 240; without the fix 60 is at the console's 1 s.
    const double console = Adapt(0.5, 1.0f / 30, false);
    for (const float rate : {30.0f, 60.0f, 120.0f, 240.0f}) assert(std::fabs(Adapt(0.5, 1.0f / rate, true) - console) < 1e-4);
    assert(std::fabs(Adapt(0.5, 1.0f / 60, false) - Adapt(1.0, 1.0f / 30, false)) < 1e-4);
    // Uneven frames add up to the same time as even ones.
    float uneven = 0.0f;
    for (int i = 0; i < 60; ++i) uneven += E::Step(kGame, i % 2 ? 0.005f : 0.015f);
    assert(std::fabs(uneven - 0.3f) < 1e-4f);
    return 0;
}
