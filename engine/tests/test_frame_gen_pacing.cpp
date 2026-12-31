// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's limit and pacing rules (gpu/shim/lantern_frame_gen_cap.h, lantern_frame_gen_pacing.h; from
// Lantern Engine a4b92fcc6 test_frame_gen_cap.cpp / test_frame_gen_pacing.cpp, the parts Nightwatch takes).
#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "gpu/shim/lantern_frame_gen_cap.h"
#include "gpu/shim/lantern_frame_gen_pacing.h"

namespace {
namespace P = LanternFrameGenPacing;
namespace C = LanternFrameGenCap;

int g_failed = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++g_failed;
    }
}

// driver.cpp effective_limit before the port (uncapped preset only).
std::uint32_t OldLimit(std::uint32_t base, int shown, std::uint32_t refresh, bool cap) {
    std::uint32_t limit = base / std::uint32_t(shown);
    const std::uint32_t refresh_share = refresh / std::uint32_t(shown);
    if (refresh_share >= 20 && cap) {
        limit = limit == 0 ? refresh_share : std::min(limit, refresh_share);
    }
    return limit == 0 ? base : limit;
}

void TestCap() {
    for (std::uint32_t base : {0u, 30u, 60u, 90u, 120u, 144u, 240u}) {
        for (std::uint32_t refresh : {0u, 50u, 60u, 120u, 144u, 165u, 240u}) {
            for (bool cap : {false, true}) {
                for (int shown = 2; shown <= 6; ++shown) {
                    Check(C::Limit(base, true, shown, refresh, cap) == OldLimit(base, shown, refresh, cap),
                          "uncapped preset: the limit is the old one");
                    Check(C::Limit(base, false, shown, refresh, cap) == base, "frame generation off: the limit stays");
                    Check(C::FixedRateLimit(base, false, shown, refresh, 30) == base,
                          "frame generation off: a fixed rate stays");
                    const std::uint32_t fixed = C::FixedRateLimit(base, true, shown, refresh, 30);
                    Check(fixed == base || fixed >= 30, "a fixed rate never goes under the Live clock's 30");
                    Check(base == 0 || fixed <= base, "a fixed rate is never raised");
                }
            }
        }
    }
    Check(C::Limit(0, true, 2, 144, true) == 72, "uncapped 2x on 144 Hz with the cap: 72");
    Check(C::Limit(0, true, 2, 144, false) == 0, "uncapped without the cap: no limit");
    Check(C::Limit(45, true, 2, 120, true, 30) == 30, "custom 45 with 2x: the game at 30, not 22 in slow motion");
    Check(C::Limit(120, true, 2, 120, true, 30) == 60, "custom 120 with 2x: 60 as before");
    Check(C::Limit(0, true, 3, 60, true, 30) == 30, "uncapped 3x on 60 Hz: 30, not 20");
    Check(C::Limit(24, true, 2, 120, true, 30) == 24, "a custom rate under the floor is not raised");
    Check(C::FixedRateLimit(60, true, 2, 60, 30) == 30, "60 on 60 Hz with FSR 3: the game at 30, 60 shown");
    Check(C::FixedRateLimit(90, true, 2, 90, 30) == 45, "90 on 90 Hz: 45");
    Check(C::FixedRateLimit(120, true, 2, 144, 30) == 72, "120 on 144 Hz: 72");
    Check(C::FixedRateLimit(60, true, 2, 120, 30) == 60, "60 on 120 Hz: stays 60");
    Check(C::FixedRateLimit(60, true, 2, 144, 30) == 60, "60 on 144 Hz: stays 60");
    Check(C::FixedRateLimit(60, true, 2, 50, 30) == 60, "50 Hz: a 25 FPS game would run slow: stays 60");
    Check(C::FixedRateLimit(60, true, 2, 50, 20) == 25, "Lantern's floor of 20 would take 25");
    Check(C::FixedRateLimit(120, true, 2, 120, 60) == 60, "max_dt_hz 60: 60 is still fine");
    Check(C::FixedRateLimit(60, true, 2, 60, 60) == 60, "max_dt_hz 60: 30 would run slow, stays 60");
    Check(C::FixedRateLimit(90, true, 1, 90, 30) == 90, "nothing generated: the fixed rate");
    Check(C::FixedRateLimit(90, true, 2, 0, 30) == 90, "unknown refresh: the fixed rate");
    Check(C::FixedRateLimit(60, true, 2, 60, 0) == 30, "a floor of 0 still keeps 20");
}

void TestLock() {
    for (bool allowed : {false, true}) {
        for (std::uint32_t limit : {0u, 30u, 60u, 144u}) {
            for (bool fsr3 : {false, true}) {
                Check(P::LockWanted(allowed, limit, false, fsr3) == (allowed && limit != 0),
                      "frame generation off: the lock decision is the old one");
            }
            Check(!P::LockWanted(allowed, limit, true, false), "DLSS frame generation: no lock, as before");
            Check(P::LockWanted(allowed, limit, true, true) == (allowed && limit != 0),
                  "FSR 3.1 frame generation keeps the vblank lock");
        }
    }
}

void TestRealSlot() {
    const std::int64_t vp = 8333333, frame = 16666666, last = 1000000;
    const std::int64_t offset = std::min<std::int64_t>(frame / 16 + 300000, vp / 2);
    Check(P::SlotOffsetNs(frame, vp) == offset, "offset follows the flip loop's");
    Check(P::RealSlotNs(last + vp + 200000, last, vp, frame) == last + 2 * vp + offset,
          "generated just after vblank k: the real one just after k+1");
    Check(P::RealSlotNs(last + vp + 8000000, last, vp, frame) == last + 2 * vp + offset,
          "a generated present late in its refresh still targets k+1");
    Check(P::RealSlotNs(last - 1000000, last, vp, frame) == last + offset,
          "a generated present before the last known vblank");
    const std::int64_t frame30 = 33333333;
    Check(P::RealSlotNs(last + 100000, last, vp, frame30) == last + 2 * vp + P::SlotOffsetNs(frame30, vp),
          "4 refreshes a frame: the real one 2 refreshes after the generated one");
    Check(P::RealSlotNs(last + 100000, last, 0, frame) == 0, "no vblank: the timer");
    Check(P::RealSlotNs(last + 100000, last, vp, 0) == 0, "no frame period: the timer");
    Check(P::RealSlotNs(last + 100000, last, vp, vp) == 0, "one refresh a frame: the timer");
    for (std::int64_t done = last - 3 * vp; done < last + 5 * vp; done += 777777) {
        for (const std::int64_t f : {frame, frame30, 3 * vp}) {
            const std::int64_t slot = P::RealSlotNs(done, last, vp, f);
            Check(slot > done, "the real slot is after the generated present");
            Check(slot - done <= f, "the real slot is within one game frame");
            Check(((slot - P::SlotOffsetNs(f, vp) - last) % vp) == 0, "the real slot sits on a vblank");
        }
    }
}

void TestShownPercent() {
    float pct = -1.0f;
    pct = P::ShownPercent(pct, true);
    Check(pct == 100.0f, "first generated frame reached the swapchain: 100%");
    pct = P::ShownPercent(pct, false);
    Check(pct > 94.9f && pct < 95.1f, "one bail-out moves the share down");
    float all = -1.0f, some = -1.0f;
    for (int i = 0; i < 200; ++i) {
        all = P::ShownPercent(all, true);
        some = P::ShownPercent(some, i % 2 == 0);
    }
    Check(all == 100.0f, "every generated frame shown: 100%");
    Check(some > 40.0f && some < 60.0f, "half of them shown: about 50%");
}
} // namespace

int main() {
    TestCap();
    TestLock();
    TestRealSlot();
    TestShownPercent();
    if (g_failed) {
        std::printf("frame gen pacing: %d checks failed\n", g_failed);
        return 1;
    }
    std::printf("frame gen pacing: all checks passed\n");
    return 0;
}
