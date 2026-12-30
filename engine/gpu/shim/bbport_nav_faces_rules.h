// SPDX-License-Identifier: GPL-3.0-or-later
// The rules of bbport_nav_faces.cpp, tested without the game (tests/test_nav_faces.cpp).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace BbNavFaces {
using s32 = std::int32_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

/// Havok's array as the game lays it out.
struct Table {
    u64 data;
    s32 count;
    u32 capacity; ///< kNotOwn: the block is somebody else's to free, the growth copies it and leaves it alone
};
static_assert(sizeof(Table) == 16);
constexpr u32 kNotOwn = 0x80000000u, kPlaces = 0x3fffffffu;

/// Growing `t` would free a block.
inline bool Owns(const Table& t) { return t.data && !(t.capacity & kNotOwn) && (t.capacity & kPlaces); }

struct Block {
    u64 allocator, data;
    u32 bytes;
    u64 tick, ms; ///< when it was outgrown
};

/// The blocks tables outgrew, first in first out, each until nobody can still be reading it.
class Outgrown {
public:
    /// A block is freed no sooner than this many frames and this long after the table left it. A reader has the old
    /// pointer for one query inside a frame's jobs; the rest is margin, for a job that ends late (the game's wait for a
    /// group of jobs can return early, bbhost) and for frames of a few milliseconds.
    static constexpr u64 kFrames = 8, kMs = 250;
    /// With this much waiting (no frames for long) a table grows as the game has it.
    static constexpr std::size_t kMostBlocks = 4096, kMostBytes = 8u << 20;

    /// Before the game gives `t` a larger block: the present one becomes ours to free. False: nothing changed.
    bool Keep(u64 allocator, Table& t, s32 place_bytes, u64 now_ms) {
        if (!Owns(t) || place_bytes <= 0) return false;
        const u64 bytes = u64{t.capacity & kPlaces} * u64(place_bytes);
        const std::lock_guard lock(mutex_);
        if (blocks_.size() >= kMostBlocks || bytes > kMostBytes - bytes_) return false;
        blocks_.push_back({allocator, t.data, u32(bytes), tick_, now_ms});
        bytes_ += bytes;
        any_.store(true, std::memory_order_relaxed);
        t.capacity |= kNotOwn;
        return true;
    }

    /// Once a frame on one thread: takes the blocks whose time has come off the list. The caller frees them, with no
    /// lock of ours held.
    void Tick(u64 now_ms, std::vector<Block>& due) {
        due.clear();
        if (!any_.load(std::memory_order_relaxed)) return; // the usual frame
        const std::lock_guard lock(mutex_);
        ++tick_;
        while (!blocks_.empty()) {
            const Block& b = blocks_.front();
            if (tick_ - b.tick <= kFrames || now_ms - b.ms < kMs) break;
            due.push_back(b);
            bytes_ -= b.bytes;
            blocks_.pop_front();
        }
        any_.store(!blocks_.empty(), std::memory_order_relaxed);
    }

private:
    std::mutex mutex_;
    std::deque<Block> blocks_;
    std::size_t bytes_ = 0;
    u64 tick_ = 0; ///< frames with blocks waiting
    std::atomic<bool> any_{false};
};
} // namespace BbNavFaces
