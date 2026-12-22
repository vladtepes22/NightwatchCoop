// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace BbPoolGuard {
/// BB_POOL_GUARD is not 0: the guard owns the walk's entry (+0x26aa860) and feeds the frame statistics there; the
/// breakpoint of bbport_guest_hooks*.cpp stays out.
bool Wanted();
/// bbgpu_patch_image, after coop::HooksInit, every mode.
void Install();
/// The pool's live ranges and free bytes for BB_FRAME_STATS (from the guard, or from the breakpoint without it).
void NoteFrameStats(std::uint64_t pool);
/// One log line: is a walk running, when did the last one start, the lists so far (freeze and stuck loading reports).
void ReportState();
} // namespace BbPoolGuard
