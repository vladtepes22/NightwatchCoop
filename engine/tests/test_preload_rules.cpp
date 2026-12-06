// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include <cstdio>

#include "bbport_preload_rules.h"

int main() {
    using namespace GuestPreload;
    constexpr std::uint64_t GiB = std::uint64_t(1) << 30, MiB = std::uint64_t(1) << 20, chunk = 256 * MiB;
    static_assert(RamMargin(8 * GiB) == 3 * GiB);   // small PC: the floor
    static_assert(RamMargin(32 * GiB) == 8 * GiB);  // a quarter of the RAM
    assert(Fits(chunk, 40 * GiB, 20 * GiB, 32 * GiB));          // roomy PC: imported ahead
    assert(!Fits(chunk, 2 * GiB, 20 * GiB, 32 * GiB));          // commit short
    assert(!Fits(chunk, 40 * GiB, 8 * GiB, 32 * GiB));          // 32 GB PC with 8 GB free: left to first use
    assert(!Fits(chunk, 40 * GiB, 8 * GiB + chunk, 32 * GiB));  // exactly at the margin: not
    assert(Fits(chunk, 40 * GiB, 8 * GiB + chunk + 1, 32 * GiB));
    assert(Fits(chunk, 40 * GiB, 3 * GiB + chunk + 1, 8 * GiB));  // 8 GB PC: the 3 GiB floor
    assert(!Fits(chunk, 40 * GiB, 3 * GiB, 8 * GiB));
    std::puts("preload rules: PASS");
    return 0;
}
