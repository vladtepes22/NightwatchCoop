// SPDX-License-Identifier: GPL-3.0-or-later
// The game's graphics block pool: its walk over the released blocks never meets a list that does not end.
// Found by droogie/bbhost (c86bf5919, 2a7a1fa8a), who saw it once: the frame loop stood still on a loading screen,
// the render thread for good inside the walk. Written anew here from those facts and the 1.09 code.
//
// The walk (+0x26aa860, once a frame and when a pool is full) takes four release lists and follows each to its end,
// with the pool's lock held. A block released twice closes a list on itself; a listed block that was also taken for
// free (its state read 0 when a neighbour came free) leads the list into the ring of free blocks. Either way the walk
// never returns. So the lists are followed first, under the same lock (recursive, the walk takes it again): one with a
// cycle is taken off the pool, its blocks lost to it, and logged. Healthy lists are only read.
//
// The releases put a block on its list first and store its state after it, so a walk on another thread could read what
// the block's holder kept there (the draw tables: bytes used, where 4 means done and 0 free). The store goes first.
//
// Only this PC's graphics memory: no game state, nothing by frame rate. BB_POOL_GUARD=0: all of it off, as before.
// BB_POOL_RELEASE_ORDER=0: only the releases as the game has them. BB_POOL_GUARD_TEST=N (test aid): the N-th walk
// finds its longest list closed on itself.
#include "bbport_pool_guard.h"

#include "bbport_env.h"
#include "bbport_pool_guard_rules.h"
#include "bbport_toggles.h"
#include "party/coop_hooks.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace BbPoolGuard {
namespace {
using ull = unsigned long long;
using WalkFn = void(BB_COOP_SYSV*)(u64 pool, u64 context);
using LockFn = u64(BB_COOP_SYSV*)(u64 lock, u64 timeout);
using UnlockFn = u64(BB_COOP_SYSV*)(u64 lock);

constexpr u64 kWalk = 0x26aa860;
WalkFn g_walk = nullptr;
u64 g_test_at = 0;

// The last walk's place, for the reports: a pool's walks do not overlap, two pools' could (then the later one shows).
enum Place { kNone, kLockWait, kChecking, kWalking };
std::atomic<int> g_place{kNone};
std::atomic<u64> g_began_ns{0};
std::atomic<u64> g_walks{0}, g_nodes{0}, g_longest{0}, g_check_ns{0}, g_check_max_ns{0}, g_broken{0}, g_reads_free{0};

u64 NowNs() {
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                   .count());
}

void RaiseTo(std::atomic<u64>& most, u64 value) {
    u64 seen = most.load(std::memory_order_relaxed);
    while (value > seen && !most.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {
    }
}

const char* StateName(u64 state) {
    return state == 0 ? "free" : state == 2 ? "waits for the GPU" : state == 4 ? "done" : state & 1 ? "shared label" : "a holder's";
}

void PrintNode(u64 index, u64 node) {
    const Node* n = reinterpret_cast<const Node*>(node);
    std::printf("Pool guard:   %llu: %#llx state %#llx (%s), start %#llx, neighbours %#llx / %#llx, links %#llx / %#llx\n",
                ull(index), ull(node), ull(n->state), StateName(n->state), ull(n->start), ull(n->before), ull(n->after),
                ull(n->free_before), ull(n->link));
}

void ReportBroken(u64 pool, u64 list, u64 head, const Followed& f) {
    const u64 count = g_broken.fetch_add(1) + 1;
    if ((count & (count - 1)) != 0) return; // the 1st, 2nd, 4th, ...
    constexpr std::size_t kPrinted = 32, kKept = 4096;
    const Shape s = ShapeOf(head, kKept);
    std::printf("Pool guard: release list +%#llx of pool %#llx never ends: %llu blocks, then a cycle of %llu%s; set aside, "
                "the game goes on without them (broken list %llu, walk %llu)\n",
                ull(list), ull(pool), ull(s.lead), ull(s.cycle),
                f.free_ring ? " through the free blocks" : " (perhaps a block released twice)", ull(count), ull(g_walks.load()));
    if (count == 1) {
        for (std::size_t i = 0; i < s.nodes.size(); ++i) {
            // The first ones, and those around the place where the list turns wrong.
            if (i < kPrinted || (i + 4 >= s.lead && i <= s.lead + 4)) PrintNode(i, s.nodes[i]);
        }
    }
    std::fflush(stdout);
}

/// Test aid: the longest list's last block leads back to its first.
void BreakAList(u64 pool) {
    u64 longest = 0, steps = 0;
    for (const u64 list : kLists) {
        const Followed f = Follow(Load(pool + list), pool + kSentinel);
        if (!f.cycle && f.steps > steps) {
            steps = f.steps;
            longest = Load(pool + list);
        }
    }
    if (!longest) return; // nothing released yet: the next walk
    u64 last = longest;
    while (const u64 next = LinkOf(last)) last = next;
    reinterpret_cast<Node*>(last)->link = longest;
    g_test_at = 0;
    std::printf("Pool guard: test aid closed a list of %llu blocks on itself\n", ull(steps));
}

void CheckPool(u64 pool) {
    if (g_test_at && g_walks.load(std::memory_order_relaxed) >= g_test_at) BreakAList(pool);
    u64 nodes = 0;
    for (const u64 list : kLists) {
        const Followed f = CheckList(pool + list, pool + kSentinel,
                                     [&](u64 head, const Followed& broken) { ReportBroken(pool, list, head, broken); });
        nodes += f.steps;
        RaiseTo(g_longest, f.steps);
        if (f.reads_free && g_reads_free.fetch_add(1) < 4) {
            // How a list gets into the free ring: a neighbour that comes free now takes this block along.
            std::printf("Pool guard: a block on release list +%#llx of pool %#llx reads free (walk %llu)\n", ull(list),
                        ull(pool), ull(g_walks.load()));
            PrintNode(0, f.reads_free);
        }
    }
    g_nodes.fetch_add(nodes, std::memory_order_relaxed);
}

void Summary(const char* what) {
    const u64 walks = g_walks.load();
    std::printf("Pool guard: %s%llu walks, %.1f released blocks each, longest list %llu; the check took %.2f us each, %.1f us at "
                "most; %llu broken lists, %llu listed blocks read free\n",
                what, ull(walks), walks ? double(g_nodes.load()) / double(walks) : 0.0, ull(g_longest.load()),
                walks ? double(g_check_ns.load()) / double(walks) / 1e3 : 0.0, double(g_check_max_ns.load()) / 1e3,
                ull(g_broken.load()), ull(g_reads_free.load()));
}

BB_COOP_SYSV void Walk(u64 pool, u64 context) {
    g_began_ns.store(NowNs(), std::memory_order_relaxed);
    g_place.store(kLockWait, std::memory_order_relaxed);
    const u64 lock = pool + kLock, functions = Load(lock);
    reinterpret_cast<LockFn>(Load(functions + 0x18))(lock, 0xffffffff);
    const u64 walks = g_walks.fetch_add(1, std::memory_order_relaxed) + 1;
    g_place.store(kChecking, std::memory_order_relaxed);
    if (BbStats::enabled) NoteFrameStats(pool);
    const u64 from = NowNs();
    CheckPool(pool);
    const u64 took = NowNs() - from;
    g_check_ns.fetch_add(took, std::memory_order_relaxed);
    RaiseTo(g_check_max_ns, took);
    g_place.store(kWalking, std::memory_order_relaxed);
    g_walk(pool, context);
    reinterpret_cast<UnlockFn>(Load(functions + 0x28))(lock);
    g_place.store(kNone, std::memory_order_relaxed);
    // 1024, 4096, 16384, ...: a handful of lines in a long session.
    if (walks >= 1024 && (walks & (walks - 1)) == 0 && __builtin_ctzll(walks) % 2 == 0) Summary("");
}

void OrderReleases() {
    if (bbenv::EnvOffWord("BB_POOL_RELEASE_ORDER")) {
        std::printf("Pool guard: the releases stay in the game's order (BB_POOL_RELEASE_ORDER=0)\n");
        return;
    }
    // All six or none.
    for (const ReleaseSite& site : kReleases) {
        if (!coop::Matches(site.offset, site.code, site.size) ||
            !coop::CallsTo(site.offset + kPushCall, kPushFunction)) {
            std::printf("Pool guard: guest +%#llx is not the expected code; the releases stay as they are\n",
                        ull(site.offset));
            return;
        }
    }
    for (const ReleaseSite& site : kReleases) {
        u8 code[sizeof(site.code)];
        if (!StoreBeforePush(site.code, site.size, code) ||
            !coop::PatchBytes(site.offset, site.code, code, site.size, "pool guard: release order")) {
            return; // each site is right by itself, before and after
        }
    }
    std::printf("Pool guard: the releases store a block's state before they list it\n");
}
} // namespace

bool Wanted() {
    static const bool wanted = !bbenv::EnvOffWord("BB_POOL_GUARD");
    return wanted;
}

void NoteFrameStats(u64 pool) {
    for (std::size_t i = 0; i < BbStats::range_allocators.size(); ++i) {
        u64 expected = 0;
        if (BbStats::range_allocators[i].load(std::memory_order_relaxed) == pool ||
            BbStats::range_allocators[i].compare_exchange_strong(expected, pool)) {
            BbStats::range_live[i].store(Load(pool + 0xc8), std::memory_order_relaxed);
            BbStats::range_bytes[i].store(Load(pool + 0xd0), std::memory_order_relaxed);
            break;
        }
    }
}

void ReportState() {
    if (!g_walk) return;
    static const char* const kPlaces[] = {"none running", "one waits for the pool's lock", "one is in the check",
                                          "one is in the game's walk"};
    const u64 began = g_began_ns.load();
    char what[128];
    std::snprintf(what, sizeof(what), "%s, the last began %.1f s ago; ", kPlaces[g_place.load()],
                  began ? double(NowNs() - began) / 1e9 : -1.0);
    Summary(what);
}

void Install() {
    if (!Wanted()) {
        std::printf("Pool guard: off (BB_POOL_GUARD=0)\n");
        return;
    }
    // The walk's code the check stands for: the lock taken through +0x18, a node's link at +0x28.
    if (!coop::Matches(kWalk + 0x46, {0x48, 0x8b, 0x83, 0xd8, 0x00, 0x00, 0x00, 0xbe, 0xff, 0xff, 0xff, 0xff, 0xff, 0x50, 0x18}) ||
        !coop::Matches(kWalk + 0x110, {0x49, 0x8b, 0x06, 0x4d, 0x8b, 0x7e, 0x28})) {
        std::printf("Pool guard: guest +%#llx is not the expected code; left alone\n", ull(kWalk));
        return;
    }
    if (const char* test = std::getenv("BB_POOL_GUARD_TEST")) g_test_at = std::strtoull(test, nullptr, 10);
    void* walk = nullptr;
    // push rbp; mov rbp, rsp; push r15
    if (!coop::ReplacePrologue(kWalk, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, reinterpret_cast<const void*>(&Walk), &walk,
                               "pool guard: walk")) {
        return;
    }
    g_walk = reinterpret_cast<WalkFn>(walk);
    std::printf("Pool guard: on, every release list is followed before the game walks it\n");
    OrderReleases();
}
} // namespace BbPoolGuard
