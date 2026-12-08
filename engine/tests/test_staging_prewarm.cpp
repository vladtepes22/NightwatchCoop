// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of the staging rings made at startup (renderer_vulkan/staging_prewarm.h).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "gpu/shadps4/video_core/renderer_vulkan/staging_prewarm.h"

using namespace Vulkan::StagingPrewarm;

namespace {

Machine Pc(std::uint64_t vram, std::uint64_t host_heap, bool integrated = false,
           std::uint64_t free_ram = Unknown, std::uint64_t free_vram = Unknown) {
    Machine machine{};
    machine.vram_bytes = vram;
    machine.host_heap_bytes = host_heap;
    machine.integrated = integrated;
    machine.free_ram_bytes = free_ram;
    machine.free_vram_bytes = free_vram;
    return machine;
}

} // namespace

int main() {
    const std::uint64_t keep = 512 * MiB / BlockBytes; // 32 blocks, the default
    // A big desktop card with 32 GB of RAM: both rings whole.
    {
        const Blocks b = Choose(Pc(16 * GiB, 16 * GiB), keep, -1, -1);
        assert(b.host == 32 && b.vram == 32);
    }
    // 12 GiB is the 512 MiB class; just under it the 256 MiB class.
    {
        assert(Choose(Pc(12 * GiB, 16 * GiB), keep, -1, -1).vram == 32);
        assert(Choose(Pc(12 * GiB - 1, 16 * GiB), keep, -1, -1).vram == 16);
    }
    // 8 GiB card, 16 GB of RAM (8 GiB host heap): whole upload ring, 256 MiB of scratch.
    {
        const Blocks b = Choose(Pc(8 * GiB, 8 * GiB), keep, -1, -1);
        assert(b.host == 32 && b.vram == 16);
    }
    // 7 GiB is the 256 MiB class (an 8 GB card reporting a little less); under it nothing.
    {
        assert(Choose(Pc(7 * GiB, 8 * GiB), keep, -1, -1).vram == 16);
        assert(Choose(Pc(7 * GiB - 1, 8 * GiB), keep, -1, -1).vram == 0);
    }
    // Host heap just under 8 GiB: the earlier 128 MiB.
    {
        assert(Choose(Pc(8 * GiB, 8 * GiB - 1), keep, -1, -1).host == EarlierHostBlocks);
    }
    // Small card, little RAM: no scratch ahead, the earlier 128 MiB.
    {
        const Blocks b = Choose(Pc(6 * GiB, 4 * GiB), keep, -1, -1);
        assert(b.host == EarlierHostBlocks && b.vram == 0);
    }
    // Integrated: its "video memory" is the PC's RAM; as before.
    {
        const Blocks b = Choose(Pc(16 * GiB, 16 * GiB, true), keep, -1, -1);
        assert(b.host == EarlierHostBlocks && b.vram == 0);
    }
    // Free RAM: the extra 384 MiB of upload ring only with 4 GiB still free after it (a second
    // game on the same PC).
    {
        const std::uint64_t extra = (keep - EarlierHostBlocks) * BlockBytes;
        assert(Choose(Pc(8 * GiB, 16 * GiB, false, extra + RamReserve), keep, -1, -1).host == 32);
        assert(Choose(Pc(8 * GiB, 16 * GiB, false, extra + RamReserve - 1), keep, -1, -1).host ==
               EarlierHostBlocks);
        assert(Choose(Pc(8 * GiB, 16 * GiB, false, 0), keep, -1, -1).host == EarlierHostBlocks);
    }
    // Free video memory: the scratch only with 2 GiB of budget still free after it.
    {
        assert(Choose(Pc(8 * GiB, 16 * GiB, false, Unknown, 256 * MiB + VramReserve), keep, -1, -1)
                   .vram == 16);
        assert(Choose(Pc(8 * GiB, 16 * GiB, false, Unknown, 256 * MiB + VramReserve - 1), keep,
                      -1, -1)
                   .vram == 0);
        assert(Choose(Pc(16 * GiB, 16 * GiB, false, Unknown, 512 * MiB + VramReserve), keep, -1,
                      -1)
                   .vram == 32);
    }
    // The user's sizes win over every rule; 128 and 0 are the earlier behaviour on any machine.
    {
        const Blocks b = Choose(Pc(16 * GiB, 16 * GiB), keep, 128, 0);
        assert(b.host == EarlierHostBlocks && b.vram == 0);
        const Blocks c = Choose(Pc(4 * GiB, 4 * GiB, true, 0, 0), keep, 256, 64);
        assert(c.host == 16 && c.vram == 4);
        // Never past what the ring keeps.
        const Blocks d = Choose(Pc(16 * GiB, 16 * GiB), keep, 4096, 4096);
        assert(d.host == keep && d.vram == keep);
    }
    // A smaller kept ring bounds both; the upload ring still makes its 128 MiB.
    {
        const Blocks b = Choose(Pc(16 * GiB, 16 * GiB), 4, -1, -1);
        assert(b.host == EarlierHostBlocks && b.vram == 4);
        assert(Choose(Pc(16 * GiB, 16 * GiB), 4, 128, -1).host == EarlierHostBlocks);
    }
    std::puts("staging-prewarm-test: ok");
    return 0;
}
