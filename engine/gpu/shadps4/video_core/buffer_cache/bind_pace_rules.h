// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>

namespace VideoCore::BindPace {

/// bbport BB_BIND_PACE: when a block of the arena may change its backing (VRAM copy <-> the game's
/// memory in place) without the GPU running dry.
///
/// A sparse bind is ordered against command buffers by semaphores only, even on one queue (Vulkan spec,
/// "Sparse Resource Memory Binding"), so it waits for the last submission that may read the old backing,
/// and the submission being recorded waits for the bind. Waiting for the submission just sent, as every
/// move did, therefore empties the GPU. And so does any bind on the graphics queue: the drivers run it in
/// line with the submissions around it, whatever it waits for (tools/sparse_bind_probe.cpp: GPU idle for
/// 0.39-0.43 ms on an RTX 5060, 0.16-0.65 ms on a Radeon 860M; 0.02 ms on another queue with a wait that is
/// met). So a move waits for the last submission that used the block, done already for a block nothing uses
/// now, and its bind goes to a queue of its own. Blocks used all the time never come to that point: their
/// moves are collected and share one bind on the graphics queue a window.
///
/// Ticks are the scheduler's: `recording` is signaled by the submission being recorded, everything up to
/// `done` has finished on the GPU.
struct Gpu {
    std::uint64_t recording;
    std::uint64_t done;
};

/// The last submission that may touch a block, from the ticks of its 2 MiB group, of the group before it
/// (vertex buffers are bound without a size: a draw can read on past its range) and of the last shader
/// that read the game's memory through the page table (any block). One more than the newest of them: a use is
/// noted when a draw's buffers are looked up, and a submission sent before that draw is recorded moves the
/// draw into the next one. 0: never used.
[[nodiscard]] constexpr std::uint64_t LastUse(std::uint64_t group, std::uint64_t group_before,
                                              std::uint64_t page_table) {
    const std::uint64_t newest = std::max({group, group_before, page_table});
    return newest == 0 ? 0 : newest + 1;
}

enum class Move : std::uint8_t {
    Later, ///< not now
    Free,  ///< now; the bind waits for LastUse, which is done
    Drain, ///< now; the bind waits for every submission sent
};

/// `drain`: this submission's bind waits for running work whatever is decided here, or a window has
/// passed since the last one that did (Window::Open).
/// `last_upload`: the last submission with a copy into the block. The bind goes out ahead of the whole
/// submission being recorded: a copy already in it would land in the new backing, for a block moved in
/// place an older state of the game's memory written over the game's.
[[nodiscard]] constexpr Move Decide(const Gpu& gpu, std::uint64_t last_use, std::uint64_t last_upload,
                                    bool drain) {
    if (last_upload >= gpu.recording) {
        return Move::Later;
    }
    if (last_use <= gpu.done && last_use < gpu.recording) {
        return Move::Free;
    }
    return drain ? Move::Drain : Move::Later;
}

/// What the bind waits for. Never the submission being recorded: that one waits for the bind.
[[nodiscard]] constexpr std::uint64_t WaitTick(const Gpu& gpu, Move move, std::uint64_t last_use) {
    return move == Move::Free ? last_use : gpu.recording - 1;
}

/// Whether a bind goes to the bind queue: everything that may use the ranges it changes is done. `order` is
/// that for ranges bound without a wait (unbound before, or no longer mapped by the game), which on the
/// graphics queue rely on the driver's order. Otherwise it goes to the graphics queue, as without the switch.
[[nodiscard]] constexpr bool OnBindQueue(bool has_queue, std::uint64_t wait, std::uint64_t order,
                                         std::uint64_t done) {
    return has_queue && wait <= done && order <= done;
}

/// At most one collected wait in `window_ms`.
struct Window {
    std::uint64_t window_ms = 0;
    std::uint64_t last_ms = 0;
    bool any = false;

    [[nodiscard]] constexpr bool Open(std::uint64_t now_ms) const {
        return !any || now_ms - last_ms >= window_ms;
    }
    constexpr void Drained(std::uint64_t now_ms) {
        last_ms = now_ms;
        any = true;
    }
};

} // namespace VideoCore::BindPace
