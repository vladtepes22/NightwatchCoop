// SPDX-License-Identifier: GPL-3.0-or-later
// A remote hunter is driven by a NetworkManipulator, an enemy whose AI runs on another PC by a NetAIManipulator
// (docs/party/npc_peer.md 3.1). Both updates (vtable +0x48: 0x15247f0, 0x15229c0; xmm0 the update's step) keep the
// way to the last packet's position over the time between packets, a velocity in m/s (+0x100, +0xe0), and hand
// velocity x step (0x1525499, 0x15233b7), at most what is left to the target, to vtable +0x130 (0x15258f0, 0x1523980).
// That one takes the horizontal length x 30 as the speed: 0.01 / 2 / 6 pick still, walk, run, sprint for a hunter (kept
// at +0x140 with 0.2 s hysteresis), 2.5 the half or full stick for an enemy.
// The update's step follows the frame rate, so x 30 is right at 30 FPS only. Measured at 105 FPS: a hunter running at
// 3.3 m/s counted as 0.95 and was held at walk on every frame. BB Vulkan (lapothecary, f6407c147, bbport_frame_rate.cpp)
// makes the two rates 1 / the frame's time. An enemy's update can cover several frames, so ours takes the update's own
// step (Rate): the two multiplies jump to code that reads it from the calling update's frame. A snap onto the target
// (too far, or 2 s without a packet) moves the whole way at once and keeps x 30.
// It changes only how this PC animates them: nothing is sent, and each PC uses its own steps.
//
// BB_REMOTE_SPEED_LOG=1 (off by default, only reads): once a second and per character the step, the movement and the
// classes by x 30 and by the update's own step. BB_REMOTE_SPEED_LOG=2: also a line per update with the character's place
// before it (a track: is the way even?).
#include "remote_speed.h"
#include "remote_speed_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "bbport_env.h"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

extern "C" void* runtime_low_map(std::size_t size, int prot); // src/runtime_memory.c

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
constexpr std::size_t kGlobalStep = 0x535a908;
constexpr unsigned kSavedRsi = 4, kSavedRdi = 5;  // engine_hooks.cpp pushes rdi rsi rdx rcx r8 r9: saved[0] is r9

// The two multiplies, and the return addresses of the calls that hand over velocity x step (the enemy's second one: what
// is left to the target, when that is shorter).
constexpr std::size_t kHunterRate = 0x1525982, kEnemyRate = 0x1523a12;
constexpr std::size_t kHunterStepped = 0x15254b7, kEnemyStepped = 0x15233d5, kEnemyRest = 0x152339f;
std::uint64_t g_hunter_stepped, g_enemy_stepped, g_enemy_rest, g_hunter_back, g_enemy_back;
const float kThirty = kGameRate, kLong = kGameStep, kLeast = kLeastStep;

/// Instead of vmulss xmm3, xmm3, [30.0] in the hunter's +0x130, which has no frame of its own: [rsp] is the return
/// address and rbp the caller's. rax and xmm4 are written before they are read again. Rate() in assembly.
__attribute__((naked, used)) void HunterRate() {
    asm("movq %c0(%%rip), %%rax\n\tcmpq %%rax, (%%rsp)\n\tjne 1f\n\t"
        "vmovss -0x120(%%rbp), %%xmm4\n\tvucomiss %c1(%%rip), %%xmm4\n\tjae 1f\n\t"
        "vmaxss %c2(%%rip), %%xmm4, %%xmm4\n\tvdivss %%xmm4, %%xmm3, %%xmm3\n\tjmpq *%c4(%%rip)\n"
        "1:\tvmulss %c3(%%rip), %%xmm3, %%xmm3\n\tjmpq *%c4(%%rip)" : :
        "i"(&g_hunter_stepped), "i"(&kLong), "i"(&kLeast), "i"(&kThirty), "i"(&g_hunter_back));
}
/// The same for the enemy's (xmm0; rax and xmm1 are free there).
__attribute__((naked, used)) void EnemyRate() {
    asm("movq (%%rsp), %%rax\n\tcmpq %c0(%%rip), %%rax\n\tje 2f\n\tcmpq %c5(%%rip), %%rax\n\tjne 1f\n"
        "2:\tvmovss -0xb0(%%rbp), %%xmm1\n\tvucomiss %c1(%%rip), %%xmm1\n\tjae 1f\n\t"
        "vmaxss %c2(%%rip), %%xmm1, %%xmm1\n\tvdivss %%xmm1, %%xmm0, %%xmm0\n\tjmpq *%c4(%%rip)\n"
        "1:\tvmulss %c3(%%rip), %%xmm0, %%xmm0\n\tjmpq *%c4(%%rip)" : :
        "i"(&g_enemy_stepped), "i"(&kLong), "i"(&kLeast), "i"(&kThirty), "i"(&g_enemy_back), "i"(&g_enemy_rest));
}

struct Slot {
    std::uint64_t chr = 0;  ///< the manipulator
    float dt = 0;           ///< its running update's step
    Window window;
};
std::mutex g_lock;
std::array<Slot, 512> g_slots;  // Cathedral Ward alone has over 64: they took each other's place before a second was full
std::uint64_t g_global_dt = 0;
bool g_track = false;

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

/// The physics position: manipulator +0x88 the character, +0x3b0 -> +0x68 -> +0x1e0 (0x15254ba reads the same object).
void Track(bool hunter, std::uint64_t chr, float dt, float move, int held) {
    const auto next = [](std::uint64_t at) {
        std::uint64_t to = 0;
        return at && host_read_safe(reinterpret_cast<const void*>(at), &to, sizeof to) ? to : 0;
    };
    const std::uint64_t ins = next(chr + 0x88), parts = ins ? next(ins + 0x3b0) : 0, body = parts ? next(parts + 0x68) : 0;
    float at[3];
    if (!body || !host_read_safe(reinterpret_cast<const void*>(body + 0x1e0), at, sizeof at)) return;
    using Clock = std::chrono::steady_clock;
    static const auto start = Clock::now();
    host_log("Remote track: %s %llx %.4f %.5f %.4f %.4f %.4f %.5f %d", hunter ? "hunter" : "enemy",
             static_cast<unsigned long long>(chr), std::chrono::duration<double>(Clock::now() - start).count(), dt, at[0],
             at[1], at[2], move, held);
}

void Moved(bool hunter, const std::uint64_t* saved) {
    const std::uint64_t chr = saved[kSavedRdi];
    float v[3];
    std::memcpy(v, reinterpret_cast<const void*>(saved[kSavedRsi]), sizeof v);
    int held = 0;
    if (hunter) held = *reinterpret_cast<const std::uint8_t*>(chr + 0x140);
    else {  // the stick the enemy's last update gave (+0x60): 0.5 walk, 1.0 run
        float stick[3];
        std::memcpy(stick, reinterpret_cast<const void*>(chr + 0x60), sizeof stick);
        const float tilt = std::sqrt(stick[0] * stick[0] + stick[2] * stick[2]);
        held = tilt > 0.75f ? Run : tilt > 0.01f ? Walk : Still;
    }
    Window w;
    {
        std::scoped_lock lock(g_lock);
        Slot& s = Find(chr);
        const float move = std::sqrt(v[0] * v[0] + v[2] * v[2]);
        s.window.Add(hunter, move, s.dt, held);
        if (g_track && (hunter || move > 0.0f)) Track(hunter, chr, s.dt, move, held);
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

bool InstallRate(std::uint8_t* image, std::size_t size, bool stepped) {
    if (!stepped) return false; // the game's own 30 FPS: x 30 is right
    if (bbenv::EnvOffWord("BB_FRAMERATE_REMOTE")) {
        host_log("Remote speed: other hunters and guests' enemies by the game's x 30 (BB_FRAMERATE_REMOTE=0)");
        return false;
    }
    if (!image || size < kGlobalStep + 4) return false;
    struct Check { std::size_t at; std::initializer_list<std::uint8_t> code; };
    const Check checks[] = {
        {kHunterRate, {0xc5, 0xe2, 0x59, 0x1d, 0xee, 0x0a, 0x40, 0x03}},  // vmulss xmm3, xmm3, [0x4926478]
        {kEnemyRate, {0xc5, 0xfa, 0x59, 0x05, 0x26, 0x2a, 0x40, 0x03}},   // vmulss xmm0, xmm0, [0x4926440]
        {0x4926478, {0x00, 0x00, 0xf0, 0x41}}, {0x4926440, {0x00, 0x00, 0xf0, 0x41}},  // 30.0
        {0x1524807, {0xc5, 0xf8, 0x29, 0x85, 0xe0, 0xfe, 0xff, 0xff}},    // vmovaps [rbp - 0x120], xmm0: the step
        {0x15229d7, {0xc5, 0xf8, 0x29, 0x85, 0x50, 0xff, 0xff, 0xff}},    // vmovaps [rbp - 0xb0], xmm0
        {kHunterStepped - 2, {0xff, 0xd0}}, {kEnemyStepped - 2, {0xff, 0xd0}},  // call rax
        {kEnemyRest - 6, {0xff, 0x90, 0x30, 0x01, 0x00, 0x00}},           // call [rax + 0x130]
    };
    for (const Check& c : checks)
        if (std::memcmp(image + c.at, c.code.begin(), c.code.size()) != 0) {
            host_log("Remote speed: the manipulators' code differs from 1.09 at 0x%zx: the game's x 30 stays", c.at);
            return false;
        }
    const std::uint64_t base = reinterpret_cast<std::uint64_t>(image);
    g_hunter_stepped = base + kHunterStepped;
    g_enemy_stepped = base + kEnemyStepped;
    g_enemy_rest = base + kEnemyRest;
    g_hunter_back = base + kHunterRate + 8;
    g_enemy_back = base + kEnemyRate + 8;
    // jmp [rip + 0]; address, twice, on a page in reach of the game's code
    auto* page = static_cast<std::uint8_t*>(runtime_low_map(4096, 3));
    std::uint8_t jumps[2][8];
    for (int i = 0; page && i < 2; ++i) {
        std::uint8_t thunk[14] = {0xff, 0x25};
        const std::uint64_t to = reinterpret_cast<std::uint64_t>(i ? &EnemyRate : &HunterRate);
        std::memcpy(thunk + 6, &to, 8);
        std::memcpy(page + 16 * i, thunk, sizeof thunk);
        const std::int64_t rel = std::int64_t(reinterpret_cast<std::uint64_t>(page + 16 * i)) -
                                 std::int64_t((i ? g_enemy_back : g_hunter_back) - 3);
        if (rel != std::int32_t(rel)) page = nullptr;
        const std::int32_t rel32 = std::int32_t(rel);
        std::memset(jumps[i], 0xcc, 8);
        jumps[i][0] = 0xe9;
        std::memcpy(jumps[i] + 1, &rel32, 4);
    }
#ifdef _WIN32
    DWORD unused = 0;
    if (page && !VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &unused)) page = nullptr;
#endif
    if (!page) {
        host_log("Remote speed: no memory next to the game's code: the game's x 30 stays");
        return false;
    }
    const bool hunters = WriteCode(image + kHunterRate, jumps[0], 8), enemies = WriteCode(image + kEnemyRate, jumps[1], 8);
    host_log("Remote speed: judged by each update's own step: other hunters %s, guests' enemies %s (BB_FRAMERATE_REMOTE=0 off)",
             hunters ? "on" : "NOT (code not writable)", enemies ? "on" : "NOT (code not writable)");
    return hunters && enemies;
}

bool Install(std::uint8_t* image, std::size_t size) {
    if (!bbenv::EnvOn("BB_REMOTE_SPEED_LOG", false)) return false;
    if (!image || size < kGlobalStep + 4) return false;
    g_track = std::strcmp(std::getenv("BB_REMOTE_SPEED_LOG"), "2") == 0;
    g_global_dt = reinterpret_cast<std::uint64_t>(image + kGlobalStep);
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
