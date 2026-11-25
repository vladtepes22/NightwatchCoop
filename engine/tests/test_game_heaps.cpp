// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>

#include "start/game_heaps.h"

namespace {
using namespace start::game_heaps;

constexpr std::uint64_t kGxDefault = 128 * kMiB;
constexpr std::uint64_t kGxMax = 256 * kMiB;

int Failures() {
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    expect(SunShadowQuality(0) == 0 && SunShadowQuality(1) == 1 && SunShadowQuality(2) == 2, "qualities 0 to 2 kept");
    expect(SunShadowQuality(9) == 2, "a quality above 2 is 2, as the engine clamps it");
    expect(SunShadowQuality(-3) == 0, "a negative quality is the game's own");
    expect(SunAtlasSide(0) == 2048 && SunAtlasSide(1) == 4096 && SunAtlasSide(2) == 8192,
           "atlas sides 2048, 4096 and 8192 as the engine writes them");
    expect(RoundUpToMiB(0) == 0 && RoundUpToMiB(kMiB) == kMiB, "whole MiB stay");
    expect(RoundUpToMiB(1) == kMiB && RoundUpToMiB(kMiB + 1) == 2 * kMiB, "a partial MiB rounds up");
    expect(SunShadowExtraBytes(0) == 0, "the game's own atlas needs no room");
    expect(SunShadowExtraBytes(-1) == 0, "a negative quality needs no room");
    expect(SunShadowExtraBytes(1) == 60 * kMiB, "4096 atlas: (4096^2 - 1024^2) x 4 B = 60 MiB");
    expect(SunShadowExtraBytes(2) == 252 * kMiB, "8192 atlas: (8192^2 - 1024^2) x 4 B = 252 MiB");
    expect(Plan(Base::Ps4, 0, 0) == kPs4, "nothing chosen keeps the PS4 heaps");
    expect(Plan(Base::Enlarged, 0, 0) == kEnlarged, "enlarged heaps stay 3952 and 2560 MiB");
    expect(Plan(Base::Ps4, kGxDefault, 0) == Sizes{kGraphicsPrivatePs4 + kGxDefault, kGraphicsPrivateBPs4},
           "the GX range adds to the first heap only");
    expect(Plan(Base::Ps4, kGxDefault, 252 * kMiB) == Sizes{kGraphicsPrivatePs4 + 380 * kMiB, kGraphicsPrivateBPs4},
           "PS4 heaps grow by the GX range and the sun atlas");
    expect(Plan(Base::Enlarged, kGxDefault, 60 * kMiB) ==
               Sizes{kGraphicsPrivateEnlarged + 60 * kMiB, kGraphicsPrivateBEnlarged},
           "enlarged heaps grow by the sun atlas and already hold the GX range");

    expect(DirectMemoryNeed(kPs4) == 4594 * kMiB, "PS4 heaps: 1068 + 2287 + 886 + 353 = 4594 MiB");
    expect(DirectMemoryNeed(Plan(Base::Ps4, kGxDefault, 252 * kMiB)) == 4974 * kMiB,
           "default GX range and 8192 atlas: 4974 MiB");
    expect(Fits(Plan(Base::Ps4, kGxDefault, 252 * kMiB), kPoolPs4Mib), "4974 MiB fits the 5056 MiB pool");
    expect(!Fits(Plan(Base::Ps4, kGxMax, 252 * kMiB), kPoolPs4Mib), "5102 MiB does not fit the 5056 MiB pool");
    expect(Fits(Sizes{kGraphicsPrivatePs4 + 462 * kMiB, kGraphicsPrivateBPs4}, kPoolPs4Mib),
           "exactly 5056 MiB fits");
    expect(PoolMib(false, 0, Base::Ps4) == 5056 && PoolMib(false, 0, Base::Enlarged) == 9152,
           "the start's pools when BB_DMEM_MB is unset");
    expect(PoolMib(true, 6000, Base::Ps4) == 6000 && PoolMib(true, 100, Base::Enlarged) == 5056 &&
               PoolMib(true, 20000, Base::Ps4) == 5056,
           "BB_DMEM_MB is taken as the runtime takes it");

    Decision d = Decide({});
    expect(d.outcome == Outcome::Sized && d.sizes == kPs4 && !d.write_private && !d.write_private_b && !d.heap_patch,
           "nothing chosen writes nothing");
    d = Decide({.gx_region_extra = kGxDefault});
    expect(d.write_private && !d.write_private_b && !d.heap_patch, "the GX range writes the first heap only");
    d = Decide({.enlarge_wanted = true});
    expect(d.base == Base::Enlarged && d.sizes == kEnlarged && d.write_private && d.write_private_b && d.heap_patch,
           "enlarged heaps write both words and ask for the large pool");
    // The game's sun shadow writes exactly the words the start wrote before the sun atlas room existed.
    d = Decide({.gx_region_extra = kGxDefault, .sun_quality = 0});
    expect(d.write_private && !d.write_private_b && d.sizes.graphics_private == 0x96f00000,
           "sun 0, default GX range: the first word 0x96f00000 only, as before");
    d = Decide({.enlarge_wanted = true, .gx_region_extra = kGxDefault, .sun_quality = 0});
    expect(d.write_private && d.write_private_b && d.sizes.graphics_private == 0xf7000000 &&
               d.sizes.graphics_private_b == 0xa0000000,
           "sun 0, enlarged: 0xf7000000 and 0xa0000000, as before");
    d = Decide({.gx_region_extra = 0, .sun_quality = 0});
    expect(!d.write_private && !d.write_private_b && !d.heap_patch, "sun 0, GX range at the game's size: no write");
    d = Decide({.gx_region_extra = kGxDefault, .sun_quality = 1});
    expect(d.sizes.graphics_private == 0x96f00000 + 60 * kMiB && !d.write_private_b,
           "sun 4096 adds 60 MiB to the first word");
    // MAIN grown for mods or a randomized world (patches.cpp, 524 -> 1024 MiB) shares the 9152 MiB pool.
    expect(DirectMemoryNeed(Plan(Base::Enlarged, 0, SunShadowExtraBytes(2))) + 500 * kMiB <= kPoolEnlargedMib * kMiB,
           "enlarged heaps, the 8192 atlas and the grown MAIN fit the 9152 MiB pool (8685 MiB)");
    d = Decide({.gx_region_extra = kGxDefault, .sun_quality = 2});
    expect(d.base == Base::Ps4 && d.sun_quality == 2 && !d.sun_room_reduced && d.fits && !d.heap_patch,
           "8192 atlas on the default GX range stays in the PS4 pool");
    d = Decide({.enlarge_allowed = true, .gx_region_extra = kGxMax, .sun_quality = 2});
    expect(d.base == Base::Enlarged && d.enlarged_for_room && d.sun_quality == 2 && d.fits && d.heap_patch,
           "8192 atlas on the largest GX range enlarges the heaps when the large pool is allowed");
    d = Decide({.gx_region_extra = kGxMax, .sun_quality = 2});
    expect(d.base == Base::Ps4 && !d.enlarged_for_room && d.sun_room_reduced && d.sun_quality == 1 && d.fits &&
               d.sizes == Plan(Base::Ps4, kGxMax, 60 * kMiB),
           "without the large pool the heaps hold the largest atlas that fits");
    d = Decide({.table_written_by_patch = true, .sun_quality = 2});
    expect(d.outcome == Outcome::PatchOwnsTable && !d.write_private && !d.write_private_b && d.heap_patch,
           "a patch that writes the heap table owns it");
    d = Decide({.table_is_ps4 = false, .enlarge_wanted = true, .sun_quality = 2});
    expect(d.outcome == Outcome::TableDiffers && !d.write_private && !d.heap_patch,
           "an executable with another table is left alone");
    // The sun atlas follows the driver's budget (an 8 GB laptop card with 4.7 GB of budget ran out at 8192).
    expect(SunQualityForBudget(2, 0) == 2 && SunQualityForBudget(1, 0) == 1, "an unknown budget keeps the chosen atlas");
    expect(SunQualityForBudget(2, 4700) == 1, "4700 MiB of budget: 8192 becomes 4096");
    expect(SunQualityForBudget(2, 6143) == 1 && SunQualityForBudget(2, 6144) == 2, "8192 from 6144 MiB on");
    expect(SunQualityForBudget(2, 7046) == 2, "an 8 GB card's usual budget keeps 8192");
    expect(SunQualityForBudget(1, 4700) == 1, "4096 stays on 4700 MiB");
    expect(SunQualityForBudget(2, 2500) == 0 && SunQualityForBudget(1, 3071) == 0 && SunQualityForBudget(1, 3072) == 1,
           "under 3072 MiB the game's own atlas");
    expect(SunQualityForBudget(0, 16000) == 0, "a lower choice is never raised");
    // The capped atlas also asks for less heap room (60 instead of 252 MiB).
    d = Decide({.enlarge_wanted = true, .sun_quality = SunQualityForBudget(2, 4700)});
    expect(d.sun_quality == 1 && d.sizes.graphics_private == kGraphicsPrivateEnlarged + 60 * kMiB,
           "4700 MiB budget, enlarged heaps: 4096 atlas room, 192 MiB less than 8192");
    return failures;
}
}

int main() {
#ifdef GAME_HEAPS_TRIALS
    int survived = 0;
    for (int trial = 1; trial <= kTrials; ++trial) {
        game_heaps_trial = trial;
        const int failures = Failures();
        std::printf("game heaps trial %d: %s (%d checks failed)\n", trial, failures ? "caught" : "SURVIVED", failures);
        if (!failures) ++survived;
    }
    game_heaps_trial = 0;
    const int shipped = Failures();
    std::printf("game heaps trials: %d of %d caught, shipped lines %s\n", kTrials - survived, kTrials,
                shipped ? "FAIL" : "pass");
    return survived || shipped ? 1 : 0;
#else
    const int failures = Failures();
    std::printf("game heaps: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
#endif
}
