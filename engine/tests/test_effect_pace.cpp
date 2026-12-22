// SPDX-License-Identifier: GPL-3.0-or-later
// The emitters' 30 FPS pace (shim/engine/effect_pace_rules.h) with the effects' step as the Live clock hands it out.
#include "effect_pace_rules.h"
#include "live_clock_rules.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace BbEffectPace;

/// The game's emitter (0x284e6b0) over `seconds` at `fps`: test the time, emit, set the next time, add the step.
static int Emissions(int fps, float interval, float speed, bool paced, int seconds = 10) {
    double carry = 0.0;
    float now = 0.0f, next = 0.0f;
    int n = 0;
    for (int i = 0; i < fps * seconds; ++i) {
        const float step = BbEngine::LiveClock::SfxStep(carry, 1.0f / float(fps)) * speed;
        if (now >= next) {
            ++n;
            next = paced && ShortFrame(1.0f / float(fps)) ? NextEmission(now, interval, speed) : now + interval;
        }
        now += step;
    }
    return n;
}

int main() {
    // The game's own: an interval of 0 emits on every update, steps of 0 included.
    assert(Emissions(30, 0.0f, 1.0f, false) == 300);
    assert(Emissions(60, 0.0f, 1.0f, false) == 600);
    assert(Emissions(120, 0.0f, 1.0f, false) == 1200);
    // Paced: as many as at 30, whatever the rate, the interval and the effect's speed.
    for (const float speed : {1.0f, 0.5f, 2.0f})
        for (const float interval : {0.0f, 0.01f, 1.0f / 60.0f, 0.04f, 0.05f, 0.08f, 0.11f, 0.5f}) {
            const int want = Emissions(30, interval, speed, false);
            for (const int fps : {60, 75, 90, 120, 144, 165, 240}) {
                const int got = Emissions(fps, interval, speed, true);
                if (std::abs(got - want) > 2) std::printf("fps %d interval %f speed %f: %d, at 30 %d\n", fps, interval, speed, got, want);
                assert(std::abs(got - want) <= 2);
            }
        }
    // At 30 the rule stands aside.
    assert(!ShortFrame(1.0f / 30.0f) && !ShortFrame(0.05f) && !ShortFrame(0.0f));
    assert(ShortFrame(1.0f / 60.0f) && ShortFrame(1.0f / 120.0f));
    // Off the grid (a node born on a half step): later than now, at most two steps on.
    for (const float now : {0.0f, 1.0f / 60.0f, 0.1f, 7.0f / 60.0f, 33.35f}) {
        const float next = NextEmission(now, 0.0f, 1.0f);
        assert(next > now && next <= now + 2.0f * kFrame30);
    }
    // Values the rule leaves as the game has them.
    const float inf = std::numeric_limits<float>::infinity();
    assert(NextEmission(1.0f, inf, 1.0f) == inf);
    assert(NextEmission(1.0f, 0.5f, 0.0f) == 1.5f);
    assert(NextEmission(1.0f, -0.5f, 1.0f) == 0.5f);
    std::puts("effect-pace-test: ok");
}
