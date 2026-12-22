// SPDX-License-Identifier: GPL-3.0-or-later
// The rules of the block pool guard (bbport_pool_guard.cpp): a release list followed to its end or into a cycle, a
// broken list set aside, and the release code with its state store moved in front of the push. No engine, no game:
// pool-guard-test (tests/test_pool_guard.cpp) runs it on hand-made pools.
//
// The facts are bbhost's (droogie/bbhost c86bf5919, 2a7a1fa8a), read again in the 1.09 code. A pool keeps a node for
// each range of its memory. Free nodes form a ring through a sentinel in the pool, in address order; released ones
// wait on four single lists that end with 0. Ring and lists use the same link word, so a list that reaches a free
// node goes round the ring for good.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace BbPoolGuard {
using u8 = std::uint8_t;
using u64 = std::uint64_t;

struct Node {
    u64 state; ///< 0 free, 2 released and not done on the GPU, 4 done, odd: address of a shared label | 1
    u64 start;
    u64 before, after; ///< in address order
    u64 free_before;
    u64 link; ///< the next free node, or the next one on a release list
};
static_assert(sizeof(Node) == 0x30 && offsetof(Node, link) == 0x28);

constexpr u64 kSentinel = 0x68;                         ///< in the pool: the free ring's own node
constexpr u64 kLists[4] = {0xa8, 0xb0, 0x98, 0xa0};     ///< in the pool: the lists' heads, in the walk's order
constexpr u64 kLock = 0xd8;                             ///< in the pool: its recursive lock

/// Read as the walk reads it; the GPU writes the state words meanwhile.
inline u64 Load(u64 address) { return __atomic_load_n(reinterpret_cast<const u64*>(address), __ATOMIC_ACQUIRE); }
inline u64 LinkOf(u64 node) { return Load(node + offsetof(Node, link)); }

struct Followed {
    u64 steps = 0;       ///< nodes read; the list's length when it ends
    u64 reads_free = 0;  ///< a node on the list whose state says free (0: none)
    bool cycle = false;
    bool free_ring = false; ///< the cycle passes the pool's sentinel
};

/// Follows a list from `head` (Brent's cycle search: the mark moves up to the reader at each power of two).
inline Followed Follow(u64 head, u64 sentinel) {
    Followed f;
    u64 mark = 0, until = 1;
    for (u64 at = head; at; at = LinkOf(at)) {
        if (at == mark) {
            f.cycle = true;
            // One lap from here: does it pass the sentinel?
            u64 lap = at;
            do {
                f.free_ring |= lap == sentinel;
                lap = LinkOf(lap);
            } while (lap && lap != at);
            return f;
        }
        if (++f.steps == until) {
            mark = at;
            until *= 2;
        }
        if (at != sentinel && !f.reads_free && Load(at) == 0) {
            f.reads_free = at;
        }
    }
    return f;
}

/// The nodes of a list that runs into a cycle, each once: `lead` of them before the first one of the cycle.
struct Shape {
    u64 lead = 0, cycle = 0;
    std::vector<u64> nodes; ///< the first `keep`
};
inline Shape ShapeOf(u64 head, std::size_t keep) {
    Shape s;
    u64 slow = head, fast = LinkOf(head);
    for (u64 lap = 1, power = 1;; ++lap) { // Brent again, for the lap's length
        if (!fast) return s;
        if (slow == fast) {
            s.cycle = lap;
            break;
        }
        if (lap == power) {
            slow = fast;
            power *= 2;
            lap = 0;
        }
        fast = LinkOf(fast);
    }
    u64 a = head, b = head;
    for (u64 i = 0; i < s.cycle && b; ++i) b = LinkOf(b);
    while (a && b && a != b) {
        a = LinkOf(a);
        b = LinkOf(b);
        ++s.lead;
    }
    u64 at = head;
    for (u64 i = 0; at && i < s.lead + s.cycle && i < keep; ++i, at = LinkOf(at)) s.nodes.push_back(at);
    return s;
}

/// Takes the broken list `broken` (the head that was followed) off its pool; its nodes are not touched. The caller
/// holds the pool's lock, so only releases change the list, and they only put nodes in front without the lock: those
/// put there since are cut off the broken part and stay. True when `broken` is off the pool.
inline bool SetAside(u64 list, u64 broken) {
    u64 head = broken;
    if (__atomic_compare_exchange_n(reinterpret_cast<u64*>(list), &head, u64(0), false, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
        return true;
    }
    constexpr int kMaxNew = 1 << 16;
    u64 at = head;
    for (int i = 0; at && i < kMaxNew; ++i) {
        const u64 next = LinkOf(at);
        if (next == broken) {
            __atomic_store_n(reinterpret_cast<u64*>(at + offsetof(Node, link)), u64(0), __ATOMIC_RELEASE);
            return true;
        }
        at = next;
    }
    return false;
}

/// Checks one list and leaves the pool with one that ends. `report(head, followed)` runs before each set-aside.
template <typename Report>
Followed CheckList(u64 list, u64 sentinel, Report&& report) {
    Followed f;
    for (int tries = 0; tries < 8; ++tries) {
        const u64 head = Load(list);
        f = Follow(head, sentinel);
        if (!f.cycle) return f;
        report(head, f);
        SetAside(list, head); // then once more: what was put in front meanwhile
    }
    // Never seen to be possible: releases kept breaking the list. The walk must not meet it.
    __atomic_store_n(reinterpret_cast<u64*>(list), u64(0), __ATOMIC_RELEASE);
    return {};
}

// ---- the releases' order ----

constexpr std::size_t kPushSize = 27, kPushCall = 17; ///< the push loop, and the call in it (e8 rel32)

/// `code` is a push loop followed by the store of the node's state (`size` bytes in all): writes the store first and
/// the loop after it. The loop's own jump is relative to itself; its call is brought back by the store's length.
/// False when `code` has not that shape.
inline bool StoreBeforePush(const u8* code, std::size_t size, u8* out) {
    if (size <= kPushSize || code[kPushCall] != 0xe8 || code[kPushSize - 2] != 0x75 ||
        code[kPushSize - 1] != u8(-int(kPushSize))) {
        return false;
    }
    const std::size_t store = size - kPushSize;
    std::memcpy(out, code + kPushSize, store);
    std::memcpy(out + store, code, kPushSize);
    std::int32_t rel;
    std::memcpy(&rel, code + kPushCall + 1, sizeof(rel));
    rel -= std::int32_t(store);
    std::memcpy(out + store + kPushCall + 1, &rel, sizeof(rel));
    return true;
}

struct ReleaseSite {
    u64 offset;
    u8 size;
    u8 code[kPushSize + 10];
};
/// The six push loops of the game's four releases (two of them have one for a shared label and one for their own).
constexpr ReleaseSite kReleases[6] = {
    {0x26aa5c0, 34, {0x49, 0x8b, 0x1c, 0x24, 0x49, 0x89, 0x5f, 0x28, 0x4c, 0x89, 0xe7, 0x4c, 0x89, 0xfe, 0x48, 0x89, 0xda,
                     0xe8, 0xea, 0x45, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x49, 0xc7, 0x07, 0x02, 0x00, 0x00, 0x00}},
    {0x26aa640, 34, {0x49, 0x8b, 0x1c, 0x24, 0x49, 0x89, 0x5f, 0x28, 0x4c, 0x89, 0xe7, 0x4c, 0x89, 0xfe, 0x48, 0x89, 0xda,
                     0xe8, 0x6a, 0x45, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x49, 0xc7, 0x07, 0x02, 0x00, 0x00, 0x00}},
    {0x26aa6d0, 37, {0x49, 0x8b, 0x5d, 0x00, 0x49, 0x89, 0x5e, 0x28, 0x4c, 0x89, 0xef, 0x4c, 0x89, 0xf6, 0x48, 0x89, 0xda,
                     0xe8, 0xda, 0x44, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x4c, 0x89, 0xf8, 0x48, 0x83, 0xc8, 0x01, 0x49, 0x89, 0x06}},
    {0x26aa710, 34, {0x49, 0x8b, 0x5d, 0x00, 0x49, 0x89, 0x5e, 0x28, 0x4c, 0x89, 0xef, 0x4c, 0x89, 0xf6, 0x48, 0x89, 0xda,
                     0xe8, 0x9a, 0x44, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x49, 0xc7, 0x06, 0x02, 0x00, 0x00, 0x00}},
    {0x26aa7b0, 37, {0x49, 0x8b, 0x5d, 0x00, 0x49, 0x89, 0x5e, 0x28, 0x4c, 0x89, 0xef, 0x4c, 0x89, 0xf6, 0x48, 0x89, 0xda,
                     0xe8, 0xfa, 0x43, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x4c, 0x89, 0xf8, 0x48, 0x83, 0xc8, 0x01, 0x49, 0x89, 0x06}},
    {0x26aa7f0, 34, {0x49, 0x8b, 0x5d, 0x00, 0x49, 0x89, 0x5e, 0x28, 0x4c, 0x89, 0xef, 0x4c, 0x89, 0xf6, 0x48, 0x89, 0xda,
                     0xe8, 0xba, 0x43, 0x9d, 0xff, 0x48, 0x39, 0xd8, 0x75, 0xe5,
                     0x49, 0xc7, 0x06, 0x02, 0x00, 0x00, 0x00}},
};
constexpr u64 kPushFunction = 0x207ebc0; ///< compare and exchange, what every push loop calls

} // namespace BbPoolGuard
