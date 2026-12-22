// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/shim/engine/fps_options.h"

#include <cassert>
#include <cstdio>
#include <string>

namespace F = BbEngine::FpsOptions;

int main() {
    assert(F::CustomMin == 30 && F::CustomMax == 1000);
    assert(F::ValidCustom(30) && F::ValidCustom(1000) && F::ValidCustom(45));
    assert(!F::ValidCustom(29) && !F::ValidCustom(1001) && !F::ValidCustom(0) && !F::ValidCustom(-60));
    assert(F::CustomOr("72", 240) == 72 && F::CustomOr("1000", 240) == 1000);
    assert(F::CustomOr("29", 240) == 240 && F::CustomOr("1001", 240) == 240 && F::CustomOr("abc", 60) == 60);
    assert(F::CustomOr(nullptr, 240) == 240 && F::CustomOr("", 240) == 240);

    // Every choice of the launcher (EngineSwitches.cs, BB_BACKGROUND_FPS) is a limit the engine takes as it is.
    for (const int choice : {10, 15, 30, 60, 90, 120, 144, 240, 0}) {
        assert(F::BackgroundLimit(std::to_string(choice).c_str(), false) == unsigned(choice));
    }
    assert(F::BackgroundLimit(nullptr, false) == 30 && F::BackgroundLimit("", false) == 30);
    assert(F::BackgroundLimit("500", false) == 240 && F::BackgroundLimit("-5", false) == 0);
    assert(F::BackgroundLimit("60", true) == 0 && F::BackgroundLimit(nullptr, true) == 0);
    std::puts("fps-options-test: ok");
    return 0;
}
