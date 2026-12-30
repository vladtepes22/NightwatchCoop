// SPDX-License-Identifier: GPL-3.0-or-later
// Load trace (BB_LOAD_TRACE=1, off by default): one "Load trace:" line per step change of the game's
// map load (InGameStep steps 2 / 4 / 6 / 8 and every MoveMapStep step, research/remp081.md section 3)
// with what happened since the previous step: wall time, frames, file opens / reads / MB / time inside
// the host reads, shader compiles, image uploads, process CPU time and the busiest threads. Diagnostic
// prologue hooks only ("probe" names: outside the party's hook-set check).
// With it comes the loading screen watchdog: a screen on which nothing moves for BB_LOAD_WATCH_S seconds (40) is reported
// with everything the load waits for: the open streams and their files, the file queues and the file at the head of
// each, the loaders, MoveMapStep 1's gates, the world's blocks and map parts. The watchdog alone runs by
// default (nothing is logged until a screen stands still; bbport_load_policy.h); BB_LOAD_WATCH=0 turns it off.
#pragma once

namespace BbLoadTrace {

/// bbgpu_patch_image, after coop::HooksInit: reads BB_LOAD_TRACE / BB_LOAD_WATCH and installs the hooks. Nothing when off.
void Install();

} // namespace BbLoadTrace
