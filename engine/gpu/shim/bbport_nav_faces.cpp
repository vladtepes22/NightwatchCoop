// SPDX-License-Identifier: GPL-3.0-or-later
// A navigation face table that grows keeps its old block until no enemy can be reading it.
// Found and first fixed by droogie/bbhost (885afb407, GPL-3.0-or-later): a crash 0.14 s after a loading screen into
// Cainhurst, at the read +0x25ae555.
//
// Enemies mark the face of the navigation mesh they stand on. The first mark on a face puts a copy of it into two tables
// of the mesh's instance (faces +0xf0, their data +0x160) and its place into a map (+0xe0), all in +0x1dca7d0, under a
// lock. A full table is grown there (the calls at +0x1dca85d and +0x1dca8d5): new block, copy, old block freed, and only
// then the table's pointer written. Those that read a face (+0x25ae440 and others) take no lock, so one with the old
// pointer reads a freed block, whose first word is a free list link by then. Most tables grow right after a load.
//
// Before those two calls the old block is marked as not the table's own (Havok's bit for it), which makes the growth copy
// it and leave it alone; it is freed some frames later on the main thread. A reader takes a face's place from the map
// before it takes the table's pointer, and the map is written last, so either block serves it.
//
// Freeing goes through the game's own Havok allocator (+0x54018b0, method +0x28), which finds the heap by the calling
// thread's memory router; without one the blocks wait. Nothing is freed at exit. Navigation only: no game state, nothing
// sent to the party; the hooks' names ("nav faces:") stay out of the party check (host_world_hook_name), so players with
// different settings can meet. BB_NAV_FACES=0: off, as the game has it.
#include "bbport_nav_faces.h"

#include "bbport_env.h"
#include "bbport_nav_faces_rules.h"
#include "engine/engine_hooks.h"
#include "party/coop_hooks.h"

#include <chrono>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
extern "C" std::uint32_t runtime_win_tls_slot(void); // src/win32_compat.c
#endif

namespace BbNavFaces {
namespace {
using ull = unsigned long long;
using GrowFn = u64(BB_COOP_SYSV*)(u64 allocator, Table* table, s32 place_bytes);
using ReserveFn = u64(BB_COOP_SYSV*)(u64 allocator, Table* table, s32 places, s32 place_bytes);
using FreeFn = void(BB_COOP_SYSV*)(u64 allocator, u64 block, s32 bytes);

constexpr u64 kFacesCall = 0x1dca85d, kGrow = 0x419100;   // twice the places: allocator, table, a place's bytes
constexpr u64 kDataCall = 0x1dca8d5, kReserve = 0x419040; // a number of places: allocator, table, places, a place's bytes
constexpr u64 kFreeCode = 0x4293f0, kFreeMethod = 0x28;   // the allocator's free, its place in the vtable
constexpr u64 kRouterSlot = 0x53e40f8;                    // where the thread's memory router lies from its thread pointer

bool g_on = false;
Outgrown* g_outgrown = nullptr; // never destroyed: enemy threads can outlive the statics
std::atomic<u64> g_kept{0}, g_freed{0}, g_left{0};

u64 NowMs() {
    return u64(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                   .count());
}
bool LogThis(u64 n) { return n == 1 || (n >= 64 && (n & (n - 1)) == 0); }

void Keep(u64 allocator, Table* t, s32 place_bytes) {
    if (!Owns(*t)) return; // its first block
    const u64 old = t->data;
    const s32 count = t->count;
    if (!g_outgrown->Keep(allocator, *t, place_bytes, NowMs())) {
        if (LogThis(g_left.fetch_add(1, std::memory_order_relaxed) + 1)) {
            std::printf("Nav faces: too many old blocks waiting; a table grows as the game has it (%llu so far)\n",
                        ull(g_left.load()));
        }
        return;
    }
    const u64 n = g_kept.fetch_add(1, std::memory_order_relaxed) + 1;
    if (LogThis(n)) {
        std::printf("Nav faces: a table of %d grows, its old block %#llx is kept for now (%llu kept, %llu freed so far)\n",
                    count, ull(old), ull(n), ull(g_freed.load()));
    }
}

BB_COOP_SYSV u64 GrowFaces(u64 allocator, Table* table, s32 place_bytes) {
    Keep(allocator, table, place_bytes);
    return reinterpret_cast<GrowFn>(coop::Guest(kGrow))(allocator, table, place_bytes);
}
BB_COOP_SYSV u64 GrowData(u64 allocator, Table* table, s32 places, s32 place_bytes) {
    Keep(allocator, table, place_bytes);
    return reinterpret_cast<ReserveFn>(coop::Guest(kReserve))(allocator, table, places, place_bytes);
}

template <typename T> T Load(u64 at) { return *reinterpret_cast<const T*>(at); }

/// This thread has a Havok memory router (the main thread from the game's start to its end).
bool HasRouter() {
#ifdef _WIN32
    const u64 thread = reinterpret_cast<u64>(TlsGetValue(runtime_win_tls_slot()));
    return thread && Load<u64>(thread + Load<u64>(coop::Guest(kRouterSlot)));
#else
    return true;
#endif
}
} // namespace

void Tick() {
    if (!g_on) return;
    static std::vector<Block> due;
    static bool no_router = false;
    if (!HasRouter()) {
        if (!no_router && g_kept.load(std::memory_order_relaxed)) {
            no_router = true;
            std::printf("Nav faces: the main thread has no Havok memory; the old blocks wait\n");
        }
        return;
    }
    g_outgrown->Tick(NowMs(), due);
    for (const Block& b : due) {
        reinterpret_cast<FreeFn>(Load<u64>(Load<u64>(b.allocator) + kFreeMethod))(b.allocator, b.data, s32(b.bytes));
        const u64 n = g_freed.fetch_add(1, std::memory_order_relaxed) + 1;
        if (LogThis(n)) {
            std::printf("Nav faces: old block %#llx (%u bytes) freed %llu ms after its table grew (%llu kept, %llu freed "
                        "so far)\n", ull(b.data), b.bytes, ull(NowMs() - b.ms), ull(g_kept.load()), ull(n));
        }
    }
}

void Install() {
    if (bbenv::EnvOffWord("BB_NAV_FACES")) {
        std::printf("Nav faces: off (BB_NAV_FACES=0)\n");
        return;
    }
    if (!BbEngine::FrameTickInstalled()) {
        std::printf("Nav faces: off, no frame hook to free the old blocks from\n");
        return;
    }
    // Both calls, the growths' test of the "not its own" bit (mov edx, [rbx+0xc]; test edx, edx; js), and the free.
    if (!coop::CallsTo(kFacesCall, kGrow) || !coop::CallsTo(kDataCall, kReserve) ||
        !coop::Matches(kGrow + 0x3b, {0x8b, 0x53, 0x0c, 0x85, 0xd2, 0x78, 0x1c}) ||
        !coop::Matches(kReserve + 0x2b, {0x8b, 0x53, 0x0c, 0x85, 0xd2, 0x78, 0x28}) ||
        !coop::Matches(kFreeCode, {0x55, 0x53, 0x50, 0x89, 0xd5, 0x48, 0x89, 0xf3}) ||
        !coop::Matches(kFreeCode + 0x1b, {0x48, 0x8b, 0x78, 0x58, 0x48, 0x8b, 0x07, 0x48, 0x8b, 0x40, 0x28})) {
        std::printf("Nav faces: guest +%#llx / +%#llx is not the expected code; left alone\n", ull(kFacesCall), ull(kDataCall));
        return;
    }
    g_outgrown = new Outgrown;
    // Each of the two is right by itself.
    const bool faces = coop::HookCallSite(kFacesCall, kGrow, reinterpret_cast<const void*>(&GrowFaces), "nav faces: faces");
    const bool data = coop::HookCallSite(kDataCall, kReserve, reinterpret_cast<const void*>(&GrowData), "nav faces: data");
    g_on = faces || data;
    std::printf("Nav faces: %s: the block a navigation face table outgrows is freed some frames later\n",
                faces && data ? "on" : g_on ? "partly on" : "not installed");
}
} // namespace BbNavFaces
