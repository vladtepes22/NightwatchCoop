// SPDX-License-Identifier: GPL-2.0-or-later
// Live FPS clock (live_clock.h). Ported from visy's bbport_frame_rate.cpp (0.7.8: 18907808, 13a35bbb),
// itself Mrsuss60/bloodborne_pc_windows_port a7cbfae6, 83a168ee (GPL-2.0-or-later); the detours and
// the stub emitter are deadinside's (Supermedo/bloodborne_pc 72e5c8ce, GPL-2.0-or-later).
//
// The "60 FPS++ (Deltatime)" patch (patches/Bloodborne.xml; chosen by the start, start/patches.cpp)
// leaves the main loop's step block at 0x2018e3d in a known form and makes the cloth, animation and
// platform code read the pacer's measured frame time ([pacer + 0x264]) and a global step (image +
// 0x535a908). LiveClockTick replaces that block: it sets the pacer's frame time target and the measured
// time from the target rate (LiveClockStep) and returns the step. The pacer's mode is held at one
// vblank with the live target (HookPacerMode / HookPacerLate), and its four frame time constants are
// lowered to 1/240 s so 90 / 120 / uncapped can exceed 60. The native frame rate (frame_rate.cpp)
// stands aside while this runs; the party code reads Steps / GameSeconds / LastDt from it as before.
#include "live_clock.h"
#include "live_clock_rules.h"
#include "remo_preroll.h"
#include "bbport_env.h"
#include "bbport_live_refresh_logic.h"
#include "party/game_state.h"
#include "loading.h"
#include "loading_rules.h"
#include "engine_hooks.h"
#include "bbport_settings.h"
#include "../sdl_window.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

extern "C" void* runtime_low_map(size_t size, int prot); // src/runtime_memory.c

namespace BbEngine {
void host_log(const char* format, ...);
}

namespace BbEngine::LiveClock {
namespace {
using u8 = std::uint8_t;
using u64 = std::uint64_t;

/// A stub's bytes, built in place (deadinside's emitter, visy's bbport_guest_code.h).
struct Emitter {
    std::array<u8, 512> code{};
    std::size_t size = 0;
    bool overflow = false;
    void Bytes(std::initializer_list<u8> bytes) {
        for (const u8 b : bytes) {
            if (size < code.size()) code[size] = b;
            ++size;
        }
        overflow = overflow || size > code.size();
    }
    void U32(std::uint32_t v) {
        u8 b[4];
        std::memcpy(b, &v, 4);
        Bytes({b[0], b[1], b[2], b[3]});
    }
    void U64(u64 v) {
        U32(std::uint32_t(v));
        U32(std::uint32_t(v >> 32));
    }
    /// rax rcx rdx rsi rdi r8-r11 kept, r12 holds the unaligned stack pointer, the stack aligned.
    void SaveVolatile() {
        Bytes({0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});
        Bytes({0x41, 0x54});             // push r12
        Bytes({0x49, 0x89, 0xe4});       // mov r12, rsp
        Bytes({0x48, 0x83, 0xe4, 0xf0}); // and rsp, -16
    }
    void RestoreVolatile() {
        Bytes({0x4c, 0x89, 0xe4}); // mov rsp, r12
        Bytes({0x41, 0x5c});       // pop r12
        Bytes({0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5f, 0x5e, 0x5a, 0x59, 0x58});
    }
    /// xmm0..15 below the aligned stack (a sysv function may change any of them).
    void SaveXmm() {
        Bytes({0x48, 0x81, 0xec});
        U32(256);
        for (u8 i = 0; i < 16; ++i) {
            Bytes({0xf3});
            if (i >= 8) Bytes({0x44});
            Bytes({0x0f, 0x7f, u8(0x84 | (i & 7) << 3), 0x24});
            U32(16u * i);
        }
    }
    void RestoreXmm() {
        for (u8 i = 0; i < 16; ++i) {
            Bytes({0xf3});
            if (i >= 8) Bytes({0x44});
            Bytes({0x0f, 0x6f, u8(0x84 | (i & 7) << 3), 0x24});
            U32(16u * i);
        }
        Bytes({0x48, 0x81, 0xc4});
        U32(256);
    }
    void CallAbs(const void* fn) {
        Bytes({0x48, 0xb8});
        U64(reinterpret_cast<u64>(fn));
        Bytes({0xff, 0xd0});
    }
    void JmpAbs(u64 target) {
        Bytes({0xff, 0x25, 0x00, 0x00, 0x00, 0x00});
        U64(target);
    }
};

/// The block at 0x2018e3d as the Deltatime patch leaves it (46 bytes up to 0x2018e6b): movss xmm0,
/// [rbx+0x264]; maxss xmm0,[rbx+0x18]; minss xmm0,[1/30]; movss [rbp-0x38],xmm0; movss [0x535a908],xmm0;
/// lea rax; 5 nops. Anything else (another eboot, another patch of the same code): not installed.
constexpr u8 kBlock[46] = {0xf3, 0x0f, 0x10, 0x83, 0x64, 0x02, 0x00, 0x00, 0xf3, 0x0f, 0x5f, 0x43, 0x18, 0xf3, 0x0f, 0x5d,
                           0x05, 0x12, 0xd5, 0x90, 0x02, 0xf3, 0x0f, 0x11, 0x45, 0xc8, 0xf3, 0x0f, 0x11, 0x05, 0xa9, 0x1a,
                           0x34, 0x03, 0x48, 0x8d, 0x05, 0xaa, 0x76, 0x52, 0x03, 0x90, 0x90, 0x90, 0x90, 0x90};
constexpr u8 kResume[5] = {0x48, 0x8d, 0x75, 0xc0, 0xe8}; // 0x2018e6b: lea rsi,[rbp-0x40]; call
constexpr u64 kBlockSite = 0x2018e3d, kResumeSite = 0x2018e6b, kGlobalDt = 0x535a908;
constexpr std::size_t kStubPage = 4096;

u64 g_base = 0, g_size = 0;
u8* g_stubs = nullptr;
std::size_t g_stub_used = 0;
alignas(16) float g_shortest = 1.0f / LiveCeiling; ///< the pacer's frame time target (HookPacerMode reads it)
LiveClockState g_state;
u8 g_preroll = 0; ///< the pacer's +0x273 before it clears it (HookPacerMode): the coming tick is a cutscene's hidden one
std::atomic<bool> g_active{false};
std::atomic<int> g_logged_target{-1};
std::atomic<u64> g_steps{0};
std::atomic<double> g_game_seconds{0.0};
std::atomic<float> g_last_dt{0.0f};
/// Nightwatch (diagnostics, judder report 24 Nov): steps whose time is more than a tenth off the target (target set).
std::atomic<u64> g_off_target{0};
float g_banked30 = 0.0f, g_banked30x = 0.0f;  // game time not yet closed into a whole 1/30 s (the step thread's)
std::atomic<bool> g_whole30{true}, g_whole30x{true};
// The steep-ground slide's gain and decay (0x5128370, 0x5128374; SlopeGain / SlopeDecay): null while off.
constexpr u64 kSlopeGain = 0x5128370, kSlopeDecay = 0x5128374;
std::uint32_t* g_slope = nullptr;
float g_slope_game[2] = {1.0f, 0.65f};
bool g_slope_ticked = true;
// The attack hitbox velocity's two groups of four lanes (0x4902F10, 0x4902F70; PerSecond), read by the vmulps at
// 0x1860CC3 and 0x1861281. They sit in the image's read-only code segment, which probe.c re-protects (PAGE_EXECUTE_READ)
// after bbgpu_patch_image, so a page made writable at install time faulted on the first step's write. The two loads
// read our own writable page instead (g_hitbox[0..1], 16 bytes each): null while off.
constexpr u64 kHitboxRates[2] = {0x4902f10, 0x4902f70};
constexpr u64 kHitboxReads[2] = {0x1860cc3, 0x1861281};
std::uint32_t* g_hitbox[2] = {nullptr, nullptr};

/// A page within rel32 reach of the image: the next block of the runtime's low area, as the game
/// menu's stubs do (bbport_game_menu.cpp), else a free spot 16 MiB steps around the image.
u8* MapNear(std::size_t size) {
#ifdef _WIN32
    if (void* p = runtime_low_map(size, 3)) {
        const u64 at = reinterpret_cast<u64>(p);
        if (at >= g_base && at + size <= g_base + (2ull << 30) - (1ull << 20)) return static_cast<u8*>(p);
    }
    for (u64 k = 1; k <= 64; ++k)
        for (const u64 hint : {g_base - k * (16ull << 20), g_base + g_size + k * (16ull << 20)})
            if (void* p = VirtualAlloc(reinterpret_cast<void*>(hint & ~u64(0xffff)), size, MEM_RESERVE | MEM_COMMIT,
                                       PAGE_READWRITE))
                return static_cast<u8*>(p);
#else
    (void)size;
#endif
    return nullptr;
}

void StubsWritable(bool writable) {
#ifdef _WIN32
    DWORD unused = 0;
    VirtualProtect(g_stubs, kStubPage, writable ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ, &unused);
    if (!writable) FlushInstructionCache(GetCurrentProcess(), g_stubs, kStubPage);
#else
    (void)writable;
#endif
}

/// `e` into the stub page; a rel32 jump to it at `site` over `length` bytes (the rest int3) if the
/// site holds `expected`. `opcode` 0xe8: a call.
bool Detour(u64 site, const u8* expected, std::size_t length, const Emitter& e, u8 opcode = 0xe9) {
    u8* code = reinterpret_cast<u8*>(g_base + site);
    if (length < 5 || length > 64 || std::memcmp(code, expected, length) != 0 || e.overflow ||
        g_stub_used + e.size > kStubPage)
        return false;
    u8* stub = g_stubs + g_stub_used;
    const std::int64_t rel = std::int64_t(reinterpret_cast<u64>(stub)) - std::int64_t(g_base + site + 5);
    if (rel != std::int32_t(rel)) return false;
    std::memcpy(stub, e.code.data(), e.size);
    g_stub_used += (e.size + 15) & ~std::size_t(15);
    const std::int32_t rel32 = std::int32_t(rel);
    u8 jump[64];
    jump[0] = opcode;
    std::memcpy(jump + 1, &rel32, 4);
    for (std::size_t i = 5; i < length; ++i) jump[i] = 0xcc;
    return WriteCode(code, jump, length);
}

/// The pacer's mode after the game chose it (0x203493d, `lea r15, [r12 + 0x268]`; r12 the pacer): one
/// vblank (+0x10), no flip skipping (+0x14), the live target as the frame time (+0x18), no vblank
/// counts to wait for (+0x268, +0x26c). Keeps the pre-roll flag (+0x273, remo_preroll.h), cleared at 0x2034f4c.
bool HookPacerMode() {
    constexpr u8 code[] = {0x4d, 0x8d, 0xbc, 0x24, 0x68, 0x02, 0x00, 0x00};
    Emitter e;
    e.Bytes({0x41, 0xc7, 0x44, 0x24, 0x10, 0x01, 0x00, 0x00, 0x00}); // mov dword [r12 + 0x10], 1
    e.Bytes({0x41, 0xc6, 0x44, 0x24, 0x14, 0x00});                   // mov byte [r12 + 0x14], 0
    e.Bytes({0x50, 0x48, 0xb8});                                       // push rax; movabs rax, &g_shortest
    e.U64(reinterpret_cast<u64>(&g_shortest));
    e.Bytes({0x8b, 0x00});                                             // mov eax, [rax]
    e.Bytes({0x41, 0x89, 0x44, 0x24, 0x18});                           // mov [r12 + 0x18], eax
    e.Bytes({0x41, 0x80, 0xbc, 0x24, 0x73, 0x02, 0x00, 0x00, 0x00});   // cmp byte [r12 + 0x273], 0
    e.Bytes({0x48, 0xb8});                                             // movabs rax, &g_preroll
    e.U64(reinterpret_cast<u64>(&g_preroll));
    e.Bytes({0x0f, 0x95, 0x00, 0x58});                                 // setne [rax]; pop rax (the next code compares)
    e.Bytes({0x49, 0xc7, 0x84, 0x24, 0x68, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}); // mov qword [r12 + 0x268], 0
    for (const u8 b : code) e.Bytes({b});
    e.JmpAbs(g_base + 0x203493d + sizeof(code));
    return Detour(0x203493d, code, sizeof(code), e);
}

/// The pacer keeps its one vblank when a frame came late (0x2034d96: `test dl, dl; je; mov eax,
/// [r12 + 0x10]`, then eax is stored back: 0 when late).
bool HookPacerLate() {
    constexpr u8 code[] = {0x84, 0xd2, 0x74, 0x05, 0x41, 0x8b, 0x44, 0x24, 0x10};
    // The Deltatime patch already NOPs that je (0x2034d98): the vblank count is always kept.
    constexpr u8 patched[] = {0x84, 0xd2, 0x90, 0x90, 0x41, 0x8b, 0x44, 0x24, 0x10};
    if (std::memcmp(reinterpret_cast<const u8*>(g_base + 0x2034d96), patched, sizeof patched) == 0) return true;
    Emitter e;
    e.Bytes({0x84, 0xd2});                   // test dl, dl
    e.Bytes({0x41, 0x8b, 0x44, 0x24, 0x10}); // mov eax, [r12 + 0x10]
    e.JmpAbs(g_base + 0x2034d9f);
    return Detour(0x2034d96, code, sizeof(code), e);
}

/// The main loop's step (rdi: the pacer; rsi: where the step goes, [rbp - 0x38]).
/// visy 0.8.1 (livefps081, his issue #35: Live FPS stuck after a respawn, cleared by minimising and restoring the window
/// = a swapchain re-create): once a real second the rate of the steps is judged (bbport_live_refresh_logic.h); a
/// sustained drop under the stay before the last load asks the presenter for one swapchain re-create (a safety net).
/// BB_LIVE_FPS_REFRESH=0 off; BB_TEST_SWAPCHAIN_RECREATE_AT=N (test aid): N in-world seconds after every load.
std::atomic<bool> g_swapchain_refresh{false};
void LiveRefreshTick(int target) {
    static const bool on = [] { const char* v = std::getenv("BB_LIVE_FPS_REFRESH"); return !(v && *v == '0'); }();
    static const int test_at = [] { const char* v = std::getenv("BB_TEST_SWAPCHAIN_RECREATE_AT"); return v ? std::atoi(v) : 0; }();
    if (!on && test_at <= 0) return;
    using clock = std::chrono::steady_clock;
    static clock::time_point last = clock::now();
    static std::uint64_t last_steps = 0;
    static BbLiveRefresh::State st;
    const auto now = clock::now();
    const double secs = std::chrono::duration<double>(now - last).count();
    if (secs < 1.0) return;
    const std::uint64_t n = g_steps.load(std::memory_order_relaxed);
    const double fps = double(n - last_steps) / secs;
    last = now, last_steps = n;
    const auto gs = coop::ReadGameState(false);
    const bool in_world = gs.world_up && !gs.loading && gs.in_game_frame;
    const double before = st.baseline;
    if (BbLiveRefresh::Second(st, fps, in_world, target, test_at)) {
        g_swapchain_refresh.store(true, std::memory_order_relaxed);
        host_log("Live clock: %s, %.1f steps/s (stay before the load %.1f/s): the swapchain is re-created once "
                 "(BB_LIVE_FPS_REFRESH=0 off)", test_at > 0 ? "test aid" : "frame rate stuck below the stay before the load",
                 fps, before);
    }
}

// The cloth in a cutscene's hidden ticks (remo_preroll.h). The cloth update 0x76e370 (the cloth, its buffers, the time)
// has one caller, 0x76ab3c. Run again in the same tick it is a further tick of a still pose: the pinned points and the
// colliders already stand at their targets. The time each run takes is the steady cloth time (scripts/cloth_time.py),
// held at the last shown frame's by setting it for the hidden tick first ([steady]: the timer's index | time << 32).
constexpr u64 kClothCall = 0x76ab3c, kClothUpdate = 0x76e370, kClothSteady = 0x56d3f98, kClothTimeSite = 0x76e384;
bool g_preroll_on = false; ///< the hidden ticks step 1/30 s (InstallPreroll)
bool g_cloth_steady = false;
std::atomic<int> g_cloth_passes{1};

__attribute__((sysv_abi)) void ClothUpdate(void* cloth, void* buffers, float time) {
    using Update = __attribute__((sysv_abi)) void (*)(void*, void*, float);
    const int passes = g_cloth_passes.load(std::memory_order_relaxed);
    if (!g_cloth_steady) time /= float(passes);
    for (int i = 0; i < passes; ++i) reinterpret_cast<Update>(g_base + kClothUpdate)(cloth, buffers, time);
}

void HoldCloth(const u8* pacer, bool hidden) {
    static float held = 0.0f;
    static bool holding = false;
    if (!hidden) {
        holding = false;
        g_cloth_passes.store(1, std::memory_order_relaxed);
        return;
    }
    u64* steady = reinterpret_cast<u64*>(g_base + kClothSteady);
    if (!holding) {
        const std::uint32_t bits = std::uint32_t(__atomic_load_n(steady, __ATOMIC_RELAXED) >> 32);
        std::memcpy(&held, &bits, 4);
        if (!g_cloth_steady || !(held > 0.0f)) held = g_last_dt.load(std::memory_order_relaxed);
        holding = true;
    }
    g_cloth_passes.store(ClothPasses(held), std::memory_order_relaxed);
    if (!g_cloth_steady || !(held > 0.0f)) return;
    std::uint32_t index, bits;
    std::memcpy(&index, pacer + 0x260, 4);
    std::memcpy(&bits, &held, 4);
    __atomic_store_n(steady, u64(index) | u64(bits) << 32, __ATOMIC_RELAXED);
}

const char* InstallPreroll(bool pacer) {
    if (bbenv::EnvOffWord("BB_REMO_PREROLL")) return "by the measured time (BB_REMO_PREROLL=0)";
    if (!pacer) return "by the measured time (no pacer hook)";
    constexpr u8 call[] = {0xe8, 0x2f, 0x38, 0x00, 0x00}; // call 0x76e370
    Emitter e;
    e.JmpAbs(reinterpret_cast<u64>(&ClothUpdate));
    if (!Detour(kClothCall, call, sizeof call, e, 0xe8)) return "by the measured time (NOT installed: other code at 0x76ab3c)";
    g_cloth_steady = *reinterpret_cast<const u8*>(g_base + kClothTimeSite) == 0xe9;
    g_preroll_on = true;
    return "the game's 1/30 s, the cloth in steps of its usual length (BB_REMO_PREROLL=0 off)";
}

/// A cutscene's hidden pre-roll (remo_preroll.h): the first ones are logged, with BB_REMO_PREROLL=0 too.
void LogPreroll(bool hidden, float dt) {
    static PrerollRun run;
    static int logged = 0;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (run.Tick(hidden, dt, now) && logged < 40) {
        ++logged;
        host_log("Live clock: cutscene pre-roll: %d hidden ticks, %.3f s of game time in %.1f ms", run.ticks,
                 run.game, run.real * 1000.0);
    }
}

__attribute__((sysv_abi)) void LiveClockTick(u8* pacer, float* out) {
    float measured;
    std::memcpy(&measured, pacer + 0x264, 4);
    auto& s = BbSettings::Get();
    int target = s.target_fps.load(std::memory_order_relaxed);
    if (s.vrr.load(std::memory_order_relaxed)) { // uncapped (0) or above the VRR cap: the cap (BbSettings::VrrCap)
        if (const int cap = int(BbSettings::VrrCap(Frontend::DisplayRefreshHz())); cap && (target == 0 || target > cap)) target = cap;
    }
    const int max_dt_hz = s.max_dt_hz.load(std::memory_order_relaxed);
    float interval = Frame30;
    const bool hidden = g_preroll != 0;
    const float dt = PrerollStep(g_state, measured, target, max_dt_hz, interval, hidden && g_preroll_on);
    HoldCloth(pacer, hidden && g_preroll_on);
    LogPreroll(hidden, dt);
    // 0.2.7 drew loading screens at the live target: fast loading's 30 FPS pace (loading.cpp writes it
    // into the pacer's mode setups) was overwritten here every frame.
    interval = BbEngine::LoadingRules::Interval(interval, Loading::FastPace(), Loading::Unpaced());
    std::memcpy(pacer + 0x18, &interval, 4);
    g_shortest = interval;
    // The patch's code caves sample the pacer's measured time and the global step: both get the step.
    std::memcpy(pacer + 0x264, &dt, 4);
    std::memcpy(reinterpret_cast<u8*>(g_base + kGlobalDt), &dt, 4);
    *out = dt;
    g_last_dt.store(dt, std::memory_order_relaxed);
    if (!hidden && target > 0 && std::fabs(dt * float(target) - 1.0f) > 0.1f) g_off_target.fetch_add(1, std::memory_order_relaxed);
    g_whole30.store(Step30Gate(g_banked30, dt), std::memory_order_relaxed);
    const bool whole30x = Step30Gate(g_banked30x, dt, 0.98f);
    g_whole30x.store(whole30x, std::memory_order_relaxed);
    if (g_slope) {
        const float values[2] = {SlopeGain(g_slope_game[0], dt, whole30x, g_slope_ticked), SlopeDecay(g_slope_game[1], dt)};
        for (int i = 0; i < 2; ++i) {
            std::uint32_t bits;
            std::memcpy(&bits, &values[i], 4);
            __atomic_store_n(g_slope + i, bits, __ATOMIC_RELAXED);
        }
    }
    if (g_hitbox[0]) {
        const float rate = PerSecond(dt);
        std::uint32_t bits;
        std::memcpy(&bits, &rate, 4);
        for (std::uint32_t* group : g_hitbox)
            for (int i = 0; i < 4; ++i) __atomic_store_n(group + i, bits, __ATOMIC_RELAXED);
    }
    g_game_seconds.store(g_game_seconds.load(std::memory_order_relaxed) + dt, std::memory_order_relaxed);
    g_steps.fetch_add(1, std::memory_order_relaxed);
    LiveRefreshTick(target);
    if (g_logged_target.exchange(target, std::memory_order_relaxed) != target)
        host_log("Live clock: target %d FPS%s, step %.5f s (max 1/%d s)", target > 0 ? target : LiveCeiling,
                 target > 0 ? "" : " (uncapped)", double(dt), max_dt_hz);
}

/// BB_WIND_PACE=0: the plants' wind as before visy 0.8.0 (the authored 1/30 force, the frame's whole step).
bool WindPaceOn() {
    return !bbenv::EnvOffWord("BB_WIND_PACE");
}

/// The plants' wind force (visy 0.7.8 af45a20a, bbhost b2818b4): the Deltatime patch hands the wind code the
/// live step, which it also uses as the force (V * step), so every long or short frame bent the plants by its own
/// length and they shook. At 30 the game steps the wind a fixed 1/60 s each 1/30 s frame and bends it by that 1/60
/// (0x4929e70, the GX device's +0x100 at 1): the force takes the game's 1/60 (visy 0.8.0 ebf2ebf67, bbhost 5cee912;
/// BB_WIND_PACE=0: the authored 1/30 as before), and WindPace halves the step. visy's version
/// loads the game's 1/30 at 0x4926364, but the Deltatime patch itself sets that constant to 1/60 (its line
/// 0x04d26364), so his check refuses it in live mode: ours loads 1/30 from the stub page.
bool GrassWind() {
    // vmovdqa xmm14, [rbp - 0x170] -> vmovss xmm14, [rip + stub constant 1/30]
    constexpr u64 force_site = 0x23149ea;
    constexpr u8 force_was[] = {0xc5, 0x79, 0x6f, 0xb5, 0x90, 0xfe, 0xff, 0xff};
    // lea rax, [0x5540df9]; cmp byte [rax], 0; vxorps xmm10, xmm10, xmm10; mov r8d, [rbp - 0x1b8];
    // jne +5; vmovdqa xmm10, xmm14 -> mov r8d, [rbp - 0x1b8]; vxorps xmm10, xmm10, xmm10;
    // cmp byte [0x5540df9], 0; jne +8; vmovdqa xmm10, [rbp - 0x170] (rax is written before it is read)
    constexpr u64 time_site = 0x2314b26;
    constexpr u8 time_was[] = {0x48, 0x8d, 0x05, 0xcc, 0xc2, 0x22, 0x03, 0x80, 0x38, 0x00, 0xc4, 0x41, 0x28, 0x57, 0xd2,
                               0x44, 0x8b, 0x85, 0x48, 0xfe, 0xff, 0xff, 0x75, 0x05, 0xc4, 0x41, 0x79, 0x6f, 0xd6};
    constexpr u8 time_now[] = {0x44, 0x8b, 0x85, 0x48, 0xfe, 0xff, 0xff, 0xc4, 0x41, 0x28, 0x57, 0xd2, 0x80, 0x3d, 0xc0,
                               0xc2, 0x22, 0x03, 0x00, 0x75, 0x08, 0xc5, 0x79, 0x6f, 0x95, 0x90, 0xfe, 0xff, 0xff};
    static_assert(sizeof(time_was) == sizeof(time_now));
    if (g_size <= 0x2315000 || g_stub_used + 16 > kStubPage) return false;
    u8* force = reinterpret_cast<u8*>(g_base + force_site);
    u8* time = reinterpret_cast<u8*>(g_base + time_site);
    if (std::memcmp(force, force_was, sizeof(force_was)) != 0 || std::memcmp(time, time_was, sizeof(time_was)) != 0)
        return false;
    u8* constant = g_stubs + g_stub_used;
    const std::int64_t rel = std::int64_t(reinterpret_cast<u64>(constant)) - std::int64_t(g_base + force_site + 8);
    if (rel != std::int32_t(rel)) return false;
    const float weight = WindPaceOn() ? Frame30 * 0.5f : Frame30;
    std::memcpy(constant, &weight, 4);
    g_stub_used += 16;
    const std::int32_t rel32 = std::int32_t(rel);
    u8 force_now[8] = {0xc5, 0x7a, 0x10, 0x35};
    std::memcpy(force_now + 4, &rel32, 4);
    return WriteCode(time, time_now, sizeof(time_now)) && WriteCode(force, force_now, sizeof(force_now));
}

/// The wind's step (visy 0.8.0 ebf2ebf67, droogie/bbhost 5cee912): 0x2313d8d is the Deltatime patch's
/// `jmp 0x2315d79` after xmm4 = min(the measured frame time, 1/30), the step every swaying model's wind moves by (its
/// gusts' times, how long a push takes to fade). Above 30 that ran the wind at twice 30's pace (a push from walking
/// through grass faded in 0.75 s against 1.5 s). A stub halves xmm4 first: 30's pace at every rate.
bool WindPace() {
    constexpr u64 site = 0x2313d8d, back = 0x2315d79;
    constexpr u8 patched_jump[] = {0xe9, 0xe7, 0x1f, 0x00, 0x00}; // jmp 0x2315d79
    if (!WindPaceOn() || g_size <= 0x2316000 || g_stub_used + 16 > kStubPage) return false;
    if (std::memcmp(reinterpret_cast<const u8*>(g_base + site), patched_jump, sizeof patched_jump) != 0) return false;
    static const float half = 0.5f;
    Emitter e;
    e.Bytes({0x50, 0x48, 0xb8}); // push rax; movabs rax, &half
    e.U64(reinterpret_cast<u64>(&half));
    e.Bytes({0xc5, 0xda, 0x59, 0x20, 0x58}); // vmulss xmm4, xmm4, [rax]; pop rax
    e.JmpAbs(g_base + back);
    return Detour(site, patched_jump, sizeof patched_jump, e);
}

/// The steep-ground slide follows the step (Lantern 0.9.40's LANTERN_FRAMERATE_SLOPE / _SLOPE_TICK, on our clock):
/// the Deltatime patch leaves its two per-frame values at the game's 30 FPS ones. BB_FRAMERATE_SLOPE=0: as before.
const char* InstallSlope() {
    if (bbenv::EnvOffWord("BB_FRAMERATE_SLOPE")) return "off (BB_FRAMERATE_SLOPE=0)";
    if (g_size < kSlopeDecay + 4) return "NOT installed (image too small)";
    u8* at = reinterpret_cast<u8*>(g_base + kSlopeGain);
    float game[2];
    std::memcpy(game, at, sizeof game);
    if (game[0] != 1.0f || std::fabs(game[1] - 0.65f) > 1e-6f) return "NOT installed (not the game's 1.0 and 0.65)";
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(at, &info, sizeof info)) return "NOT installed (page not mapped)";
    const DWORD p = info.Protect & 0xff;
    if (p != PAGE_READWRITE && p != PAGE_EXECUTE_READWRITE) {
        DWORD unused = 0;
        const DWORD now = (p & (PAGE_EXECUTE | PAGE_EXECUTE_READ)) ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
        if (!VirtualProtect(at, 8, now, &unused)) return "NOT installed (page not writable)";
    }
#endif
    std::memcpy(g_slope_game, game, sizeof game);
    g_slope_ticked = !bbenv::EnvOffWord("BB_FRAMERATE_SLOPE_TICK");
    g_slope = reinterpret_cast<std::uint32_t*>(at);
    return g_slope_ticked ? "on: its gain on whole 1/30 s steps, its decay by the step (BB_FRAMERATE_SLOPE=0 off)"
                          : "on: gain and decay by the step (BB_FRAMERATE_SLOPE_TICK=0)";
}

/// The attack hitbox velocity follows the step (Lantern 0.9.44 beta 1, a4b92fcc6, its PerSecond sites, on our clock):
/// this frame's movement (0x1860CC3, 0x1861281) times the lanes is the hitbox's speed a second. The Deltatime patch
/// sets the eight lanes to 60 (the game's are 30), right at 60 only: half the speed at 120. Each step writes
/// PerSecond(dt) into a writable page of ours that the two loads read (the image's lanes stay read-only and as they
/// were). BB_FRAMERATE_HITBOX=0: the patch's 60.
const char* InstallHitboxRate() {
    if (bbenv::EnvOffWord("BB_FRAMERATE_HITBOX")) return "off (BB_FRAMERATE_HITBOX=0)";
    if (g_size < kHitboxRates[1] + 16) return "NOT installed (image too small)";
    for (const u64 site : kHitboxRates) {
        float lanes[4];
        std::memcpy(lanes, reinterpret_cast<const u8*>(g_base + site), sizeof lanes);
        for (const float lane : lanes)
            if (lane != 60.0f && lane != 30.0f) return "NOT installed (not the patch's 60 or the game's 30)";
    }
    // vmulps xmm0, xmm0, [rip + disp32] (c5 f8 59 05), its disp32 pointing at the lanes.
    for (int i = 0; i < 2; ++i) {
        const u8* code = reinterpret_cast<const u8*>(g_base + kHitboxReads[i]);
        const u8 op[4] = {0xc5, 0xf8, 0x59, 0x05};
        std::int32_t disp;
        std::memcpy(&disp, code + 4, 4);
        if (std::memcmp(code, op, 4) != 0 || kHitboxReads[i] + 8 + std::int64_t(disp) != std::int64_t(kHitboxRates[i]))
            return "NOT installed (not the game's two loads of the lanes)";
    }
    static u8* lanes = nullptr;
    if (!lanes) lanes = MapNear(4096);
    if (!lanes) return "NOT installed (no memory next to the game's code)";
    u8 loads[2][8];
    for (int i = 0; i < 2; ++i) {
        u8* at = lanes + 16 * i;
        std::memcpy(at, reinterpret_cast<const u8*>(g_base + kHitboxRates[i]), 16);
        const std::int64_t rel = std::int64_t(reinterpret_cast<u64>(at)) - std::int64_t(g_base + kHitboxReads[i] + 8);
        if (rel != std::int32_t(rel)) return "NOT installed (our page is out of reach)";
        const std::int32_t rel32 = std::int32_t(rel);
        std::memcpy(loads[i], reinterpret_cast<const u8*>(g_base + kHitboxReads[i]), 4);
        std::memcpy(loads[i] + 4, &rel32, 4);
    }
    for (int i = 0; i < 2; ++i)
        if (!WriteCode(reinterpret_cast<u8*>(g_base + kHitboxReads[i]), loads[i], 8))
            return "NOT installed (code not writable)";
    for (int i = 0; i < 2; ++i) g_hitbox[i] = reinterpret_cast<std::uint32_t*>(lanes + 16 * i);
    return "on: the lanes at 1 / the step (BB_FRAMERATE_HITBOX=0 off)";
}

// visy 0.8.3 (#39): the effects' step. The Deltatime patch points SprjSfx::Update's load (0x1f77d4a) at the live
// global step, so the effects ran at the frame's own length: above 60 FPS Ebrietas's water and rock effects went
// erratic (the game's effects are tuned for steps of whole 1/60 s, bbhost 6f735f4). The load gets the global step
// in whole 1/60 s with the rest carried (SfxStep). BB_SFX_QUANT=0 keeps the frame's own step (0.3.4 and before).
// His HookSfxStep (bbport_frame_rate.cpp), live mode only: this clock is ours only in live mode.
alignas(16) float g_sfx_value = Frame30;
float* g_sfx_step = &g_sfx_value; ///< what SprjSfx::Update's load reads (movabs: any address)
double g_sfx_carry = 0.0;

__attribute__((sysv_abi)) void SfxStepNow() {
    float step = Frame30;
    std::memcpy(&step, reinterpret_cast<const void*>(g_base + kGlobalDt), sizeof step);
    *g_sfx_step = SfxStep(g_sfx_carry, step);
}

/// SprjSfx::Update (0x1f77bd0) hands the effect manager's update the one step it loads at 0x1f77d4a (0 for a still
/// frame: the jne at 0x1f77d48 skips it). That load gets our step instead.
bool HookSfxStep() {
    constexpr u64 site = 0x1f77d4a;
    if (g_size < site + 8) return false;
    const u8* code = reinterpret_cast<const u8*>(g_base + site);
    // The Deltatime patch's load of its global step (0x535a908): vmovss xmm0, [rip+0x033e2bb6]
    constexpr u8 load_live[] = {0xc5, 0xfa, 0x10, 0x05, 0xb6, 0x2b, 0x3e, 0x03};
    constexpr u8 jne[] = {0x75, 0x08};
    if (std::memcmp(code, load_live, sizeof load_live) != 0 || std::memcmp(code - 2, jne, 2) != 0) return false;
    Emitter e;
    e.SaveVolatile();
    e.SaveXmm();
    e.CallAbs(reinterpret_cast<const void*>(&SfxStepNow));
    e.RestoreXmm();
    e.RestoreVolatile();
    e.Bytes({0x50, 0x48, 0xb8}); // push rax; movabs rax, &g_sfx_step
    e.U64(reinterpret_cast<u64>(g_sfx_step));
    e.Bytes({0xc5, 0xfa, 0x10, 0x00, 0x58}); // vmovss xmm0, [rax]; pop rax
    e.JmpAbs(g_base + site + sizeof load_live);
    return Detour(site, load_live, sizeof load_live, e);
}

bool InstallLive() {
    const u8* image = reinterpret_cast<const u8*>(g_base);
    if (g_size <= 0x2035000 || std::memcmp(image + kBlockSite, kBlock, sizeof kBlock) != 0 ||
        std::memcmp(image + kResumeSite, kResume, sizeof kResume) != 0) {
        host_log("Live clock: the \"60 FPS++ (Deltatime)\" step block is not in place: the patch's static 60 FPS");
        return false;
    }
    Emitter e;
    e.Bytes({0x9c}); // pushfq
    e.SaveVolatile();
    e.SaveXmm();
    e.Bytes({0x48, 0x89, 0xdf});       // mov rdi, rbx (the pacer)
    e.Bytes({0x48, 0x8d, 0x75, 0xc8}); // lea rsi, [rbp - 0x38]
    e.CallAbs(reinterpret_cast<const void*>(&LiveClockTick));
    e.RestoreXmm();
    e.RestoreVolatile();
    e.Bytes({0x9d}); // popfq
    e.JmpAbs(g_base + kResumeSite);
    if (!Detour(kBlockSite, kBlock, sizeof kBlock, e)) {
        host_log("Live clock: the step block could not be replaced: the patch's static 60 FPS");
        return false;
    }
    // The game's own pacer waits for the target (without this, 107 steps a second at a target of 60).
    const bool pacer = HookPacerMode() && HookPacerLate();
    // The pacer's frame time in its four mode setups: mov dword [r12 + 0x18], 1/60 (the patch) -> 1/240.
    constexpr std::uint32_t kWas = 0x3c888889, kNow = 0x3b888889;
    int lowered = 0;
    for (const u64 site : {0x2034845ull, 0x203485full, 0x2034883ull, 0x20348b8ull}) {
        std::uint32_t value;
        std::memcpy(&value, image + site, 4);
        if (value == kNow || (value == kWas && WriteCode(reinterpret_cast<u8*>(g_base + site), &kNow, 4))) ++lowered;
    }
    host_log("Live clock: on (Mrsuss60's clock via visy 0.7.8): step block hooked, pacer mode hook %s, %d of 4 pacer "
             "constants at 1/240 s, target %d FPS (0 = uncapped), step at most 1/%d s",
             pacer ? "on" : "NOT installed (the vblank holds the rate)", lowered, BbSettings::Get().target_fps.load(),
             BbSettings::Get().max_dt_hz.load());
    host_log("Live clock: a cutscene's hidden pre-roll ticks step %s", InstallPreroll(pacer));
    const bool grass = GrassWind();
    host_log("Live clock: grass wind force at %s %s, wind step at half the frame's (30's pace) %s",
             WindPaceOn() ? "the game's 1/60" : "the authored 1/30", grass ? "on" : "NOT installed (other code or constant)",
             grass && WindPace() ? "on" : "off");
    host_log("Live clock: steep-ground slide %s", InstallSlope());
    host_log("Live clock: attack hitbox speed a second %s", InstallHitboxRate());
    // Lantern 0.9.44 beta 1 (a4b92fcc6) points the lock-on target bank's refresh (0x12A4416) and the clip drive's first
    // path (0x1515F65) at the frame time; the Deltatime patch already jumps both to its caves (0x5090070, 0x5090040:
    // min(the pacer's step, 1/30)), which the clock's step feeds. Checked only, for the log.
    {
        constexpr u8 bank_jump[] = {0xe9, 0x55, 0xbc, 0xde, 0x03, 0x90, 0x90, 0x90};  // jmp 0x5090070
        constexpr u8 clip_jump[] = {0xe9, 0xca, 0xa0, 0xb7, 0x03, 0x90, 0x90, 0x90};  // jmp 0x5090040
        const bool bank = g_size > 0x12a4420 && std::memcmp(image + 0x12a4416, bank_jump, sizeof bank_jump) == 0;
        const bool clip = g_size > 0x1515f80 && std::memcmp(image + 0x1515f71, clip_jump, sizeof clip_jump) == 0;
        host_log("Live clock: lock-on target bank refresh %s, clip drive's first path %s (the Deltatime patch's caves)",
                 bank ? "on the step" : "NOT on the step (other code)", clip ? "on the step" : "NOT on the step (other code)");
    }
    const char* quant = std::getenv("BB_SFX_QUANT");
    if (quant && quant[0] == '0') {
        host_log("Live clock: effects step from the patch's global step (BB_SFX_QUANT=0: no 1/60 s quantising)");
    } else if (HookSfxStep()) {
        host_log("Live clock: effects step in whole 1/60 s with the rest carried (#39; BB_SFX_QUANT=0 off)");
    } else {
        host_log("Live clock: effects step from the patch's global step (the 1/60 s step is NOT installed: other code at 0x1f77d4a)");
    }
    return true;
}
} // namespace

bool Install(std::uint8_t* image, std::size_t size) {
    const char* active = std::getenv("BB_LIVE_FPS_ACTIVE");
    if (!active || std::strcmp(active, "1") != 0 || !image) return false;
    g_base = reinterpret_cast<u64>(image);
    g_size = size;
    // The launcher's rate is the starting target; the game menu changes it live.
    const char* fps = std::getenv("BB_FPS");
    if (fps && *fps) BbSettings::Get().target_fps = LiveTargetFromRate(TargetRate(fps, std::getenv("BB_FPS_LIMIT")));
    g_stubs = MapNear(kStubPage);
    if (!g_stubs) {
        host_log("Live clock: no memory next to the game's code: the patch's static 60 FPS");
        return false;
    }
    StubsWritable(true);
    const bool ok = InstallLive();
    StubsWritable(false);
    g_active.store(ok, std::memory_order_relaxed);
    return ok;
}

bool TakeSwapchainRefresh() { return g_swapchain_refresh.exchange(false, std::memory_order_relaxed); }
bool Active() { return g_active.load(std::memory_order_relaxed); }
std::uint64_t Steps() { return g_steps.load(std::memory_order_relaxed); }
double GameSeconds() { return g_game_seconds.load(std::memory_order_relaxed); }
float LastDt() { return g_last_dt.load(std::memory_order_relaxed); }
std::uint64_t OffTargetSteps() { return g_off_target.load(std::memory_order_relaxed); }
bool WholeStep30() { return !Active() || g_whole30.load(std::memory_order_relaxed); }
bool WholeStep30Exact() { return !Active() || g_whole30x.load(std::memory_order_relaxed); }
} // namespace BbEngine::LiveClock
