// SPDX-License-Identifier: GPL-3.0-or-later
// Loading screen pace rules (shim/engine/loading_rules.h; idea from Lantern 0.9.44 beta 1, a4b92fcc6).
#include "loading_rules.h"
#include <cassert>

namespace R = BbEngine::LoadingRules;

int main() {
    assert(R::ParseUnpaced("1") && R::ParseUnpaced("on") && R::ParseUnpaced("true"));
    assert(!R::ParseUnpaced(nullptr) && !R::ParseUnpaced("") && !R::ParseUnpaced("0") && !R::ParseUnpaced("off"));
    assert(R::Target(false) == R::kGamePace);
    assert(R::Target(true) == 0.0f);
    // Not a fast-loading screen: the live interval is left alone, unpaced or not.
    assert(R::Interval(1.0f / 60, false, false) == 1.0f / 60);
    assert(R::Interval(1.0f / 60, false, true) == 1.0f / 60);
    // Paced: never faster than the game's 1/30.
    assert(R::Interval(1.0f / 60, true, false) == R::kGamePace);
    assert(R::Interval(1.0f / 240, true, false) == R::kGamePace);
    assert(R::Interval(0.05f, true, false) == 0.05f);
    // Unpaced: no target at all.
    assert(R::Interval(1.0f / 60, true, true) == 0.0f);
    return 0;
}
