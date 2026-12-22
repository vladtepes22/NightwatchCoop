// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation pacing with the built-in FSR 3.1 (Lantern Engine a4b92fcc6, lantern_frame_gen_pacing.h).
// Nightwatch takes the vblank lock kept with FSR 3, the real frame's slot after the generated one's vblank, and the
// share of generated frames shown; not their frame start pacing, notes, present log or mutants. Pure rules:
// tests/test_frame_gen_pacing.cpp. Used by videoout/driver.cpp (lock_to_vblank) and vk_frame_generation.cpp.
#pragma once

#include <algorithm>
#include <cstdint>

namespace LanternFrameGenPacing {

/// Whether the flip loop locks its flips to the display's vblanks: as before without frame generation, and with
/// FSR 3.1 frame generation too (its generated frame then goes out on the flip's vblank and the real one on the next,
/// RealSlotNs). DLSS Frame Generation paces its frames itself: no lock.
inline bool LockWanted(bool lock_allowed, std::uint32_t limit, bool frame_gen_active, bool fsr3) {
    return lock_allowed && limit != 0 && (!frame_gen_active || fsr3);
}

inline std::int64_t FloorDiv(std::int64_t a, std::int64_t b) {
    const std::int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/// How far past a vblank a slot sits (the flip loop's own offset: a sixteenth of the frame + 0.3 ms, at most half a
/// refresh).
inline std::int64_t SlotOffsetNs(std::int64_t frame_period, std::int64_t vblank_period) {
    return std::min<std::int64_t>(frame_period / 16 + 300000, vblank_period / 2);
}

/// When the real frame is presented after its generated one (all in ns on one clock): just past the vblank half a
/// game frame after the one the generated frame was presented before (2 refreshes a frame: the next vblank), so each
/// is shown for the same number of refreshes. 0 (use the timer) without a vblank period, a frame period, or with
/// under 2 refreshes a frame.
inline std::int64_t RealSlotNs(std::int64_t generated_done, std::int64_t vblank_last, std::int64_t vblank_period,
                               std::int64_t frame_period) {
    if (vblank_period <= 0 || frame_period <= 0) {
        return 0;
    }
    const std::int64_t refreshes = (frame_period + vblank_period / 2) / vblank_period;
    if (refreshes < 2) {
        return 0;
    }
    const std::int64_t k = FloorDiv(generated_done - vblank_last, vblank_period);
    const std::int64_t step = refreshes / 2;
    return vblank_last + (k + step) * vblank_period + SlotOffsetNs(frame_period, vblank_period);
}

/// The FPS counter's share of generated frames that reached the swapchain (percent, slow average); `previous` < 0:
/// the first sample.
inline float ShownPercent(float previous, bool reached) {
    const float sample = reached ? 100.0f : 0.0f;
    if (previous < 0.0f) {
        return sample;
    }
    return previous * 0.95f + sample * 0.05f;
}

} // namespace LanternFrameGenPacing
