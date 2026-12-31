// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace VideoCore::GcSuperseded {

/// bbport: render targets of a layout the game has left (TextureCache::IsSuperseded).
///
/// The game lays its render targets out anew with most area loads, a few pages further on in the
/// same memory. The old layout's stayed for good: GPU-written, so the collector's background rule
/// passed them over, a write-back was refused (other GPU data over them), and only an image of
/// exactly the same memory retired one. 110-170 MiB a layout: after 65 minutes of travelling 1066
/// of them held 3.8 GiB of VRAM over 359 MiB of guest memory, past an 8 GB card's budget (8 FPS).
///
/// One goes when the GPU has written other images over all of its memory since it was last used:
/// on the console those bytes are the other images' then. A write is an access that may write the
/// whole of a single-sample colour image or its scene proxy, in a later submission. Which pixels a
/// draw reached is not known; making or finding an image, uploads of the guest's own data, single
/// mips or layers, multisampled and depth images and the metadata surfaces (CMASK, FMASK, HTILE)
/// are not writes.

using u64 = std::uint64_t;

struct Range {
    u64 begin = 0;
    u64 end = 0; ///< past the last byte
};

/// Mips and layers, from the first of each.
struct Subresources {
    std::uint32_t level = 0, layer = 0, levels = 1, layers = 1;
};

/// Whether a write access to `written` (null: the caller does not know which part) is one to all
/// of an image of `levels` mips and `layers` layers. Unknown is all only where there is one of
/// each: a storage view of one mip comes without its range, and a scene proxy stands for one mip.
constexpr bool WritesAll(const Subresources* written, std::uint32_t levels, std::uint32_t layers) {
    if (!written) {
        return levels == 1 && layers == 1;
    }
    return written->level == 0 && written->layer == 0 && written->levels >= levels &&
           written->layers >= layers;
}

/// What the rule reads of an image.
struct Target {
    Range memory{};
    u64 padding = 0;      ///< bytes of `memory` no texel uses (tiled pitch and height alignment)
    u64 written = 0;      ///< submission tick of the last write to all of it (0: none)
    u64 last_used = 0;    ///< submission tick of the last use of any kind
    bool gpu_written = false;
    bool depth = false;
    bool multisampled = false;
    bool tiled = true;
    bool guest_wrote = false; ///< CpuDirty / MaybeCpuDirty, or its pages are not watched
    bool referenced = false;  ///< bound, presented, or a readback of it waits
};

/// A later write over part of a target, by an image still there or one freed since.
struct Overwrite {
    Range memory{};
    u64 written = 0;
    u64 padding = 0;
};

/// Whether the rule looks at this image at all. Linear ones may be read by the CPU, and one the
/// guest wrote into is GcEvict::Decide's as before.
constexpr bool Candidate(const Target& t) {
    return t.gpu_written && !t.depth && !t.multisampled && t.tiled && !t.guest_wrote &&
           !t.referenced && t.memory.end > t.memory.begin;
}

/// Whether writes to `other` count as made over an image last used at `last_used`. The same
/// submission does not: the order inside it is not known.
constexpr bool Overwrites(const Target& other, u64 last_used) {
    return other.gpu_written && !other.depth && !other.multisampled && other.written != 0 &&
           other.written > last_used;
}

/// Whether the overwrites (sorted here) together cover all of the target since its last use. A
/// target that would fit into their padding stays: it may lie where no texel of theirs does.
constexpr bool Superseded(const Target& t, std::span<Overwrite> overwrites) {
    if (!Candidate(t)) {
        return false;
    }
    std::sort(overwrites.begin(), overwrites.end(), [](const Overwrite& a, const Overwrite& b) {
        return a.memory.begin < b.memory.begin;
    });
    u64 reached = t.memory.begin;
    u64 padding = 0;
    for (const Overwrite& o : overwrites) {
        if (o.written <= t.last_used || o.memory.end <= reached) {
            continue;
        }
        if (o.memory.begin > reached) {
            return false;
        }
        reached = o.memory.end;
        padding += o.padding;
        if (reached >= t.memory.end) {
            return t.memory.end - t.memory.begin > padding;
        }
    }
    return false;
}

/// The first use of an image made again where the rule freed one: what a wrong free would show.
enum class FirstUse {
    Clear,       ///< cleared as a target
    Write,       ///< written whole by a copy, clear or compute shader
    GuestData,   ///< the guest wrote its memory first
    Read,        ///< sampled or copied from before any write
    LoadBlended, ///< a target loaded and blended onto
    LoadDrawn,   ///< a target loaded and drawn over without blending (what no draw covers shows)
};

constexpr bool CouldShow(FirstUse use) {
    return use == FirstUse::Read || use == FirstUse::LoadBlended || use == FirstUse::LoadDrawn;
}

} // namespace VideoCore::GcSuperseded
