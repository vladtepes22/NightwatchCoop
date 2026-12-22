// SPDX-License-Identifier: GPL-3.0-or-later
// Diagnostic, off unless BB_REMOTE_SPEED_LOG=1 (remote_speed.h). It only reads.
//
// A remote hunter is driven by a NetworkManipulator, an enemy whose AI runs on another PC by a NetAIManipulator
// (docs/party/npc_peer.md 3.1). Both updates (vtable +0x48: 0x15247f0, 0x15229c0; xmm0 the update's step) keep the
// way to the last packet's position over the time between packets, a velocity in m/s (+0x100, +0xe0), and hand
// velocity x step (0x1525499, 0x15233b7), at most what is left to the target, to vtable +0x130 (0x15258f0, 0x1523980).
// That one takes the horizontal length x 30 as the speed: 0.01 / 2 / 6 pick still, walk, run, sprint for a hunter (kept
// at +0x140 with 0.2 s hysteresis), 2.5 the half or full stick for an enemy.
// Once a second and per character: the step, the movement and the classes by x 30 and by the update's own step.
#include "remote_speed.h"
#include "remote_speed_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "bbport_env.h"
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace BbEngine::RemoteSpeed {
namespace {
#define GUEST_ABI __attribute__((sysv_abi))

// push rbp; mov rbp, rsp; push r15, r14, r13, r12, rbx; sub rsp, 0x148 / 0xd8
constexpr std::uint8_t kHunterUpdateCode[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                              0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x48, 0x01, 0x00, 0x00};
constexpr std::uint8_t kEnemyUpdateCode[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                             0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xd8, 0x00, 0x00, 0x00};
// vmovaps xmm0, [rsi]; vmovaps [rdi + 0x70], xmm0; vmovaps xmm0, [rsi]; vmovhlps xmm1, xmm0, xmm0
constexpr std::uint8_t kMoveCode[] = {0xc5, 0xf8, 0x28, 0x06, 0xc5, 0xf8, 0x29, 0x47, 0x70,
                                      0xc5, 0xf8, 0x28, 0x06, 0xc5, 0xf8, 0x12, 0xc8};
constexpr unsigned kSavedRsi = 4, kSavedRdi = 5;  // engine_hooks.cpp pushes rdi rsi rdx rcx r8 r9: saved[0] is r9

struct Slot {
    std::uint64_t chr = 0;  ///< the manipulator
    float dt = 0;           ///< its running update's step
    Window window;
};
std::mutex g_lock;
std::array<Slot, 64> g_slots;
std::uint64_t g_global_dt = 0;

/// The manipulator's slot; a full table reuses the one its address falls on.
Slot& Find(std::uint64_t chr) {
    for (Slot& s : g_slots)
        if (s.chr == chr) return s;
    Slot* free = &g_slots[(chr >> 4) % g_slots.size()];
    for (Slot& s : g_slots)
        if (!s.chr) { free = &s; break; }
    *free = {};
    free->chr = chr;
    return *free;
}

GUEST_ABI std::int64_t OnUpdate(std::uint64_t, const std::uint64_t* saved) {
    float dt = 0;
    std::memcpy(&dt, SavedXmm(saved, 0), sizeof dt);
    std::scoped_lock lock(g_lock);
    Find(saved[kSavedRdi]).dt = dt;
    return 0;
}

void Moved(bool hunter, const std::uint64_t* saved) {
    const std::uint64_t chr = saved[kSavedRdi];
    float v[3];
    std::memcpy(v, reinterpret_cast<const void*>(saved[kSavedRsi]), sizeof v);
    const int held = hunter ? *reinterpret_cast<const std::uint8_t*>(chr + 0x140) : -1;
    Window w;
    {
        std::scoped_lock lock(g_lock);
        Slot& s = Find(chr);
        s.window.Add(hunter, std::sqrt(v[0] * v[0] + v[2] * v[2]), s.dt, held);
        if (s.window.seconds < 1.0) return;
        w = s.window;
        s.window = {};
    }
    if (w.moved <= 0.0 && !hunter) return;  // enemies standing still would fill the log
    float global = 0;
    std::memcpy(&global, reinterpret_cast<const void*>(g_global_dt), sizeof global);
    host_log("Remote speed: %s %llx: %d frames, step %.5f s (the game's %.5f), %.4f m a frame = %.2f m/s, x30 says "
             "%.2f; still/walk/run/sprint by x30 %d/%d/%d/%d, by the step %d/%d/%d/%d, held %d/%d/%d/%d",
             hunter ? "hunter" : "enemy", static_cast<unsigned long long>(chr), w.frames, w.seconds / w.frames,
             double(global), w.moved / w.frames, w.moved / w.seconds, w.moved / w.frames * kGameRate, w.game[0],
             w.game[1], w.game[2], w.game[3], w.real[0], w.real[1], w.real[2], w.real[3], w.held[0], w.held[1],
             w.held[2], w.held[3]);
}
GUEST_ABI std::int64_t OnHunterMove(std::uint64_t, const std::uint64_t* saved) { Moved(true, saved); return 0; }
GUEST_ABI std::int64_t OnEnemyMove(std::uint64_t, const std::uint64_t* saved) { Moved(false, saved); return 0; }
}

bool Install(std::uint8_t* image, std::size_t size) {
    if (!bbenv::EnvOn("BB_REMOTE_SPEED_LOG", false)) return false;
    constexpr std::size_t kGlobalDt = 0x535a908;
    if (!image || size < kGlobalDt + 4) return false;
    g_global_dt = reinterpret_cast<std::uint64_t>(image + kGlobalDt);
    std::array<Hook, 4> hooks;
    if (!Prepare(hooks[0], image, size, 0x15247f0, kHunterUpdateCode, OnUpdate) ||
        !Prepare(hooks[1], image, size, 0x15229c0, kEnemyUpdateCode, OnUpdate) ||
        !Prepare(hooks[2], image, size, 0x15258f0, kMoveCode, OnHunterMove) ||
        !Prepare(hooks[3], image, size, 0x1523980, kMoveCode, OnEnemyMove)) {
        for (Hook& h : hooks) Discard(h);
        host_log("Remote speed: the manipulators' code differs from 1.09: no log");
        return false;
    }
    Commit(hooks);
    host_log("Remote speed: a line a second for each remote hunter and moving enemy (BB_REMOTE_SPEED_LOG)");
    return true;
}
}
