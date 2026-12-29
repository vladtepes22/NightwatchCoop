// SPDX-License-Identifier: GPL-3.0-or-later
// Loading screen pace rules (shim/engine/loading_rules.h; idea from Lantern 0.9.44 beta 1, a4b92fcc6).
#include "live_clock_rules.h"
#include "loading_rules.h"
#include <cassert>

namespace R = BbEngine::LoadingRules;

int main() {
    // Nothing asked for: the game's 30.
    assert(R::Fps(nullptr, nullptr) == R::kGameFps && R::Fps("", "0") == R::kGameFps && R::Fps("x", "off") == R::kGameFps);
    // Asked for: kept in range.
    assert(R::Fps("60", nullptr) == 60 && R::Fps("5", nullptr) == R::kGameFps && R::Fps("999", nullptr) == R::kMaxFps);
    for (const char* on : {"1", "on", "true"}) assert(R::Fps("60", on) == 0);
    // Never faster than the Live FPS clock's shortest step: game time does not outrun the clock on a paced load.
    assert(R::kMaxFps <= BbEngine::LiveClock::LiveCeiling);
    assert(R::Target(30) == 1.0f / 30 && R::Target(120) == 1.0f / 120 && R::Target(0) == 0.0f);
    // Not a fast-loading screen: the live interval is left alone.
    assert(R::Interval(1.0f / 60, false, R::Target(30)) == 1.0f / 60);
    assert(R::Interval(1.0f / 240, true, R::Target(30)) == 1.0f / 30);
    assert(R::Interval(1.0f / 60, true, R::Target(120)) == 1.0f / 120);
    assert(R::Interval(1.0f / 60, true, 0.0f) == 0.0f);
    return 0;
}
