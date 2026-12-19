// SPDX-License-Identifier: GPL-2.0-or-later
// HDR on and off without a restart (gpu/shim/hdr_live_rules.h).
#include <cassert>
#include <cstdio>

#include "gpu/shim/hdr_live_rules.h"

using namespace BbHdrLive;

int main() {
    // Live unless a frame generation swapchain or Native+'s 16-bit chain is in the way.
    static_assert(Live(false, false));
    assert(!Live(true, false));
    assert(!Live(false, true));
    assert(!Live(true, true));

    // No change: never a restart, never a recreate.
    for (int i = 0; i < 8; ++i) {
        const bool on = i & 1, fg = i & 2, n16 = i & 4;
        assert(!NeedsRestart(on, on, fg, n16));
        assert(!Recreate(on, on, fg, n16));
    }
    // A change: live -> recreate, no restart; blocked -> restart, no recreate.
    for (int i = 0; i < 8; ++i) {
        const bool on = i & 1, fg = i & 2, n16 = i & 4;
        const bool live = !fg && !n16;
        assert(Recreate(on, !on, fg, n16) == live);
        assert(NeedsRestart(on, !on, fg, n16) == !live);
    }
    // Turned on and off again live: the swapchain follows, nothing to restart.
    assert(!NeedsRestart(true, false, false, false));
    assert(!NeedsRestart(false, true, false, false));
    // Native+ at start, HDR turned off: restart.
    assert(NeedsRestart(false, true, false, true));
    // DLSS-G loaded, HDR turned on: restart, the swapchain stays.
    assert(NeedsRestart(true, false, true, false));
    assert(!Recreate(true, false, true, false));

    std::puts("hdr-live-rules-test: ok");
    return 0;
}
