// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of which cards demote idle VRAM copies (buffer_cache/vram_idle_rule.h).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "gpu/shadps4/video_core/buffer_cache/vram_idle_rule.h"

using namespace VideoCore::VramIdleRule;

int main() {
    constexpr std::uint64_t GiB = 1ull << 30;
    // With room (level 0), nothing set: the idle rule is on up to 8 GiB, off above.
    for (const std::uint64_t gib : {4ull, 6ull, 8ull}) {
        assert(SmallCard(gib * GiB));
        assert(IdleDemotion(gib * GiB, false, 0));
    }
    for (const std::uint64_t gib : {12ull, 16ull, 24ull}) {
        assert(!SmallCard(gib * GiB));
        assert(!IdleDemotion(gib * GiB, false, 0));
    }
    // An 8 GB card's driver budget is a little under 8 GiB: on. One byte over 8 GiB: off.
    assert(IdleDemotion(7131ull << 20, false, 0));
    assert(IdleDemotion(8 * GiB, false, 0));
    assert(!IdleDemotion(8 * GiB + 1, false, 0));
    // An unknown budget (0) keeps the idle rule, as before.
    assert(IdleDemotion(0, false, 0));
    // The override wins on any card.
    for (const std::uint64_t gib : {4ull, 8ull, 12ull, 24ull}) {
        assert(IdleDemotion(gib * GiB, true, 0));
    }
    // Under pressure (tight, full) the pressure rule applies on any card.
    for (const std::uint64_t gib : {4ull, 8ull, 12ull, 16ull, 24ull}) {
        assert(IdleDemotion(gib * GiB, false, 1));
        assert(IdleDemotion(gib * GiB, false, 2));
    }
    std::puts("vram-idle-rule-test: ok");
    return 0;
}
