// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: when the background import of the game's memory chunks (bbport_guest_memory_win.cpp) may take one more
// chunk before the game first uses it. An imported chunk is locked, resident RAM whether the game touched it or not
// (all of them: the whole 9152 MiB pool), so it is taken only while Windows' commit and the free physical RAM both
// stay above a margin; the rest wait for first use (a 70-190 ms import then, a hitch, only where RAM is short).
// Pure rules for tests/test_preload_rules.cpp.
#pragma once
#include <algorithm>
#include <cstdint>

namespace GuestPreload {

constexpr std::uint64_t kCommitMargin = std::uint64_t(2) << 30;   // Windows commit left after the chunk
constexpr std::uint64_t kRamMarginMin = std::uint64_t(3) << 30;   // physical RAM free after the chunk, at least
constexpr std::uint64_t kRamMarginShare = 4;                      // ... and a quarter of the PC's RAM

constexpr std::uint64_t RamMargin(std::uint64_t ram_total) {
    return std::max(kRamMarginMin, ram_total / kRamMarginShare);
}

constexpr bool Fits(std::uint64_t chunk_bytes, std::uint64_t commit_free, std::uint64_t ram_free,
                    std::uint64_t ram_total) {
    return commit_free > chunk_bytes + kCommitMargin && ram_free > chunk_bytes + RamMargin(ram_total);
}

}  // namespace GuestPreload
