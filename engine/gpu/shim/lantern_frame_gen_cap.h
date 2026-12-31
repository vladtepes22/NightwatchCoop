// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's frame limit (Lantern Engine a4b92fcc6, lantern_frame_gen_cap.h; Nightwatch takes Limit and
// FixedRateLimit, not DeliveredMultiplier). Pure rules: tests/test_frame_gen_pacing.cpp. Used by the flip loop
// (videoout/driver.cpp, effective_limit).
#pragma once

#include <algorithm>
#include <cstdint>

namespace LanternFrameGenCap {

constexpr std::uint32_t kLowestKnownRefreshHz = 30;
constexpr std::uint32_t kLowestGameShareFps = 20;

/// The game's share of the refresh rate when `delivered` frames are shown per game frame (refresh / delivered);
/// 0 when nothing is generated, the refresh is unknown, or the share is under `lowest` FPS.
inline std::uint32_t RefreshShare(int delivered, std::uint32_t refresh, std::uint32_t lowest = kLowestGameShareFps) {
    if (delivered <= 1 || refresh < kLowestKnownRefreshHz) {
        return 0;
    }
    const std::uint32_t share = refresh / std::uint32_t(delivered);
    return share >= lowest ? share : 0;
}

/// The uncapped (variable timestep) preset: the limit caps the frames shown, generated ones included, so the game
/// gets base / delivered; with the cap setting, at most the refresh share. 0 (no limit) stays 0 without the cap.
/// Nightwatch: never under `lowest`, the slowest game rate that keeps game speed (as FixedRateLimit), unless `base` is.
inline std::uint32_t Limit(std::uint32_t base, bool active, int delivered, std::uint32_t refresh, bool cap_to_refresh,
                           std::uint32_t lowest = 0) {
    if (!active || delivered <= 1) {
        return base;
    }
    std::uint32_t limit = base / std::uint32_t(delivered);
    if (const std::uint32_t share = RefreshShare(delivered, refresh); share && cap_to_refresh) {
        limit = limit == 0 ? share : std::min(limit, share);
    }
    if (limit == 0) {
        return base;
    }
    return std::max(limit, base ? std::min(base, lowest) : lowest);
}

/// A fixed-rate preset: the game at min(base, refresh / delivered), so every generated frame has a refresh to be
/// shown on (90 on 90 Hz with 2x: the game at 45, 90 shown). Nightwatch: `lowest` is the slowest game rate that
/// keeps game speed (the Live clock's longest step); a share under it leaves the fixed rate.
inline std::uint32_t FixedRateLimit(std::uint32_t base, bool active, int delivered, std::uint32_t refresh,
                                    std::uint32_t lowest = kLowestGameShareFps) {
    const std::uint32_t share = active ? RefreshShare(delivered, refresh, std::max(lowest, kLowestGameShareFps)) : 0;
    if (!share) {
        return base;
    }
    return base == 0 ? share : std::min(base, share);
}

} // namespace LanternFrameGenCap
