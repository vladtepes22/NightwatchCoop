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

    // Every background choice is a limit the engine takes as it is; the new ones are in.
    bool seen[] = {false, false, false, false};
    const int wanted[] = {90, 120, 144, 240};
    for (const int choice : F::BackgroundChoices) {
        assert(choice >= 0 && choice <= F::BackgroundMax);
        assert(F::BackgroundLimit(std::to_string(choice).c_str(), false) == unsigned(choice));
        for (int i = 0; i < 4; ++i) seen[i] |= choice == wanted[i];
    }
    for (const bool s : seen) assert(s);
    assert(F::BackgroundChoices[sizeof(F::BackgroundChoices) / sizeof(int) - 1] == 0);  // "No limit" stays last
    assert(F::BackgroundLimit(nullptr, false) == 30 && F::BackgroundLimit("", false) == 30);
    assert(F::BackgroundLimit("500", false) == 240 && F::BackgroundLimit("-5", false) == 0);
    assert(F::BackgroundLimit("60", true) == 0 && F::BackgroundLimit(nullptr, true) == 0);
    std::puts("fps-options-test: ok");
    return 0;
}
