// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of the texture collector's eviction verdicts (texture_cache/gc_evict_rules.h).
#include <cassert>
#include <cstdio>
#include "gpu/shadps4/video_core/texture_cache/gc_evict_rules.h"

using namespace VideoCore::GcEvict;

int main() {
    // A plain texture (never GPU-written) is restorable whatever its flags.
    assert(Decide({.gpu_modified = false, .clean = true}) == Verdict::Drop);
    assert(Decide({.gpu_modified = false, .cpu_dirty = true}) == Verdict::Drop);
    // Depth targets are GPU-only and re-rendered.
    assert(Decide({.gpu_modified = true, .is_depth = true, .cpu_dirty = true}) == Verdict::Drop);
    // A clean GPU-written image: the write-back path.
    assert(Decide({.gpu_modified = true, .clean = true}) == Verdict::WriteBack);
    // The melted-texture case: GPU-written and the guest wrote into its memory. Before: freed
    // without a write-back. Now: kept while in recent use...
    assert(Decide({.gpu_modified = true, .cpu_dirty = true}) == Verdict::Keep);
    assert(Decide({.gpu_modified = true, .gpu_dirty = true, .cpu_dirty = true}) == Verdict::Keep);
    // ...and freed once idle long enough for its memory to be reused.
    assert(Decide({.gpu_modified = true, .cpu_dirty = true, .idle_long = true}) == Verdict::Drop);
    // Its newest bytes in the buffer cache, no guest write: restorable from there.
    assert(Decide({.gpu_modified = true, .gpu_dirty = true}) == Verdict::Drop);
    // Dirty with no known cause (never happens): not freed.
    assert(Decide({.gpu_modified = true}) == Verdict::Keep);
    std::printf("gc-evict-rules-test: ok\n");
    return 0;
}
