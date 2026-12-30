// SPDX-License-Identifier: GPL-3.0-or-later
// HUD text and sound crash guards (visy 0.8.0 aed502bfb, from droogie/bbhost, GPL-3.0-or-later: 7fea28a, 4b18a86,
// 46b2f8c, 8551763, 3e609c7, 4d9fb54, f1d4fa3; e6ec6fa ours). visy's sections 4 and 5 of his bbport_stability.cpp with the stub
// helpers they use, as a file of their own (our tree has no bbport_stability; as bbport_gx_query_guard.cpp). Each site
// is compared byte for byte with the 1.09 code first; a site that differs is left alone with a log line. Switches
// (default on):
//   BB_SF_MOVIE_LOCK=0     the game's HUD update (+0x1bf7c20) runs without its movie's lock (the game's own)
//   BB_SF_HUD_FIRST_LOCK=0 a new HUD's first update runs without that lock, as before 0.3.5 beta 1
//   BB_SF_TEXT_GUARD=0     a text shown before its layout exists is not guarded (+0x12d5e0 / +0x12df80)
//   BB_FMOD_RING_GUARD=0   a sound freed while still in FMOD's sound ring is not taken out first (+0xdab3a0)
//   BB_MOVIE_DRAW_WAIT=0   the attract movie's frame draw / close (+0x28fe7c0 / +0x28fe2e0) do not wait for GXRenderThread
//   BB_SF_MESH_GUARD=0     a UI mesh fill into a buffer with no memory (+0x10b3406, +0x11df72) is not skipped
//   BB_FACEGEN_LOCK=0      a face job's removal does not wait for FaceGenMan's worker (+0x184b921 tries the lock again)
//   BB_FACEGEN_GUARD=0     a face job whose part data is released (+0x18562ba) is run again (null read at +0x18562dc)
//   BB_ARENA_GUARD=0       a render command the frame arena had no memory for (+0x21d5b35, +0x2199303) is not dropped
//   BB_ARENA_FAIL_TEST=N   test aid (off by default): every N-th pass of the +0x2199303 guard drops its command
#include "bbport_crash_guards.h"
#include "bbport_arena_guard_logic.h"
#include "bbport_scaleform_logic.h"
#include "bbport_fmod_logic.h"
#include "bbport_facegen_logic.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

extern "C" void* runtime_low_map(size_t size, int prot); // src/runtime_memory.c
extern "C" int runtime_memory_is_mapped(std::uintptr_t address, std::uint64_t size); // src/runtime_memory.c
extern "C" int runtime_guest_mutex_acquire(void** slot, std::uint64_t usec, std::uint64_t* waited_us); // runtime_mutex.c
extern "C" void runtime_guest_mutex_release(void** slot);

#define BB_SYSV __attribute__((sysv_abi))

namespace BbCrashGuards {
namespace {
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using ull = unsigned long long;

u8* image = nullptr;
u64 image_size = 0;

bool On(const char* name) {
    const char* e = std::getenv(name);
    return !(e && e[0] == '0');
}

u64 Rd64(u64 address) {
    u64 v;
    std::memcpy(&v, reinterpret_cast<const void*>(address), 8);
    return v;
}
u32 Rd32(u64 address) {
    u32 v;
    std::memcpy(&v, reinterpret_cast<const void*>(address), 4);
    return v;
}

/// The image holds `bytes` at guest offset `off`.
bool Matches(u64 off, std::initializer_list<u8> bytes) {
    if (off + bytes.size() > image_size) {
        return false;
    }
    return std::memcmp(image + off, bytes.begin(), bytes.size()) == 0;
}

/// A `call rel32` at guest offset `off` to guest offset `target`.
bool CallsTo(u64 off, u64 target) {
    if (off + 5 > image_size || image[off] != 0xe8) {
        return false;
    }
    std::int32_t rel;
    std::memcpy(&rel, image + off + 1, 4);
    return off + 5 + std::int64_t(rel) == target;
}

// ---- Stubs next to the image (rel32 reach) ----
u8* stub_page = nullptr;
std::size_t stub_used = 0;
constexpr std::size_t StubPageSize = 16384;

u8* MapNear(std::size_t size) {
    const u64 base = reinterpret_cast<u64>(image);
#ifdef _WIN32
    // The image is the first block of the runtime's low guest area, which is reserved for the
    // guest as a whole: the next low block lies right after the image, within rel32 reach (as in
    // bbport_game_menu.cpp). Fixed hints around the image all fall into that reservation.
    if (void* p = runtime_low_map(size, 3 /* read | write; VirtualProtect later */)) {
        const u64 at = reinterpret_cast<u64>(p);
        if (at >= base && at + size <= base + (2ull << 30) - (1ull << 20)) {
            return static_cast<u8*>(p);
        }
    }
#endif
    for (u64 k = 1; k <= 64; ++k) {
        for (const u64 hint : {base - k * (16ull << 20), base + image_size + k * (16ull << 20)}) {
#ifdef _WIN32
            void* p = VirtualAlloc(reinterpret_cast<void*>(hint & ~u64(0xffff)), size, MEM_RESERVE | MEM_COMMIT,
                                   PAGE_READWRITE);
            if (p) {
                return static_cast<u8*>(p);
            }
#else
            void* p = mmap(reinterpret_cast<void*>(hint), size, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            if (p != MAP_FAILED) {
                return static_cast<u8*>(p);
            }
#endif
        }
    }
    return nullptr;
}

bool Rel32(u64 from_next, u64 to, std::int32_t& rel) {
    const std::int64_t d = std::int64_t(to) - std::int64_t(from_next);
    if (d < INT32_MIN || d > INT32_MAX) {
        return false;
    }
    rel = std::int32_t(d);
    return true;
}

struct Emitter {
    std::array<u8, 256> code{};
    std::size_t size = 0;
    u64 at = 0; ///< where the stub will be placed
    bool ok = true;
    void Bytes(std::initializer_list<u8> bytes) {
        for (const u8 b : bytes) {
            code[size++] = b;
        }
    }
    void U32(u32 v) {
        std::memcpy(&code[size], &v, 4);
        size += 4;
    }
    void U64(u64 v) {
        std::memcpy(&code[size], &v, 8);
        size += 8;
    }
    /// jmp rel32 / jz rel32 to an absolute address (in the image).
    void JmpTo(u64 target) {
        Bytes({0xe9});
        std::int32_t rel = 0;
        ok &= Rel32(at + size + 4, target, rel);
        U32(u32(rel));
    }
    /// jz rel32 to an absolute address (in the image).
    void JzTo(u64 target) {
        Bytes({0x0f, 0x84});
        std::int32_t rel = 0;
        ok &= Rel32(at + size + 4, target, rel);
        U32(u32(rel));
    }
    void SkipRedZone() { Bytes({0x48, 0x8d, 0xa4, 0x24, 0x80, 0xff, 0xff, 0xff}); } // lea rsp, [rsp - 128]
    void BackRedZone() { Bytes({0x48, 0x8d, 0xa4, 0x24, 0x80, 0x00, 0x00, 0x00}); } // lea rsp, [rsp + 128]
    /// Saves the caller-saved registers (the handler may change them), aligns the stack.
    void SaveVolatile() {
        Bytes({0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});
        Bytes({0x41, 0x54});             // push r12 (holds the unaligned stack pointer)
        Bytes({0x49, 0x89, 0xe4});       // mov r12, rsp
        Bytes({0x48, 0x83, 0xe4, 0xf0}); // and rsp, -16
    }
    void CallAbs(const void* fn) {
        Bytes({0x48, 0xb8}); // movabs rax, fn
        U64(reinterpret_cast<u64>(fn));
        Bytes({0xff, 0xd0}); // call rax
    }
    void RestoreVolatile() {
        Bytes({0x4c, 0x89, 0xe4}); // mov rsp, r12
        Bytes({0x41, 0x5c});       // pop r12
        Bytes({0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5f, 0x5e, 0x5a, 0x59, 0x58});
    }
    /// jmp [rip]; dq fn - an absolute jump.
    void JmpAbs(const void* fn) {
        Bytes({0xff, 0x25, 0x00, 0x00, 0x00, 0x00});
        U64(reinterpret_cast<u64>(fn));
    }
};

/// A new emitter for the next stub in the page.
Emitter NewStub() {
    Emitter e;
    e.at = reinterpret_cast<u64>(stub_page + stub_used);
    e.ok = stub_page != nullptr;
    return e;
}

/// Copies `e` into the stub page; returns its address, or 0.
u64 PlaceStub(const Emitter& e) {
    if (!e.ok || !stub_page || stub_used + e.size > StubPageSize ||
        e.at != reinterpret_cast<u64>(stub_page + stub_used)) {
        return 0;
    }
    u8* at = stub_page + stub_used;
    std::memcpy(at, e.code.data(), e.size);
    stub_used += (e.size + 15) & ~std::size_t(15);
    return reinterpret_cast<u64>(at);
}

/// Writes `jmp stub` (or `call stub`, opcode 0xe8) at guest offset `off`, `nops` more bytes after.
bool WriteBranch(u64 off, u8 opcode, u64 stub, std::size_t pad) {
    std::int32_t rel = 0;
    const u64 address = reinterpret_cast<u64>(image + off);
    if (!stub || !Rel32(address + 5, stub, rel)) {
        return false;
    }
    image[off] = opcode;
    std::memcpy(image + off + 1, &rel, 4);
    // NOPs for the rest of the instructions replaced (never executed: the jump leaves first).
    for (std::size_t i = 0; i < pad; ++i) {
        image[off + 5 + i] = 0x90;
    }
    return true;
}

// ======================================================================================
// 4. Scaleform HUD race and text-layout guard (bbhost src/engine/sf_text_layout.cpp, 7fea28a,
// 4b18a86, 46b2f8c, 8551763, 3e609c7; the rules are in bbport_scaleform_logic.h).
//  a. The game's HUD update (+0x1bf7c20: bars, enemy tags, boss list, talk window, map name, event
//     text) drives the HUD movie through GFx SetText / GotoAndPlay with no lock, beside the movie's
//     own jobs (Advance + Capture +0x1f58e50, NextCapture +0x1f59150), which hold the movie wrapper's
//     lock (+0x38, a recursive mutex over the scePthreadMutex at +0x40). BB_SF_MOVIE_LOCK=0: off.
//     The update now takes that mutex too: a stub in front of it finds the item's movie the way the
//     update itself does first (+0x1adb8a0: the movie handle at +0x20, whose method 0 returns the
//     movie; +0x1cfb0 lets that reference go), the movie's wrapper by the same handle, and
//     calls the original under the mutex. (The wrapper used to be looked up among the Advance jobs
//     seen, so a new HUD's first update, once a loading screen, ran without the lock; bbhost e6ec6fa.
//     The lookup stays for a handle that names none, and with BB_SF_HUD_FIRST_LOCK=0.) A thread that
//     holds it already runs as is; a wait past
//     100 ms runs as the game does, counted. Lock order: the game runs the update itself on the main
//     thread only while holding data_5994200, which NextCapture also takes before +0x38; Advance
//     never takes it, and no direct call leads from the update to it (its virtual calls not followed).
//     bbhost waits up to ten seconds for the lock; ours stays at 100 ms, so that an order nobody
//     thought of costs a hitch, not a hang.
//  b. A text changed after a capture's propagate pass is published with its layout-changed flag set
//     and no layout, and the text cache node's transform update (+0x12d5e0) reads +0x1c of the null
//     layout (fault at +0x12d6c0). BB_SF_TEXT_GUARD=0: off. A text node whose displayed data has no
//     layout runs the update without flag bit 0 (the part that reads the layout); when a later
//     capture brings the layout (HandleChanges +0x12df80, change 0x400), the node is marked for the
//     update with 0x10000, the flag the tree update turns into bit 0.
// Not ported from bbhost: the stranded-propagate-list repair (restrand / destrand at the capture's
// call sites) and the detector; with the lock in place the race that strands an entry no longer
// happens, and the guard keeps the game up where it does.
// ======================================================================================
constexpr u64 kHudUpdate = 0x1bf7c20;
constexpr u8 kHudUpdatePrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                     0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x28, 0x07, 0x00, 0x00};
constexpr u64 kAdvanceJob = 0x1f58e50;
constexpr u8 kAdvanceJobPrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                      0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x98, 0x00, 0x00, 0x00};
constexpr u64 kUpdateTransform = 0x12d5e0;
constexpr u8 kUpdateTransformPrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                           0x41, 0x54, 0x53, 0x48, 0x81, 0xe4, 0xe0, 0xff, 0xff, 0xff};
constexpr u64 kHandleChanges = 0x12df80;
constexpr u8 kHandleChangesPrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                         0x53, 0x50, 0x89, 0xd3, 0x49, 0x89, 0xf6};
constexpr u64 kMovieRelease = 0x1cfb0;
constexpr u8 kMovieReleasePrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53};
constexpr u64 kHudItemMovie = 0x20; // the item's movie handle
constexpr u64 kWrapperMovie = 0x18, kWrapperMutex = 0x40;
constexpr u64 kWrapperVtable = 0x5356a00;

BbScaleform::WrapperEntry sf_entries[BbScaleform::kWrapperTableSize];
BbScaleform::WrapperTable sf_table{sf_entries, BbScaleform::kWrapperTableSize};
BbScaleform::WaitSet sf_waiting;
std::atomic<u64> sf_runs{0}, sf_waits{0}, sf_wait_us{0}, sf_wait_max{0}, sf_timeouts{0}, sf_no_wrapper{0}, sf_already{0},
    sf_no_mutex{0}, sf_first{0}, sf_skipped{0}, sf_marked{0}, sf_unmarked{0};
bool sf_lock_on = false, sf_first_on = false, sf_guard_on = false;

bool GameReads(u64 a, std::size_t) { return a >= 0x10000; }
bool Mapped(u64 a, std::size_t n) { return a >= 0x10000 && runtime_memory_is_mapped(std::uintptr_t(a), n) != 0; }
bool LogThis(u64 n) { return n <= 16 || (n & (n - 1)) == 0; }

/// The Advance job's prologue stub: the wrapper (rdi) holds a movie.
BB_SYSV void SfNoteWrapper(u64 w) {
    if (!Mapped(w + kWrapperMovie, 8)) {
        return;
    }
    const u64 movie = Rd64(w + kWrapperMovie);
    if (!movie) {
        return;
    }
    const u64 reused = sf_table.reused.load(std::memory_order_relaxed);
    const u64 left_out = sf_table.left_out.load(std::memory_order_relaxed);
    BbScaleform::TableNote(sf_table, w, movie, Mapped);
    if (sf_table.reused.load(std::memory_order_relaxed) > reused && reused == 0) {
        std::printf("Stability: sf lock: the movie table took its first entry again (movie %#llx)\n", ull(movie));
    }
    if (sf_table.left_out.load(std::memory_order_relaxed) > left_out && left_out == 0) {
        std::printf("Stability: sf lock: the movie table is full of live movies (%d): movie %#llx is left out, the HUD "
                    "lock does not see it\n", sf_table.size, ull(movie));
    }
}

void SfReport();
using GetMovieFn = void(BB_SYSV*)(u64* out, u64 handle);
using ReleaseFn = void(BB_SYSV*)(u64 movie);

/// The movie of the item's handle as the handle's method 0 gives it (a Ptr<Movie> through rdi), the reference that
/// call took let go again: the handle keeps its own.
u64 HandleMovie(u64 handle) {
    if (handle < 0x10000) {
        return 0;
    }
    const u64 get = Rd64(Rd64(handle));
    if (get < reinterpret_cast<u64>(image) || get >= reinterpret_cast<u64>(image) + image_size) {
        return 0;
    }
    u64 movie = 0;
    reinterpret_cast<GetMovieFn>(get)(&movie, handle);
    if (movie) {
        reinterpret_cast<ReleaseFn>(reinterpret_cast<u64>(image) + kMovieRelease)(movie);
    }
    return movie;
}

/// The HUD update's stub, before the original: takes the movie wrapper's mutex when it can. Returns the
/// mutex slot to give back afterwards (SfHudUnlock), or 0.
BB_SYSV u64 SfHudLock(u64 item) {
    const u64 handle = item >= 0x10000 ? Rd64(item + kHudItemMovie) : 0;
    const u64 movie = HandleMovie(handle);
    const auto [w, first] = BbScaleform::FindHudWrapper(sf_table, handle, movie, reinterpret_cast<u64>(image) + kWrapperVtable,
                                                        sf_first_on, Mapped);
    if (!w) {
        if (sf_no_wrapper.fetch_add(1, std::memory_order_relaxed) == 0) {
            std::printf("Stability: sf lock: the HUD update ran before its movie's Advance job was seen (movie %#llx): "
                        "it runs as the game has it until then\n", ull(movie));
        }
        return 0;
    }
    void** slot = reinterpret_cast<void**>(w + kWrapperMutex);
    std::uint64_t us = 0;
    const int rc = runtime_guest_mutex_acquire(slot, BbScaleform::kLockWaitUs, &us);
    if (us) {
        sf_waits.fetch_add(1, std::memory_order_relaxed);
        sf_wait_us.fetch_add(us, std::memory_order_relaxed);
        u64 cur = sf_wait_max.load(std::memory_order_relaxed);
        while (us > cur && !sf_wait_max.compare_exchange_weak(cur, us, std::memory_order_relaxed)) {
        }
    }
    switch (BbScaleform::LockResult(rc)) {
    case BbScaleform::LockResult::kLocked:
        {
            const u64 n = sf_runs.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n == 1) {
                std::printf("Stability: sf lock: the HUD update runs under the lock of movie %#llx (wrapper %#llx)\n",
                            ull(movie), ull(w));
            } else if (n == 10000 || n == 100000 || n % 1000000 == 0) {
                SfReport(); // the game is often ended without a normal exit: a running tally
            }
            if (first) {
                const u64 firsts = sf_first.fetch_add(1, std::memory_order_relaxed) + 1;
                if (LogThis(firsts)) {
                    std::printf("Stability: sf lock: a new HUD's first update runs under its movie's lock (movie %#llx, "
                                "wrapper %#llx, %llu so far)\n", ull(movie), ull(w), ull(firsts));
                }
            }
        }
        break;
    case BbScaleform::LockResult::kAlreadyHeld:
        sf_already.fetch_add(1, std::memory_order_relaxed);
        break;
    case BbScaleform::LockResult::kTimedOut: {
        const u64 n = sf_timeouts.fetch_add(1, std::memory_order_relaxed) + 1;
        if (LogThis(n)) {
            std::printf("Stability: sf lock: the HUD update waited %llu us for its movie's lock (wrapper %#llx) and ran "
                        "without it, as the game has it (%llu so far)\n", ull(us), ull(w), ull(n));
        }
        break;
    }
    default:
        sf_no_mutex.fetch_add(1, std::memory_order_relaxed);
        break;
    }
    return BbScaleform::MustRelease(rc) ? reinterpret_cast<u64>(slot) : 0;
}

BB_SYSV void SfHudUnlock(u64 slot) {
    if (slot) {
        runtime_guest_mutex_release(reinterpret_cast<void**>(slot));
    }
}

/// The transform update's stub (rdi: the text cache node, esi: its flags in r8d): the flags to run with.
BB_SYSV u64 SfTextFlags(u64 node, u64 flags) {
    const BbScaleform::Decision d = BbScaleform::Decide(node, u32(flags), GameReads);
    if (!d.skipped) {
        return flags;
    }
    sf_waiting.Add(node);
    const u64 n = sf_skipped.fetch_add(1, std::memory_order_relaxed) + 1;
    if (LogThis(n)) {
        std::printf("Stability: sf text: a text is shown before its layout exists (cache node %#llx, data %#llx): its "
                    "transform update runs without the layout's part, done again once the layout arrives (%llu so "
                    "far)\n", ull(node), ull(d.data), ull(n));
    }
    return d.flags;
}

/// HandleChanges' stub (rdi: the node, esi: the change flags).
BB_SYSV void SfTextChanged(u64 node, u64 changes) {
    if (!(u32(changes) & BbScaleform::kChangeTextLayout) || sf_waiting.Count() == 0) {
        return;
    }
    const u64 data = BbScaleform::EntryData(Rd64(node + BbScaleform::kNodeEntry), BbScaleform::kPageDisplay, GameReads);
    if (!data || Rd64(data + BbScaleform::kTextLayout) == 0 || !sf_waiting.Take(node)) {
        return;
    }
    // Its layout is on display now: the part the guard took out runs in this capture's tree update.
    const bool marked = BbScaleform::MarkForUpdate(node, BbScaleform::kNodeRetransform, GameReads);
    const u64 n = (marked ? sf_marked : sf_unmarked).fetch_add(1, std::memory_order_relaxed) + 1;
    if (LogThis(n)) {
        std::printf("Stability: sf text: cache node %#llx has its layout now - %s (%llu so far)\n", ull(node),
                    marked ? "marked for its transform update" : "not marked (no root, or its update under way)", ull(n));
    }
}

void SfReport() {
    if (sf_lock_on && (sf_runs || sf_timeouts || sf_no_wrapper || sf_already)) {
        std::printf("Stability: sf lock: the HUD update ran %llu time(s) under its movie's lock (%llu a new HUD's first); %llu waited (%llu us in "
                    "all, longest %llu us), %llu waited past %llu ms and ran without it; %llu before its movie's Advance "
                    "job was seen, %llu with the lock held already, %llu without a usable mutex; movie table: %llu "
                    "entries taken again, %llu movies left out\n",
                    ull(sf_runs), ull(sf_first), ull(sf_waits), ull(sf_wait_us), ull(sf_wait_max), ull(sf_timeouts),
                    ull(BbScaleform::kLockWaitUs / 1000), ull(sf_no_wrapper), ull(sf_already), ull(sf_no_mutex),
                    ull(sf_table.reused.load()), ull(sf_table.left_out.load()));
    }
    if (sf_guard_on && (sf_skipped || sf_marked || sf_unmarked)) {
        std::printf("Stability: sf text: %llu text update(s) ran without their layout's part; %llu node(s) marked again "
                    "when it arrived, %llu not marked, %d still waiting\n",
                    ull(sf_skipped), ull(sf_marked), ull(sf_unmarked), sf_waiting.Count());
    }
    std::fflush(stdout);
}

/// The image holds `n` bytes `bytes` at guest offset `off`.
bool MatchesBytes(u64 off, const u8* bytes, std::size_t n) {
    return off + n <= image_size && std::memcmp(image + off, bytes, n) == 0;
}

/// The moved prologue of the function at `off` and a jump back past it: the original, callable.
u64 PlaceTrampoline(u64 off, const u8* prologue, std::size_t n) {
    Emitter t = NewStub();
    for (std::size_t i = 0; i < n; ++i) {
        t.Bytes({prologue[i]});
    }
    t.JmpTo(reinterpret_cast<u64>(image) + off + n);
    return PlaceStub(t);
}

bool InstallHudLock() {
    const std::size_t n = sizeof(kHudUpdatePrologue);
    if (!MatchesBytes(kHudUpdate, kHudUpdatePrologue, n) ||
        !MatchesBytes(kAdvanceJob, kAdvanceJobPrologue, sizeof(kAdvanceJobPrologue)) ||
        !MatchesBytes(kMovieRelease, kMovieReleasePrologue, sizeof(kMovieReleasePrologue))) {
        std::printf("Stability: sf lock: guest +0x%llx / +0x%llx is not the expected code; left alone\n", ull(kHudUpdate),
                    ull(kAdvanceJob));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    // The Advance job notes its wrapper, then runs as it was.
    Emitter a = NewStub();
    a.SaveVolatile();
    a.CallAbs(reinterpret_cast<const void*>(&SfNoteWrapper)); // rdi: the wrapper
    a.RestoreVolatile();
    for (const u8 b : kAdvanceJobPrologue) {
        a.Bytes({b});
    }
    a.JmpTo(base + kAdvanceJob + sizeof(kAdvanceJobPrologue));
    const u64 advance_stub = PlaceStub(a);
    const u64 original = PlaceTrampoline(kHudUpdate, kHudUpdatePrologue, n);
    if (!advance_stub || !original) {
        std::printf("Stability: sf lock: no stub space; left alone\n");
        return false;
    }
    // The HUD update: item (rdi), state (rsi), dt (xmm0), run under the wrapper's mutex. Frame: 56 bytes
    // (xmm0 at 0, the mutex slot at 16, rax at 24) under the six saved argument registers.
    Emitter e = NewStub();
    e.Bytes({0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41, 0x51}); // push rdi, rsi, rdx, rcx, r8, r9
    e.Bytes({0x48, 0x83, 0xec, 0x38});                         // sub rsp, 56
    e.Bytes({0x0f, 0x11, 0x04, 0x24});                         // movups [rsp], xmm0
    e.CallAbs(reinterpret_cast<const void*>(&SfHudLock));      // rdi: the item
    e.Bytes({0x48, 0x89, 0x44, 0x24, 0x10});                   // mov [rsp + 16], rax
    e.Bytes({0x48, 0x8b, 0x7c, 0x24, 0x60});                   // mov rdi, [rsp + 96]
    e.Bytes({0x48, 0x8b, 0x74, 0x24, 0x58});                   // mov rsi, [rsp + 88]
    e.Bytes({0x48, 0x8b, 0x54, 0x24, 0x50});                   // mov rdx, [rsp + 80]
    e.Bytes({0x48, 0x8b, 0x4c, 0x24, 0x48});                   // mov rcx, [rsp + 72]
    e.Bytes({0x4c, 0x8b, 0x44, 0x24, 0x40});                   // mov r8, [rsp + 64]
    e.Bytes({0x4c, 0x8b, 0x4c, 0x24, 0x38});                   // mov r9, [rsp + 56]
    e.Bytes({0x0f, 0x10, 0x04, 0x24});                         // movups xmm0, [rsp]
    e.Bytes({0xe8});                                           // call the original
    std::int32_t rel = 0;
    e.ok &= Rel32(e.at + e.size + 4, original, rel);
    e.U32(u32(rel));
    e.Bytes({0x48, 0x89, 0x44, 0x24, 0x18});                   // mov [rsp + 24], rax
    e.Bytes({0x0f, 0x11, 0x04, 0x24});                         // movups [rsp], xmm0
    e.Bytes({0x48, 0x8b, 0x7c, 0x24, 0x10});                   // mov rdi, [rsp + 16]
    e.CallAbs(reinterpret_cast<const void*>(&SfHudUnlock));
    e.Bytes({0x48, 0x8b, 0x44, 0x24, 0x18});                   // mov rax, [rsp + 24]
    e.Bytes({0x0f, 0x10, 0x04, 0x24});                         // movups xmm0, [rsp]
    e.Bytes({0x48, 0x83, 0xc4, 0x68});                         // add rsp, 104 (frame and the six saved registers)
    e.Bytes({0xc3});                                           // ret
    const u64 hud_stub = PlaceStub(e);
    if (!hud_stub) {
        std::printf("Stability: sf lock: no stub space; left alone\n");
        return false;
    }
    return WriteBranch(kAdvanceJob, 0xe9, advance_stub, sizeof(kAdvanceJobPrologue) - 5) &&
           WriteBranch(kHudUpdate, 0xe9, hud_stub, n - 5);
}

bool InstallTextGuard() {
    if (!MatchesBytes(kUpdateTransform, kUpdateTransformPrologue, sizeof(kUpdateTransformPrologue)) ||
        !MatchesBytes(kHandleChanges, kHandleChangesPrologue, sizeof(kHandleChangesPrologue))) {
        std::printf("Stability: sf text: guest +0x%llx / +0x%llx is not the expected code; left alone\n",
                    ull(kUpdateTransform), ull(kHandleChanges));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    // UpdateTransform(node = rdi, ..., flags = r8d): the flags come back in the saved r8's place.
    Emitter u = NewStub();
    u.SaveVolatile();
    u.Bytes({0x44, 0x89, 0xc6}); // mov esi, r8d
    u.CallAbs(reinterpret_cast<const void*>(&SfTextFlags));
    u.Bytes({0x49, 0x89, 0x44, 0x24, 0x20}); // mov [r12 + 32], rax (the saved r8)
    u.RestoreVolatile();
    for (const u8 b : kUpdateTransformPrologue) {
        u.Bytes({b});
    }
    u.JmpTo(base + kUpdateTransform + sizeof(kUpdateTransformPrologue));
    const u64 update_stub = PlaceStub(u);
    // HandleChanges(node = rdi, root, changes = edx).
    Emitter h = NewStub();
    h.SaveVolatile();
    h.Bytes({0x89, 0xd6}); // mov esi, edx
    h.CallAbs(reinterpret_cast<const void*>(&SfTextChanged));
    h.RestoreVolatile();
    for (const u8 b : kHandleChangesPrologue) {
        h.Bytes({b});
    }
    h.JmpTo(base + kHandleChanges + sizeof(kHandleChangesPrologue));
    const u64 changes_stub = PlaceStub(h);
    if (!update_stub || !changes_stub) {
        std::printf("Stability: sf text: no stub space; left alone\n");
        return false;
    }
    return WriteBranch(kUpdateTransform, 0xe9, update_stub, sizeof(kUpdateTransformPrologue) - 5) &&
           WriteBranch(kHandleChanges, 0xe9, changes_stub, sizeof(kHandleChangesPrologue) - 5);
}

// ======================================================================================
// 5. FMOD sound-ring guard (bbhost src/engine/fmod_ring.cpp, 4d9fb54, f1d4fa3; the rules are in
// bbport_fmod_logic.h). BB_FMOD_RING_GUARD=0: off. FMOD's MemPool free (+0xdab3a0) first takes a sound
// that is still linked out of the master sound group's ring, under FMOD's global critical section (the
// slot behind the pointer at +0x546d260). At the stream's free of a refusing shared subsound (the call
// at +0xdbe682) it also keeps the object, as a sound of its own whose open state is ERROR, so that the
// event or the release still holding it does not use freed memory; it is never played again.
// ======================================================================================
constexpr u64 kMemPoolFree = 0xdab3a0;
constexpr u8 kMemPoolFreePrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                       0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
constexpr u64 kSharedFreeReturn = 0xdbe687; // after the stream's call of the free
constexpr u64 kFmodCrit = 0x546d260;        // pointer to FMOD's critical section mutex slot
constexpr u64 kSoundVtables[4] = {0x52d7640, 0x52d7840, 0x52d7a30, 0x52d7c30};
BbFmod::Vtables fmod_vt{};
std::atomic<u64> fmod_unlinked{0}, fmod_kept{0}, fmod_kept_bytes{0};

/// MemPool::free(pool = rdi, ptr = rsi, ...): ret is the free's return address. Non-zero: the free is
/// not run (its caller ignores the result).
BB_SYSV u64 FmodFreeGuard(u64 /*pool*/, u64 p, u64 ret) {
    if (p < 0x10000 || !BbFmod::IsSound(fmod_vt, p)) {
        return 0;
    }
    const bool linked_now = BbFmod::Linked(p, GameReads);
    if (!linked_now) {
        return 0;
    }
    const BbFmod::FreeAction action = BbFmod::ChooseFree(
        linked_now, ret == reinterpret_cast<u64>(image) + kSharedFreeReturn, BbFmod::RefusedShared(p));
    void** slot = nullptr;
    if (const u64 c = Rd64(reinterpret_cast<u64>(image) + kFmodCrit)) {
        slot = reinterpret_cast<void**>(c);
    }
    std::uint64_t waited = 0;
    const int rc = slot ? runtime_guest_mutex_acquire(slot, 5000000, &waited) : 3;
    if (rc == int(BbScaleform::LockResult::kTimedOut) || rc == int(BbScaleform::LockResult::kNoMutex)) {
        return 0; // the critical section cannot be taken: the game's own free
    }
    const bool done = BbFmod::Unlink(p, GameReads);
    const bool keep = done && action == BbFmod::FreeAction::kUnlinkAndKeep;
    if (keep) {
        BbFmod::Orphan(p);
    }
    if (BbScaleform::MustRelease(rc)) {
        runtime_guest_mutex_release(slot);
    }
    if (!done) {
        return 0;
    }
    const u64 n = fmod_unlinked.fetch_add(1, std::memory_order_relaxed) + 1;
    if (keep) {
        fmod_kept.fetch_add(1, std::memory_order_relaxed);
        fmod_kept_bytes.fetch_add(BbFmod::OwnedBytes(p, GameReads), std::memory_order_relaxed);
    }
    if (LogThis(n)) {
        std::printf("Stability: fmod ring: a sound was freed while still in its sound group (sound %#llx, flags %#x): "
                    "%s (%llu so far, %llu kept)\n", ull(p), BbFmod::Rd32(p + BbFmod::kFlags),
                    keep ? "taken out of the ring and kept as a sound of its own that nothing plays again"
                         : "taken out of the ring first",
                    ull(n), ull(fmod_kept.load(std::memory_order_relaxed)));
    }
    return keep ? 1 : 0;
}

void FmodReport() {
    if (fmod_unlinked) {
        std::printf("Stability: fmod ring: the guard took %llu freed sound(s) out of the ring; kept %llu refusing shared "
                    "subsound(s) (about %llu bytes never freed)\n",
                    ull(fmod_unlinked), ull(fmod_kept), ull(fmod_kept_bytes));
        std::fflush(stdout);
    }
}

bool InstallFmodGuard() {
    if (!MatchesBytes(kMemPoolFree, kMemPoolFreePrologue, sizeof(kMemPoolFreePrologue)) ||
        !CallsTo(kSharedFreeReturn - 5, kMemPoolFree)) {
        std::printf("Stability: fmod ring: guest +0x%llx is not the expected code; left alone\n", ull(kMemPoolFree));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    for (int i = 0; i < 4; ++i) {
        fmod_vt.vt[i] = base + kSoundVtables[i];
    }
    Emitter e = NewStub();
    e.SaveVolatile();
    e.Bytes({0x49, 0x8b, 0x54, 0x24, 0x50}); // mov rdx, [r12 + 80] (the return address)
    e.CallAbs(reinterpret_cast<const void*>(&FmodFreeGuard));
    e.Bytes({0x49, 0x89, 0x44, 0x24, 0x48}); // mov [r12 + 72], rax (the saved rax)
    e.RestoreVolatile();
    e.Bytes({0x85, 0xc0});                   // test eax, eax
    e.Bytes({0x74, 0x01});                   // jz run
    e.Bytes({0xc3});                         // ret (the free is not run)
    for (const u8 b : kMemPoolFreePrologue) {
        e.Bytes({b});
    }
    e.JmpTo(base + kMemPoolFree + sizeof(kMemPoolFreePrologue));
    return WriteBranch(kMemPoolFree, 0xe9, PlaceStub(e), sizeof(kMemPoolFreePrologue) - 5);
}

// ======================================================================================
// The title's attract movie waits for GXRenderThread (visy f54d3c8e0; bbhost 41d725b, droogie/bbhost, GPL-3.0;
// ported by intent). BB_MOVIE_DRAW_WAIT=0: the game's own calls. The movie player's frame draw
// (+0x28fe7c0, called every frame by CSMovieIns::STEP_Wait_Play on the main thread with GX's
// immediate context) and its close (+0x28fe2e0, from STEP_Finish_Play) use that context while
// GXRenderThread still works on it (its last batch's pending state, the rename map's resolve): a
// null read in GX's commit (+0x26c01c3) or a null write in the map's resolve (+0x26ae211) a minute
// or two into the attract movie. The game's other main-thread code waits for the render thread's
// idle event first; these two do not. Now they do: until the event is set, bounded at 5 s (then the
// game's call goes ahead, logged). From the render thread itself nothing is waited for. Ours polls the
// event's flag (yields, then 1 ms sleeps) where visy's calls the event's own timed wait (vtable slot +0x18):
// the Live FPS clock patch set (Bloodborne.xml, 60 FPS++ Deltatime) writes a ret over that wait's timed
// call (+0x2083ec1), which the game never takes (it waits without a timeout), so a timed wait from here
// returned into its saved registers (host fault at 0x5 at the title movie). GX manager +0x348 = GXRenderThread; its idle event at +0x68
// (set once a batch and its flip are done); the thread object at +8, its pthread at thread +0x18.
// ======================================================================================
constexpr u64 kMovieDraw = 0x28fe7c0;
constexpr u64 kMovieClose = 0x28fe2e0;
constexpr u8 kMovieDrawPrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                     0x41, 0x54, 0x53, 0x48, 0x81, 0xe4, 0xe0, 0xff, 0xff, 0xff};
constexpr u8 kMovieClosePrologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x50, 0x48, 0x89, 0xfb};
constexpr u64 kGxManager = 0x55406c8;      // pointer to GX's manager
constexpr u64 kGxImmediateWrapper = 0x10;  // its immediate context's wrapper; the context at +8
constexpr u64 kGxRenderThread = 0x348;
constexpr u64 kRtThread = 0x8, kThreadPthread = 0x18, kRtIdleEvent = 0x68;
constexpr u64 kEventFlags = 0x18;
constexpr u32 kEventSet = 2;
constexpr u64 kEventVtable = 0x52b97a0;    // the Dantelion2 event's vtable
constexpr u64 kPthreadSelf = 0x208ba90;    // j_scePthreadSelf
constexpr auto kMovieWaitSpin = std::chrono::milliseconds(2);  // yield this long, then sleep 1 ms steps
constexpr auto kMovieWaitBound = std::chrono::seconds(5);

using MovieDrawFn = BB_SYSV u64 (*)(u64, u64, u64);
using MovieCloseFn = BB_SYSV u64 (*)(u64);
using SelfFn = BB_SYSV u64 (*)();
bool movie_wait_on = false;
MovieDrawFn movie_draw_orig = nullptr;
MovieCloseFn movie_close_orig = nullptr;
std::atomic<u64> movie_draws{0}, movie_immediate{0}, movie_busy{0}, movie_closes{0}, movie_closes_busy{0},
    movie_bounded{0}, movie_waited_us{0}, movie_longest_us{0};

/// Waits until GXRenderThread (object `rt`) is idle; no wait from the render thread itself. `busy` counts
/// the call when it had to wait. Bounded; the game's call goes ahead after the bound (logged).
void MovieWaitIdle(u64 rt, const char* what, u64 n, std::atomic<u64>& busy) {
    const u64 event = rt + kRtIdleEvent;
    if ((Rd32(event + kEventFlags) & kEventSet) != 0) {
        return;
    }
    const u64 base = reinterpret_cast<u64>(image);
    const u64 thread = Rd64(rt + kRtThread);
    if (thread >= 0x10000 && Rd64(thread + kThreadPthread) == reinterpret_cast<SelfFn>(image + kPthreadSelf)()) {
        return; // the render thread itself
    }
    if (Rd64(event) != base + kEventVtable) {
        return; // not the event we know
    }
    const u64 k = busy.fetch_add(1, std::memory_order_relaxed);
    const auto t0 = std::chrono::steady_clock::now();
    bool done = true;
    while ((Rd32(event + kEventFlags) & kEventSet) == 0) {
        const auto waited = std::chrono::steady_clock::now() - t0;
        if (waited > kMovieWaitBound) {
            done = false;
            break;
        }
        if (waited < kMovieWaitSpin) {
            std::this_thread::yield();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    const u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    movie_waited_us.fetch_add(us, std::memory_order_relaxed);
    u64 longest = movie_longest_us.load(std::memory_order_relaxed);
    while (us > longest && !movie_longest_us.compare_exchange_weak(longest, us, std::memory_order_relaxed)) {
    }
    if (!done) {
        if (movie_bounded.fetch_add(1, std::memory_order_relaxed) < 8) {
            std::printf("Stability: movie: the %s %llu waited %llu ms for GXRenderThread to go idle and goes ahead without it\n",
                        what, ull(n), ull(us / 1000));
        }
    } else if (k == 0) {
        std::printf("Stability: movie: the %s %llu waited %llu us for GXRenderThread to finish its frame first\n", what, ull(n),
                    ull(us));
    }
}

/// GX's render thread object, or 0 before GX is up; `immediate` = GX's immediate context.
u64 MovieRenderThread(u64* immediate) {
    const u64 gx = Rd64(reinterpret_cast<u64>(image) + kGxManager);
    if (gx < 0x10000) {
        return 0;
    }
    const u64 wrapper = Rd64(gx + kGxImmediateWrapper);
    *immediate = wrapper >= 0x10000 ? Rd64(wrapper + 8) : 0;
    return wrapper >= 0x10000 ? Rd64(gx + kGxRenderThread) : 0;
}

BB_SYSV u64 MovieDraw(u64 player, u64 ctx, u64 out) {
    const u64 n = movie_draws.fetch_add(1, std::memory_order_relaxed);
    u64 immediate = 0;
    const u64 rt = MovieRenderThread(&immediate);
    if (rt >= 0x10000 && ctx && ctx == immediate) {
        movie_immediate.fetch_add(1, std::memory_order_relaxed);
        MovieWaitIdle(rt, "draw", n, movie_busy);
    }
    return movie_draw_orig(player, ctx, out);
}

BB_SYSV u64 MovieClose(u64 player) {
    const u64 n = movie_closes.fetch_add(1, std::memory_order_relaxed);
    u64 immediate = 0;
    const u64 rt = MovieRenderThread(&immediate);
    if (rt >= 0x10000) {
        MovieWaitIdle(rt, "close", n, movie_closes_busy);
    }
    return movie_close_orig(player);
}

void MovieReport() {
    if (movie_draws || movie_closes) {
        std::printf("Stability: movie: %llu frame draws (%llu on the immediate context, %llu waited for GXRenderThread), "
                    "%llu closes (%llu waited); waited %llu ms in all, longest %llu ms, %llu went ahead after the bound\n",
                    ull(movie_draws), ull(movie_immediate), ull(movie_busy), ull(movie_closes), ull(movie_closes_busy),
                    ull(movie_waited_us / 1000), ull(movie_longest_us / 1000), ull(movie_bounded));
        std::fflush(stdout);
    }
}

bool InstallMovieWait() {
    if (!MatchesBytes(kMovieDraw, kMovieDrawPrologue, sizeof(kMovieDrawPrologue)) ||
        !MatchesBytes(kMovieClose, kMovieClosePrologue, sizeof(kMovieClosePrologue))) {
        std::printf("Stability: movie: guest +0x%llx / +0x%llx is not the expected code; left alone\n", ull(kMovieDraw),
                    ull(kMovieClose));
        return false;
    }
    const u64 draw_orig = PlaceTrampoline(kMovieDraw, kMovieDrawPrologue, sizeof(kMovieDrawPrologue));
    const u64 close_orig = PlaceTrampoline(kMovieClose, kMovieClosePrologue, sizeof(kMovieClosePrologue));
    Emitter d = NewStub();
    d.JmpAbs(reinterpret_cast<const void*>(&MovieDraw));
    const u64 draw_stub = PlaceStub(d);
    Emitter c = NewStub();
    c.JmpAbs(reinterpret_cast<const void*>(&MovieClose));
    const u64 close_stub = PlaceStub(c);
    if (!draw_orig || !close_orig || !draw_stub || !close_stub) {
        std::printf("Stability: movie: no stub space; left alone\n");
        return false;
    }
    movie_draw_orig = reinterpret_cast<MovieDrawFn>(draw_orig);
    movie_close_orig = reinterpret_cast<MovieCloseFn>(close_orig);
    return WriteBranch(kMovieDraw, 0xe9, draw_stub, sizeof(kMovieDrawPrologue) - 5) &&
           WriteBranch(kMovieClose, 0xe9, close_stub, sizeof(kMovieClosePrologue) - 5);
}

// ======================================================================================
// 7. Scaleform mesh fill into a buffer with no memory (NW-618899b; ours, not from bbhost).
// BB_SF_MESH_GUARD=0: off. The UI renderer's mesh fill (+0x10b33a0, GXRenderThread; called per mesh
// from +0x11df17) asks the mesh buffer for its data pointer (vtable +0x78, at +0x10b3402), adds the
// mesh's offset (+0x10b3406) and copies the vertices there, then the indices behind them. Guests in
// co-op crashed three times with that pointer null (memcpy to 0x20), mostly at the host's lamp travel.
// The cause of the null buffer is not traced (no dump); a fill whose destination lies in the null page
// is skipped (to the function's epilogue at +0x10b349f), so that mesh misses its draw data once.
// The "null page" is all of the low 4 GB: the data pointer is the mesh's place in a chunk of 0xc0000 bytes (+0x33f310;
// the size is set at +0x33cc9f) added to the chunk's base, so with a null base it is any number up to that size. The
// runtime gives the guest no memory below 0x800000000. (Until 0.3.5 beta 1 the limit was 0x10000.)
//
// The batch loop that calls it (+0x11dee0) has a second branch for meshes whose vertices are
// converted (+0x11df30, NW-a08f4da: a host crashed there as the glyph screen opened): it maps the
// buffer itself (vtable +0x78 at +0x11df65; vertex pointer to [rbp-0x1c8], index pointer to
// [rbp-0x1d0]) and hands the vertex pointer plus the mesh's offset to the converting copy
// (+0xe5c00; null write at +0xe5abc), then copies the indices (+0xe6430). With the vertex pointer
// in the null page both copies are skipped: the loop goes on at +0x11df1d, where the first branch
// does the same bookkeeping (next mesh, offsets), with r12d and [rbp-0x1e0] set as that code has them.
// The buffer is mapped once a batch: a later mesh finds [rbp-0x1c8] set and jumps (+0x11df41) over the map call to
// +0x11df72. The check sits there, where both ways meet, so every converted mesh passes it once. (Before, it sat at
// +0x11df6b, behind the map call only: after a mesh skipped at 0x6250 the next one was written there, NW-4838380.)
// ======================================================================================
constexpr u64 kMeshFillAdd = 0x10b3406;  // add r13, [rbp-0x50]; mov [rbp-0x50], r13
constexpr u8 kMeshFillAddBytes[] = {0x4c, 0x03, 0x6d, 0xb0, 0x4c, 0x89, 0x6d, 0xb0};
constexpr u64 kMeshFillNext = 0x10b340e; // and rbx, -2
constexpr u64 kMeshFillEnd = 0x10b349f;  // the stack check and epilogue
constexpr u8 kMeshFillEndBytes[] = {0x48, 0x8b, 0x05}; // mov rax, [rip + ...]
// mov [rbp-0x1ec], r12d; mov rcx, [rbp-0x1c8]; test rcx, rcx; jne +0x11df72: the pointer of the batch's first map
constexpr u64 kBatchMapped = 0x11df30;
constexpr u8 kBatchMappedBytes[] = {0x44, 0x89, 0xa5, 0x14, 0xfe, 0xff, 0xff, 0x48, 0x8b, 0x8d,
                                    0x38, 0xfe, 0xff, 0xff, 0x48, 0x85, 0xc9, 0x75, 0x2f};
constexpr u64 kBatchMapCall = 0x11df65; // call [rax+0x78]; mov r8, r12; mov rcx, [rbp-0x1c8]
constexpr u8 kBatchMapCallBytes[] = {0xff, 0x50, 0x78, 0x4d, 0x89, 0xe0, 0x48, 0x8b, 0x8d, 0x38, 0xfe, 0xff, 0xff};
constexpr u64 kBatchConvert = 0x11df72; // mov [rbp-0x1e0], r8: the converting copy's set-up, both ways
constexpr u8 kBatchConvertBytes[] = {0x4c, 0x89, 0x85, 0x20, 0xfe, 0xff, 0xff};
constexpr u64 kBatchConvertNext = kBatchConvert + sizeof(kBatchConvertBytes); // mov [rbp-0x1d1], r14b
constexpr u8 kBatchConvertNextBytes[] = {0x44, 0x88, 0xb5, 0x2f, 0xfe, 0xff, 0xff};
static_assert(kBatchMapped + sizeof(kBatchMappedBytes) + kBatchMappedBytes[sizeof(kBatchMappedBytes) - 1] == kBatchConvert);
static_assert(kBatchMapCall + sizeof(kBatchMapCallBytes) == kBatchConvert);
constexpr u64 kBatchNext = 0x11df1d;    // lea rax, [r15+0x44]; add r15, 0x48; jmp +0x11dffc
constexpr u8 kBatchNextBytes[] = {0x49, 0x8d, 0x47, 0x44, 0x49, 0x83, 0xc7, 0x48, 0xe9, 0xd2, 0x00, 0x00, 0x00};
std::atomic<u64> mesh_skipped{0};

BB_SYSV void MeshSkipped(u64 destination) {
    const u64 n = ++mesh_skipped;
    if (LogThis(n)) {
        std::printf("Stability: sf mesh: fill into 0x%llx skipped (the mesh buffer has no memory; %llu so far)\n",
                    ull(destination), ull(n));
        std::fflush(stdout);
    }
}

void MeshReport() {
    if (const u64 n = mesh_skipped.load()) {
        std::printf("Stability: sf mesh: %llu fills into a buffer with no memory skipped\n", ull(n));
        std::fflush(stdout);
    }
}

bool InstallMeshGuard() {
    if (!MatchesBytes(kMeshFillAdd, kMeshFillAddBytes, sizeof(kMeshFillAddBytes)) ||
        !MatchesBytes(kMeshFillEnd, kMeshFillEndBytes, sizeof(kMeshFillEndBytes))) {
        std::printf("Stability: sf mesh: guest +0x%llx is not the expected code; left alone\n", ull(kMeshFillAdd));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    Emitter e = NewStub();
    e.Bytes({0x4c, 0x03, 0x6d, 0xb0}); // add r13, [rbp-0x50]
    e.Bytes({0x4c, 0x89, 0xe8});       // mov rax, r13 (rax: the map call's, written next at +0x10b3416)
    e.Bytes({0x48, 0xc1, 0xe8, 0x20}); // shr rax, 32
    e.Bytes({0x74, 0x09});             // jz skip (over the next 9 bytes)
    e.Bytes({0x4c, 0x89, 0x6d, 0xb0}); // mov [rbp-0x50], r13
    e.JmpTo(base + kMeshFillNext);
    // skip: only callee-saved registers and the frame are live here (the call before clobbered the rest).
    e.SaveVolatile();
    e.Bytes({0x4c, 0x89, 0xef}); // mov rdi, r13
    e.CallAbs(reinterpret_cast<const void*>(&MeshSkipped));
    e.RestoreVolatile();
    e.JmpTo(base + kMeshFillEnd);
    const u64 stub = PlaceStub(e);
    if (!stub) {
        std::printf("Stability: sf mesh: no stub space; left alone\n");
        return false;
    }
    return WriteBranch(kMeshFillAdd, 0xe9, stub, sizeof(kMeshFillAddBytes) - 5);
}

/// The converting branch of the batch loop: both copies skipped when the map gave no memory.
bool InstallBatchFillGuard() {
    if (!MatchesBytes(kBatchMapped, kBatchMappedBytes, sizeof(kBatchMappedBytes)) ||
        !MatchesBytes(kBatchMapCall, kBatchMapCallBytes, sizeof(kBatchMapCallBytes)) ||
        !MatchesBytes(kBatchConvert, kBatchConvertBytes, sizeof(kBatchConvertBytes)) ||
        !MatchesBytes(kBatchConvertNext, kBatchConvertNextBytes, sizeof(kBatchConvertNextBytes)) ||
        !MatchesBytes(kBatchNext, kBatchNextBytes, sizeof(kBatchNextBytes))) {
        std::printf("Stability: sf mesh: guest +0x%llx is not the expected code; left alone\n", ull(kBatchConvert));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    Emitter e = NewStub();
    e.Bytes({0x4c, 0x89, 0x85, 0x20, 0xfe, 0xff, 0xff}); // mov [rbp-0x1e0], r8 (read at +0x11e007)
    e.Bytes({0x48, 0x89, 0xc8});                         // mov rax, rcx (rax: written next at +0x11df80)
    e.Bytes({0x48, 0xc1, 0xe8, 0x20});                   // shr rax, 32 (the flags are written before they are read)
    e.Bytes({0x74, 0x05});                               // jz skip (over the next 5 bytes)
    e.JmpTo(base + kBatchConvertNext);
    // skip: what the loop goes on with is callee-saved or in the frame.
    e.SaveVolatile();
    e.Bytes({0x48, 0x89, 0xcf}); // mov rdi, rcx
    e.CallAbs(reinterpret_cast<const void*>(&MeshSkipped));
    e.RestoreVolatile();
    e.Bytes({0x44, 0x8b, 0xa5, 0x14, 0xfe, 0xff, 0xff}); // mov r12d, [rbp-0x1ec] (as at +0x11dfe5)
    e.JmpTo(base + kBatchNext);
    const u64 stub = PlaceStub(e);
    if (!stub) {
        std::printf("Stability: sf mesh: no stub space; left alone\n");
        return false;
    }
    return WriteBranch(kBatchConvert, 0xe9, stub, sizeof(kBatchConvertBytes) - 5);
}

// ======================================================================================
// 5. NPC talk target (Supermedo 1a4ba07ad "NPC Talk Crash Fix"). The event / NPC talk routine at
// +0x17bca.. walks a list of talk entries and, for each, looks the target up (call +0x2045bc0 on
// the entry's pointer) and calls virtual method 0x470 on the result with no null check; a missing
// target faults at +0x17bcb59 (mov rcx, [rax]). The nop padding at +0x17bcb33 takes a check
// (test rax, rax; je loop head at +0x17bcb40; mov rcx, [rax]; jmp back to +0x17bcb5c) and the
// load becomes a jump to it, so a missing target counts as "not matching" and the loop goes on.
// BB_NPC_TALK_GUARD=0: off.
// ======================================================================================
constexpr u64 kTalkPad = 0x17bcb33, kTalkLoad = 0x17bcb59, kTalkCall = 0x17bcb54, kTalkLookup = 0x2045bc0;

bool InstallNpcTalkGuard() {
    const bool ok = CallsTo(kTalkCall, kTalkLookup) && Matches(kTalkLoad, {0x48, 0x8b, 0x08}) &&
                    Matches(kTalkPad, {0x66, 0x66, 0x66, 0x66, 0x2e, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00}) &&
                    Matches(0x17bcb40, {0x41, 0xff, 0xc4}) && Matches(0x17bcb5c, {0x48, 0x89, 0xc7});
    if (!ok) {
        std::printf("Stability: npc talk: guest +0x%llx is not the expected code; left alone\n", ull(kTalkLoad));
        return false;
    }
    // Both sites are written whole or not at all (the checks above cover both).
    static const u8 pad[13] = {0xeb, 0x0b, 0x48, 0x85, 0xc0, 0x74, 0x06, 0x48, 0x8b, 0x08, 0xeb, 0x1d, 0x90};
    std::memcpy(image + kTalkPad, pad, sizeof(pad));
    image[kTalkLoad] = 0xeb;
    image[kTalkLoad + 1] = 0xda;
    image[kTalkLoad + 2] = 0x90;
    std::printf("Stability: npc talk: a missing talk target counts as not matching (guard installed)\n");
    return true;
}

// ======================================================================================
// 6. Online event without its data (Supermedo f1999924d). The game's event description (+0x1eb3d10,
// called from +0x1e8a920) returns whether it could describe the event: r13 is the event, r12 its
// data, and the low byte of r12 the answer; an event type it does not know goes to +0x1eb3dd0
// (xor r12d, r12d: "could not"). Case 0 of its switch (+0x1eb3de8: add r12, 0x80; lea rdi,
// [rbp-0xa0]) copies a string from the data + 0x80 with no check of the data, which was null after
// an ss.info request timed out (read at +0x1eb56b7). A stub tests r12 first and, with no data, goes
// the way an unknown event goes; with data it runs the case's own first two instructions and
// carries on at +0x1eb3df3. Case 0 is the jump table's only entry into the 11 replaced bytes (the
// 37 entries and the function's branches checked). BB_EVENT_DATA_GUARD=0: off.
// ======================================================================================
constexpr u64 kEventCase = 0x1eb3de8, kEventUnknown = 0x1eb3dd0, kEventCaseRest = 0x1eb3df3;
constexpr u8 kEventCaseBytes[] = {0x49, 0x83, 0xec, 0x80, 0x48, 0x8d, 0xbd, 0x60, 0xff, 0xff, 0xff};
constexpr u8 kEventUnknownBytes[] = {0x45, 0x31, 0xe4, 0xe9};
constexpr u8 kEventRestBytes[] = {0x4c, 0x89, 0xe6, 0xe8}; // mov rsi, r12; call
static_assert(kEventCase + sizeof(kEventCaseBytes) == kEventCaseRest);

bool InstallEventDataGuard() {
    if (!MatchesBytes(kEventCase, kEventCaseBytes, sizeof(kEventCaseBytes)) ||
        !MatchesBytes(kEventUnknown, kEventUnknownBytes, sizeof(kEventUnknownBytes)) ||
        !MatchesBytes(kEventCaseRest, kEventRestBytes, sizeof(kEventRestBytes))) {
        std::printf("Stability: event data: guest +0x%llx is not the expected code; left alone\n", ull(kEventCase));
        return false;
    }
    const u64 base = reinterpret_cast<u64>(image);
    Emitter e = NewStub();
    e.Bytes({0x4d, 0x85, 0xe4}); // test r12, r12
    e.JzTo(base + kEventUnknown);
    for (const u8 b : kEventCaseBytes) {
        e.Bytes({b});
    }
    e.JmpTo(base + kEventCaseRest);
    const u64 stub = PlaceStub(e);
    if (!stub) {
        std::printf("Stability: event data: no stub space; left alone\n");
        return false;
    }
    if (!WriteBranch(kEventCase, 0xe9, stub, sizeof(kEventCaseBytes) - 5)) {
        std::printf("Stability: event data: the stub is out of reach; left alone\n");
        return false;
    }
    std::printf("Stability: event data: an online event with no data counts as not described (guard installed)\n");
    return true;
}

// ======================================================================================
// visy 0.8.3 (85df63489; his bbport_stability.cpp section 19 d). FaceGenMan: a face job run on part data its owner has already released.
// BB_FACEGEN_LOCK=0 / BB_FACEGEN_GUARD=0: off. FaceGenMan's worker thread (+0x184ba80) holds
// the lock at FaceGenMan +0x120 while it runs every job of its list (+0x1856290 each; a job
// keeps bare pointers into its owner's part resource at job +0x10 / +0x18 / +0x20). The owner's
// removal of a job (+0x184b740, from a character's part teardown +0x1c95bd0) only TRIES that
// lock (+0x184b921: call +0x207ef80): while the worker runs, the job is put on a "remove later"
// list (+0xc8, emptied by +0x184a230 on a later frame) and stays in the worker's list, and the
// owner goes on to release the part resource. The worker then reaches the job and reads the
// released data: a host crashed at +0x18562dc (mov rsi, [r12+8], r12 = null from the cleared
// data at job +0x10) right after a lamp travel with two members arriving. The removal of the
// other job kind (+0x184b3d0) waits for its lock (+0x184b4e8: call +0x207ee90).
//   lock:  the try becomes the same wait (one call target), so a removed job is out of the
//          worker's list before its owner releases anything. The wait is the rest of the
//          worker's current batch.
//   guard: a job whose data pointer (job +0x10) or its vertex set (data +8) is null is skipped
//          (not dirty, idle, to the epilogue at +0x18575a1) and counted. With the lock on this
//          should never count; a count says the analysis above is incomplete.
// BB_FACEGEN_RACE_TEST=<ms> (test aid): each job first sleeps that long, which holds the
// worker's lock open for the race (with BB_FACEGEN_LOCK=0 the guard then counts skips).
// ======================================================================================
using namespace BbStability;
constexpr u64 kFaceJobLoad = 0x18562ba, kFaceJobNext = 0x18562c2, kFaceJobEnd = 0x18575a1;
constexpr u8 kFaceJobLoadBytes[] = {0x48, 0x8b, 0x43, 0x10, 0x4c, 0x8b, 0x60, 0x08}; // mov rax, [rbx+0x10]; mov r12, [rax+8]
constexpr u8 kFaceJobNextBytes[] = {0xc5, 0xf8, 0x28, 0x05};                         // vmovaps xmm0, [rip + ...]
constexpr u8 kFaceJobEndBytes[] = {0x48, 0x83, 0xc4, 0x58, 0x5b, 0x41, 0x5c};        // add rsp, 0x58; pop rbx; pop r12
constexpr u8 kFaceTrySetup[] = {0x4d, 0x8d, 0xbe, 0x20, 0x01, 0x00, 0x00, 0x4c, 0x89, 0xff}; // lea r15, [r14+0x120]; mov rdi, r15
constexpr u8 kFaceTryTest[] = {0x85, 0xc0, 0x0f, 0x85};                              // test eax, eax; jne (remove later)
std::atomic<u64> face_jobs_skipped{0};
u32 face_test_delay_ms = 0;

BB_SYSV void FaceJobSkipped(u64 job) {
    const u64 n = ++face_jobs_skipped;
    if (LogThis(n)) {
        std::printf("Stability: facegen: job 0x%llx skipped: its part data is released (%llu so far)\n", ull(job), ull(n));
        std::fflush(stdout);
    }
}

BB_SYSV void FaceJobTestDelay() {
    std::this_thread::sleep_for(std::chrono::milliseconds(face_test_delay_ms));
}

bool InstallFaceGenLock() {
    if (!MatchesBytes(kFaceGenTryCall - sizeof(kFaceTrySetup), kFaceTrySetup, sizeof(kFaceTrySetup)) ||
        !MatchesBytes(kFaceGenTryCall + 5, kFaceTryTest, sizeof(kFaceTryTest)) ||
        kFaceGenTryCall + 5 > image_size || FaceGenLockBytes(image + kFaceGenTryCall) != FaceGenLockState::Unpatched ||
        !CallsTo(0x184b4e8, kFaceGenLock)) {
        std::printf("Stability: facegen: guest +0x%llx is not the expected code; left alone\n", ull(kFaceGenTryCall));
        return false;
    }
    FaceGenLockCall(image + kFaceGenTryCall);
    std::printf("Stability: facegen: a face job's removal waits for the worker (lock installed)\n");
    return true;
}

bool InstallFaceGenGuard() {
    if (!MatchesBytes(kFaceJobLoad, kFaceJobLoadBytes, sizeof(kFaceJobLoadBytes)) ||
        !MatchesBytes(kFaceJobNext, kFaceJobNextBytes, sizeof(kFaceJobNextBytes)) ||
        !MatchesBytes(kFaceJobEnd, kFaceJobEndBytes, sizeof(kFaceJobEndBytes))) {
        std::printf("Stability: facegen: guest +0x%llx is not the expected code; left alone\n", ull(kFaceJobLoad));
        return false;
    }
    if (const char* t = std::getenv("BB_FACEGEN_RACE_TEST")) {
        const long ms = std::strtol(t, nullptr, 10);
        face_test_delay_ms = ms > 0 ? u32(ms > 1000 ? 1000 : ms) : 0;
    }
    const u64 base = reinterpret_cast<u64>(image);
    Emitter e = NewStub();
    // Here (after the job's first call) only rbx (the job) and the frame are live.
    if (face_test_delay_ms) {
        e.SaveVolatile();
        e.CallAbs(reinterpret_cast<const void*>(&FaceJobTestDelay));
        e.RestoreVolatile();
    }
    e.Bytes({0x48, 0x8b, 0x43, 0x10}); // mov rax, [rbx+0x10]
    e.Bytes({0x48, 0x85, 0xc0});       // test rax, rax
    e.Bytes({0x74, 0x0e});             // jz skip (over the next 14 bytes)
    e.Bytes({0x4c, 0x8b, 0x60, 0x08}); // mov r12, [rax+8]
    e.Bytes({0x4d, 0x85, 0xe4});       // test r12, r12
    e.Bytes({0x74, 0x05});             // jz skip (over the jmp)
    e.JmpTo(base + kFaceJobNext);
    // skip: r12 is restored by the epilogue.
    e.Bytes({0xc7, 0x43, 0x54, 0x00, 0x00, 0x00, 0x00}); // mov dword [rbx+0x54], 0 (idle, as constructed)
    e.Bytes({0xc6, 0x43, 0x58, 0x00});                   // mov byte [rbx+0x58], 0 (not dirty)
    e.SaveVolatile();
    e.Bytes({0x48, 0x89, 0xdf}); // mov rdi, rbx
    e.CallAbs(reinterpret_cast<const void*>(&FaceJobSkipped));
    e.RestoreVolatile();
    e.JmpTo(base + kFaceJobEnd);
    const u64 stub = PlaceStub(e);
    if (!stub) {
        std::printf("Stability: facegen: no stub space; left alone\n");
        return false;
    }
    if (!WriteBranch(kFaceJobLoad, 0xe9, stub, sizeof(kFaceJobLoadBytes) - 5)) {
        std::printf("Stability: facegen: the stub is out of reach; left alone\n");
        return false;
    }
    return true;
}

// ======================================================================================
// 7. Laurence cutscene hang (Supermedo / Jin-Gu "Laurence Cutscene Hang Fix"). A job function
// (+0x1067f60) takes a context slot from a pool (call +0x1056920 into [r14+0x120]) and gives it
// back (call +0x1056990) only when its two follow-up calls succeed. Each failed job leaks a
// slot; once the pool is empty the main thread and the Havok workers spin forever (the black
// screen at the start of the Laurence fight). The two failure jumps (+0x106800a jmp, +0x106803f
// jne, both to the function's exit at +0x1068092) now land on the release code at +0x1068078:
// the 29 bytes at +0x1068075 become `xor r15d,r15d` first (so the success path still returns 0
// and the failure paths keep r15d = 1), then mov rsi,[r14+0x120]; mov rdi,r12; call +0x1056990;
// and `and qword [r14+0x120],0` (same effect as the old mov-0, 8 bytes).
// All three sites are written or none. BB_LAURENCE_GUARD=0: off (original bytes).
// ======================================================================================
constexpr u64 kLaurJmp = 0x106800a, kLaurJne = 0x106803f, kLaurTail = 0x1068075;

bool InstallLaurenceGuard() {
    static const u8 tail_new[29] = {0x45, 0x31, 0xff, 0x49, 0x8b, 0xb6, 0x20, 0x01, 0x00, 0x00,
                                    0x4c, 0x89, 0xe7, 0xe8, 0x09, 0xe9, 0xfe, 0xff, 0x49, 0x83,
                                    0xa6, 0x20, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x1f, 0x00};
    const bool ok = Matches(kLaurJmp, {0xe9, 0x83, 0x00, 0x00, 0x00}) && Matches(kLaurJne, {0x75, 0x51}) &&
                    Matches(kLaurTail, {0x49, 0x8b, 0xb6, 0x20, 0x01, 0x00, 0x00, 0x4c, 0x89, 0xe7, 0xe8, 0x0c, 0xe9, 0xfe,
                                        0xff, 0x49, 0xc7, 0x86, 0x20, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x45, 0x31,
                                        0xff}) &&
                    CallsTo(kLaurTail + 10, 0x1056990);
    if (!ok) {
        std::printf("Stability: laurence: the job at guest +0x1067f60 is not the expected code; left alone\n");
        return false;
    }
    // jmp rel32 -> +0x1068078 and jne rel8 -> +0x1068078; then the new tail.
    image[kLaurJmp + 1] = 0x69;
    image[kLaurJmp + 2] = image[kLaurJmp + 3] = image[kLaurJmp + 4] = 0x00;
    image[kLaurJne + 1] = 0x37;
    std::memcpy(image + kLaurTail, tail_new, sizeof(tail_new));
    std::printf("Stability: laurence: a failed job gives its slot back (guard installed)\n");
    return true;
}

// ======================================================================================
// 8. Render commands built in frame memory that could not be allocated (visy 08eb45856 and 231a0965f, his sections 3
// and 3b; the host crash at +0x2199310 of the first co-op playtest, docs/party/playtest1_triage.md). A frame context's
// arena (+0xe45560(frameCtx + 0x78, size, 16)) returns NULL once the frame's linear allocator is used up; that one is
// 1 MiB here instead of the game's 256 KiB (start/patches.cpp, BB_RENDER_POOLS). BB_ARENA_GUARD=0: both guards off.
//  a. +0x21d5a80 (a render command's copy) takes 0x4d0 bytes and copies the command into them with no NULL check. After
//     the arena lock is released (+0x21d5b35, r13 = the allocation) a NULL skips the copy and the command's submission
//     (+0x21b4b00, a tail call) and returns (the epilogue at +0x21d5aca, which the function's early exit uses as well).
//  b. +0x2198fd0 (the frame flip / post-process command builder): +0x2199266 takes 0x20 bytes and checks them,
//     +0x21992fb takes 0x10 and writes through them at once (`mov [r12 + 8], r13` after the unlock). The guard replaces
//     the unlock's first two instructions (+0x2199303, 10 bytes): a NULL runs the unlock and skips the command's fill
//     and submission to +0x2199346, the code after it.
// The command is dropped for a frame, with a log line. BB_ARENA_FAIL_TEST=N (test aid, off by default): every N-th pass
// of guard b drops its command as if the arena had returned NULL.
// ======================================================================================
constexpr u64 kGuardSite = 0x21d5b35;
constexpr u64 kGuardNext = 0x21d5b3a;
constexpr u64 kGuardExit = 0x21d5aca;
std::atomic<u64> commands_dropped{0};

BB_SYSV void CommandDropped(u64 frame_ctx, u64 command, u64 site) {
    const u64 n = commands_dropped.fetch_add(1, std::memory_order_relaxed);
    if (n < 8 || (n & 1023) == 0) {
        std::printf("Stability: render command 0x%llx dropped (#%llu): frame context 0x%llx's arena returned NULL "
                    "(guest +0x%llx)\n",
                    ull(command), ull(n + 1), ull(frame_ctx), ull(site));
        std::fflush(stdout);
    }
}

bool InstallArenaGuard() {
    // call 0xe45560; mov r13, rax; (unlock) mov rax, [r14 + 0xc8]; mov rdi, r12; call [rax + 0x28];
    // mov edx, 0x398; mov rdi, r13; mov rsi, rbx; call memcpy - and the epilogue.
    if (!Matches(0x21d5b20, {0xe8, 0x3b, 0xfa, 0xc6, 0xfe, 0x49, 0x89, 0xc5, 0x49, 0x8b, 0x86, 0xc8, 0x00, 0x00, 0x00,
                             0x4c, 0x89, 0xe7, 0xff, 0x50, 0x28, 0xba, 0x98, 0x03, 0x00, 0x00, 0x4c, 0x89, 0xef, 0x48,
                             0x89, 0xde, 0xe8, 0x33, 0x8a, 0x9e, 0x00}) ||
        !Matches(kGuardExit, {0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3}) ||
        !Matches(0x21d5a80, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50})) {
        std::printf("Stability: arena guard: guest +0x%llx is not the expected code; left alone\n", ull(kGuardSite));
        return false;
    }
    Emitter e = NewStub();
    e.Bytes({0x4d, 0x85, 0xed});                   // test r13, r13
    e.Bytes({0x74, 0x0a});                         // jz .null
    e.Bytes({0xba, 0x98, 0x03, 0x00, 0x00});       // mov edx, 0x398
    e.JmpTo(reinterpret_cast<u64>(image) + kGuardNext);
    // .null: the stack is as after the prologue (push rbp .. push rax); the epilogue returns.
    e.SkipRedZone();
    e.SaveVolatile();
    e.Bytes({0x4c, 0x89, 0xf7}); // mov rdi, r14 (the frame context)
    e.Bytes({0x48, 0x89, 0xde}); // mov rsi, rbx (the command)
    e.Bytes({0xba});             // mov edx, the call site
    e.U32(0x21d5b20);
    e.CallAbs(reinterpret_cast<const void*>(&CommandDropped));
    e.RestoreVolatile();
    e.BackRedZone();
    e.JmpTo(reinterpret_cast<u64>(image) + kGuardExit);
    return WriteBranch(kGuardSite, 0xe9, PlaceStub(e), 0);
}

constexpr u64 kGuard2Site = 0x2199303;
constexpr u64 kGuard2Call = 0x219930d; // call [rax + 0x28], the unlock
constexpr u64 kGuard2Skip = 0x2199346; // mov byte [r15 + 0x3ab], 0: after the submission
std::atomic<u64> fail_test_passes{0};
u64 fail_test_every = 0;
volatile u8 fail_test_now = 0;

BB_SYSV void ArenaFailTest() {
    const u64 n = fail_test_passes.fetch_add(1, std::memory_order_relaxed);
    fail_test_now = BbStability::FailTestHit(n, fail_test_every) ? 1 : 0;
}

bool InstallArenaGuard2() {
    // lea rdi, [rbx + 0x78]; mov esi, 0x10; mov edx, 0x10; call 0xe45560; mov r12, rax;
    // mov rax, [rbx + 0xc8]; mov rdi, r14; call [rax + 0x28]; mov [r12 + 8], r13 ... mov rdx, r12;
    // call 0x21b4b00; mov byte [r15 + 0x3ab], 0.
    if (!Matches(0x21992ed, {0x48, 0x8d, 0x7b, 0x78, 0xbe, 0x10, 0x00, 0x00, 0x00, 0xba, 0x10, 0x00, 0x00, 0x00}) ||
        !CallsTo(0x21992fb, 0xe45560) ||
        !Matches(0x2199300, {0x49, 0x89, 0xc4, 0x48, 0x8b, 0x83, 0xc8, 0x00, 0x00, 0x00, 0x4c, 0x89, 0xf7, 0xff, 0x50,
                             0x28, 0x4d, 0x89, 0x6c, 0x24, 0x08}) ||
        !Matches(0x219933e, {0x4c, 0x89, 0xe2}) || !CallsTo(0x2199341, 0x21b4b00) ||
        !Matches(kGuard2Skip, {0x41, 0xc6, 0x87, 0xab, 0x03, 0x00, 0x00, 0x00})) {
        std::printf("Stability: arena guard: guest +0x%llx is not the expected code; left alone\n", ull(kGuard2Site));
        return false;
    }
    if (const char* e = std::getenv("BB_ARENA_FAIL_TEST")) {
        fail_test_every = std::strtoull(e, nullptr, 10);
    }
    Emitter e = NewStub();
    std::size_t jz_null = 0, jnz_null = 0;
    if (fail_test_every) {
        e.SkipRedZone();
        e.SaveVolatile();
        e.CallAbs(reinterpret_cast<const void*>(&ArenaFailTest));
        e.RestoreVolatile();
        e.BackRedZone();
        e.Bytes({0x49, 0xbb}); // movabs r11, &fail_test_now (r11 is dead here: between two calls)
        e.U64(reinterpret_cast<u64>(&fail_test_now));
        e.Bytes({0x41, 0x80, 0x3b, 0x00}); // cmp byte [r11], 0
        e.Bytes({0x75, 0x00});             // jnz .null
        jnz_null = e.size - 1;
    }
    e.Bytes({0x4d, 0x85, 0xe4}); // test r12, r12
    e.Bytes({0x74, 0x00});       // jz .null
    jz_null = e.size - 1;
    e.Bytes({0x48, 0x8b, 0x83, 0xc8, 0x00, 0x00, 0x00}); // mov rax, [rbx + 0xc8]
    e.Bytes({0x4c, 0x89, 0xf7});                         // mov rdi, r14
    e.JmpTo(reinterpret_cast<u64>(image) + kGuard2Call);
    // .null: unlock, log, skip the fill and the submission. The stack is the function's, as at the call.
    const std::size_t null_at = e.size;
    e.code[jz_null] = u8(null_at - (jz_null + 1));
    if (jnz_null) {
        e.code[jnz_null] = u8(null_at - (jnz_null + 1));
    }
    e.Bytes({0x48, 0x8b, 0x83, 0xc8, 0x00, 0x00, 0x00}); // mov rax, [rbx + 0xc8]
    e.Bytes({0x4c, 0x89, 0xf7});                         // mov rdi, r14
    e.Bytes({0xff, 0x50, 0x28});                         // call [rax + 0x28]
    e.SkipRedZone();
    e.SaveVolatile();
    e.Bytes({0x48, 0x89, 0xdf}); // mov rdi, rbx (the frame context)
    e.Bytes({0x31, 0xf6});       // xor esi, esi (no command: it got no memory; r12 is the saved stack here)
    e.Bytes({0xba});             // mov edx, the call site
    e.U32(0x21992fb);
    e.CallAbs(reinterpret_cast<const void*>(&CommandDropped));
    e.RestoreVolatile();
    e.BackRedZone();
    e.JmpTo(reinterpret_cast<u64>(image) + kGuard2Skip);
    return WriteBranch(kGuard2Site, 0xe9, PlaceStub(e), 10 - 5);
}

} // namespace

bool MovieLockOn() { return sf_lock_on; }

int MovieLock(std::uint64_t movie) {
    const int none = int(BbScaleform::LockResult::kNoMutex);
    BbScaleform::WrapperEntry* e = sf_lock_on && movie ? BbScaleform::TableFind(sf_table, movie) : nullptr;
    const u64 w = e ? e->wrapper.load(std::memory_order_acquire) : 0;
    if (!w || !Mapped(w + kWrapperMovie, 8) || Rd64(w + kWrapperMovie) != movie) {
        return none;
    }
    void** slot = reinterpret_cast<void**>(w + kWrapperMutex);
    const int rc = runtime_guest_mutex_acquire(slot, 0, nullptr);
    if (BbScaleform::MustRelease(rc)) {
        runtime_guest_mutex_release(slot);
    }
    return rc;
}

void PatchImage(unsigned char* guest_image, std::uint64_t size) {
    image = guest_image;
    image_size = size;
    stub_page = MapNear(StubPageSize);
    std::string active;
    auto note = [&](const std::string& s) { active += active.empty() ? s : ", " + s; };
    sf_lock_on = On("BB_SF_MOVIE_LOCK") && stub_page && InstallHudLock();
    note(std::string("sf-movie-lock ") + (sf_lock_on ? "on" : "off"));
    sf_first_on = sf_lock_on && On("BB_SF_HUD_FIRST_LOCK");
    note(std::string("sf-hud-first-lock ") + (sf_first_on ? "on" : "off"));
    sf_guard_on = On("BB_SF_TEXT_GUARD") && stub_page && InstallTextGuard();
    note(std::string("sf-text-guard ") + (sf_guard_on ? "on" : "off"));
    const bool fmod_ring = On("BB_FMOD_RING_GUARD") && stub_page && InstallFmodGuard();
    note(std::string("fmod-ring-guard ") + (fmod_ring ? "on" : "off"));
    movie_wait_on = On("BB_MOVIE_DRAW_WAIT") && stub_page && InstallMovieWait();
    note(std::string("movie-wait ") + (movie_wait_on ? "on" : "off"));
    const bool mesh_guard = On("BB_SF_MESH_GUARD") && stub_page && InstallMeshGuard();
    const bool batch_guard = On("BB_SF_MESH_GUARD") && stub_page && InstallBatchFillGuard();
    note(std::string("sf-mesh-guard ") + (mesh_guard && batch_guard ? "on" : mesh_guard || batch_guard ? "partly on" : "off"));
    const bool npc_talk = On("BB_NPC_TALK_GUARD") && InstallNpcTalkGuard();
    note(std::string("npc-talk-guard ") + (npc_talk ? "on" : "off"));
    const bool event_data = On("BB_EVENT_DATA_GUARD") && stub_page && InstallEventDataGuard();
    note(std::string("event-data-guard ") + (event_data ? "on" : "off"));
    const bool face_lock = On("BB_FACEGEN_LOCK") && InstallFaceGenLock();
    const bool face_guard = On("BB_FACEGEN_GUARD") && stub_page && InstallFaceGenGuard();
    note(std::string("facegen-lock ") + (face_lock ? "on" : "off"));
    note(std::string("facegen-guard ") + (face_guard ? "on" : "off") +
         (face_guard && face_test_delay_ms ? " (race test " + std::to_string(face_test_delay_ms) + " ms)" : ""));
    const bool laurence_on = On("BB_LAURENCE_GUARD") && InstallLaurenceGuard();
    note(std::string("laurence-guard ") + (laurence_on ? "on" : "off"));
    const bool arena_copy = On("BB_ARENA_GUARD") && stub_page && InstallArenaGuard();
    const bool arena_flip = On("BB_ARENA_GUARD") && stub_page && InstallArenaGuard2();
    note(std::string("arena-guard ") + (arena_copy && arena_flip ? "on" : arena_copy || arena_flip ? "partly on" : "off") +
         (arena_flip && fail_test_every ? " (fail test 1/" + std::to_string(fail_test_every) + ")" : ""));
    if (sf_lock_on || sf_guard_on || fmod_ring || movie_wait_on || mesh_guard || batch_guard) {
        std::atexit([] {
            SfReport();
            FmodReport();
            MovieReport();
            MeshReport();
        });
    }
    if (stub_page) {
#ifdef _WIN32
        DWORD unused = 0;
        VirtualProtect(stub_page, StubPageSize, PAGE_EXECUTE_READ, &unused);
        FlushInstructionCache(GetCurrentProcess(), stub_page, StubPageSize);
#else
        mprotect(stub_page, StubPageSize, PROT_READ | PROT_EXEC);
#endif
    }
    std::printf("Crash guards: %s\n", active.c_str());
    std::fflush(stdout);
}

} // namespace BbCrashGuards
