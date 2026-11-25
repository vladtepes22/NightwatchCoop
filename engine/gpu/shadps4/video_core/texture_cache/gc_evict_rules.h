// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace VideoCore::GcEvict {

/// bbport: what the texture collector may do with an image it picked, from what the image holds.
///
/// An evicted image is made again from the guest's memory (or from the buffer cache's GPU-written
/// bytes over that range) the next time it is drawn. That restores what the game uploaded; it
/// loses what only the GPU wrote. The collector used to treat "GPU-written" as SafeToDownload(),
/// which also needs every dirty flag clear: a GPU-written image the guest had written into, even
/// one byte (CpuDirty, MaybeCpuDirty, or the edge-page check in the collector itself), counted as
/// not GPU-written and was freed without a write-back. Its other texels, which only the GPU held,
/// came back from stale guest memory as noise (the melted textures on an 8 GB card under pressure,
/// when thousands of images are freed in a minute).
struct Facts {
    bool gpu_modified = false;   ///< the GPU has written it (render/storage target, compute)
    bool is_depth = false;       ///< depth targets are never read back by the CPU
    bool clean = false;          ///< no dirty flag: its host contents are the newest (SafeToDownload)
    bool gpu_dirty = false;      ///< newer bytes sit in the buffer cache over its range
    bool cpu_dirty = false;      ///< CpuDirty or MaybeCpuDirty: the guest wrote into its memory
    bool idle_long = false;      ///< unused for so long that its memory has been reused
};

enum class Verdict {
    Drop,      ///< nothing of the GPU's to lose: freed, restored from guest memory / buffer cache
    WriteBack, ///< GPU-written and newest: written back first (or kept until the budget is passed)
    Keep,      ///< GPU-written, guest memory partly changed: not provably restorable, stays
};

constexpr Verdict Decide(const Facts& f) {
    if (!f.gpu_modified || f.is_depth) {
        return Verdict::Drop;
    }
    if (f.clean) {
        return Verdict::WriteBack;
    }
    // The newest bytes are in the buffer cache, which the next upload reads first.
    if (f.gpu_dirty && !f.cpu_dirty) {
        return Verdict::Drop;
    }
    // The guest wrote into it: whether it wrote all of it or one page is not known here (the
    // refresh keeps the mips whose guest bytes did not change). It goes only once it has been
    // idle for so long that the guest has reused the memory.
    return f.idle_long ? Verdict::Drop : Verdict::Keep;
}

} // namespace VideoCore::GcEvict
