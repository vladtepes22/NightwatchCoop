// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include <cstdio>

#include "bbport_preload_rules.h"

int main() {
    using namespace GuestPreload;
    constexpr std::uint64_t GiB = std::uint64_t(1) << 30, MiB = std::uint64_t(1) << 20, chunk = 256 * MiB;
    assert(Fits(chunk, 20 * GiB, 20 * GiB));          // roomy PC: imported at start-up, as before
    assert(!Fits(chunk, 2 * GiB, 20 * GiB));          // commit short: as before
    assert(!Fits(chunk, 20 * GiB, 3 * GiB));          // 533 MiB free PC: left to first use
    assert(!Fits(chunk, 20 * GiB, 3 * GiB + chunk));  // exactly at the margin: not
    assert(Fits(chunk, 20 * GiB, 3 * GiB + chunk + 1));
    assert(Fits(chunk, 2 * GiB + chunk + 1, 3 * GiB + chunk + 1));
    std::puts("preload rules: PASS");
    return 0;
}
