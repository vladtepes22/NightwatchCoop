// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstdint>

namespace VideoCore::VramIdleRule {

/// bbport (visy 0.8.2, from Supermedo/bloodborne_pc 72e5c8ce): which cards send the game's data
/// that was not bound for BB_VRAM_IDLE_SECONDS (60) out of VRAM while VRAM has room.
///
/// Cards with a driver budget of 8 GiB or less do: their VRAM filled up area by area over a long
/// session and the game stopped after an hour or two (upstream #142). Larger cards keep the data
/// and send it away only while VRAM is short (the pressure levels: tight 1, full 2), which a
/// large card seldom reaches. BB_VRAM_IDLE_SECONDS set (any value) applies the idle rule on any
/// card; under pressure the pressure rule applies on any card whatever the size.
constexpr std::uint64_t SmallCardBudget = 8ull << 30;

[[nodiscard]] constexpr bool SmallCard(std::uint64_t total_budget_bytes) {
    return total_budget_bytes <= SmallCardBudget;
}

/// `level` is the VRAM pressure level (0 room, 1 tight, 2 full).
[[nodiscard]] constexpr bool IdleDemotion(std::uint64_t total_budget_bytes, bool seconds_overridden,
                                          int level) {
    return seconds_overridden || level >= 1 || SmallCard(total_budget_bytes);
}

} // namespace VideoCore::VramIdleRule
