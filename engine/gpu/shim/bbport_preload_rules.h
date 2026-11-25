// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: when the start-up import of the game's memory chunks (bbport_guest_memory_win.cpp, Preload) leaves one to
// first use. The driver locks all of a chunk's pages while it imports it, so every imported chunk is resident RAM
// whether the game touched it or not: a 32 GB PC ran its game at 17 GB of RAM with 533 MiB free (Nocturne and a
// randomized world, 9152 MiB pool), and the GPU memory overflowed with it. Pure rules for tests/test_preload_rules.cpp.
#pragma once
#include <cstdint>

namespace GuestPreload {

constexpr std::uint64_t kCommitMargin = std::uint64_t(2) << 30;  // Windows commit left after the chunk (as before)
constexpr std::uint64_t kRamMargin = std::uint64_t(3) << 30;     // physical RAM free after the chunk

/// A chunk is imported at start-up only while the commit and the free physical RAM both stay above their margins;
/// the rest wait for the game's first use of them (the 67-118 ms hitch NW-69aae50 removed, only where RAM is short).
constexpr bool Fits(std::uint64_t chunk_bytes, std::uint64_t commit_free, std::uint64_t ram_free) {
    return commit_free > chunk_bytes + kCommitMargin && ram_free > chunk_bytes + kRamMargin;
}

}  // namespace GuestPreload
