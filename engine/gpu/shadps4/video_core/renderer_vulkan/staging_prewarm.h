// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// bbport (Supermedo 4c59e6304 StagingBufferPool): how much of the staging rings is made when the
// renderer starts.
//
// A ring block made while the game runs costs the frame that asks for it: the driver takes
// milliseconds per 16 MiB block of video memory, and a host block is populated by the kernel on
// first use. So the rings are made ahead where memory is plentiful:
//  - upload ring (host memory): the whole kept ring (BB_STAGING_KEEP_MB, 512) with 8 GiB of host
//    heap or more (16 GB of RAM) on a discrete card and 4 GiB of RAM still free after it, else
//    the earlier 128 MiB;
//  - scratch ring (video memory, detiling and copies): 512 MiB on discrete cards with 12 GiB or
//    more, 256 MiB from 7 GiB, when 2 GiB of the driver's budget stay free after it; nothing on
//    smaller or integrated cards (made on first use, as before).
// The free checks count what is free when this game starts, so a second game on the same PC
// (split screen) makes its rings ahead only if they still fit. Neither ring is made past what it
// keeps: a block over that would be trimmed again.
// BB_STAGING_PREWARM_MB=128 and BB_STAGING_PREWARM_VRAM_MB=0: as before, on any machine.
//
// Plain arithmetic: tests/test_staging_prewarm.cpp.

#include <algorithm>
#include <cstdint>

namespace Vulkan::StagingPrewarm {

inline constexpr std::uint64_t MiB = 1ull << 20;
inline constexpr std::uint64_t GiB = 1ull << 30;
inline constexpr std::uint64_t BlockBytes = 16 * MiB;
inline constexpr std::uint64_t EarlierHostBlocks = 8; ///< 128 MiB, what every PC made before
inline constexpr std::uint64_t Unknown = ~0ull;        ///< a free size that cannot be read
inline constexpr std::uint64_t RamReserve = 4 * GiB;   ///< RAM left free after the upload ring
inline constexpr std::uint64_t VramReserve = 2 * GiB;  ///< budget left free after the scratch

struct Machine {
    std::uint64_t vram_bytes = 0;      ///< dedicated video memory
    std::uint64_t host_heap_bytes = 0; ///< the largest host heap the card sees
    bool integrated = false;
    std::uint64_t free_ram_bytes = Unknown;  ///< free physical memory now
    std::uint64_t free_vram_bytes = Unknown; ///< the driver's budget less this process's use
};

/// An integrated GPU or a card with under 7 GiB of video memory (4 and 6 GB cards; Supermedo
/// 4c59e6304 IsSmallGpu): changes made for bigger cards keep the earlier behaviour on these (the
/// scratch ring below, front uploads in Scheduler::FrontUploads).
constexpr bool IsSmallGpu(const Machine& machine) {
    return machine.integrated || machine.vram_bytes < 7 * GiB;
}

struct Blocks {
    std::uint64_t host = 0;
    std::uint64_t vram = 0;
};

/// `host_mb` / `vram_mb`: the user's sizes in MiB, negative when not given.
constexpr Blocks Choose(const Machine& machine, std::uint64_t keep_blocks, long long host_mb,
                        long long vram_mb) {
    Blocks blocks{};
    // The upload ring always made at least the earlier 128 MiB, whatever it keeps.
    const std::uint64_t host_most = std::max(keep_blocks, EarlierHostBlocks);
    if (host_mb >= 0) {
        // Blocks straight from MiB: a huge given size must not wrap in bytes before the limit.
        blocks.host = std::min(static_cast<std::uint64_t>(host_mb) / (BlockBytes / MiB), host_most);
    } else {
        const std::uint64_t extra = (host_most - EarlierHostBlocks) * BlockBytes;
        const bool roomy = !machine.integrated && machine.host_heap_bytes >= 8 * GiB &&
                           (machine.free_ram_bytes == Unknown ||
                            machine.free_ram_bytes >= extra + RamReserve);
        blocks.host = roomy ? host_most : EarlierHostBlocks;
    }
    std::uint64_t vram_size = 0;
    if (vram_mb >= 0) {
        vram_size = std::min(static_cast<std::uint64_t>(vram_mb), keep_blocks * (BlockBytes / MiB)) * MiB;
    } else if (!IsSmallGpu(machine)) {
        vram_size = machine.vram_bytes >= 12 * GiB ? 512 * MiB : 256 * MiB;
        if (machine.free_vram_bytes != Unknown &&
            machine.free_vram_bytes < std::min(vram_size, keep_blocks * BlockBytes) + VramReserve) {
            vram_size = 0;
        }
    }
    blocks.vram = std::min(vram_size / BlockBytes, keep_blocks);
    return blocks;
}

} // namespace Vulkan::StagingPrewarm
