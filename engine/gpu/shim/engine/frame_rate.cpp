// SPDX-License-Identifier: GPL-3.0-or-later
#include "frame_rate.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "live_clock_rules.h"
#include "fps_options.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace BbEngine::FrameRate {
namespace {
enum class SiteKind {
    Step, ContextStep, TargetStep, HighStep, EffectStep, CountSixth, CountThird, Three, NegThree, EaseDistance,
    EaseChase, FrameModeTime, WaitSleep, LimiterCap, PerSecond
};

struct Site {
    std::uint32_t offset;
    SiteKind kind;
    bool code;
    bool checked;
    std::uint8_t prefix[4];
};

struct ListWrite {
    std::uint8_t list;
    std::uint32_t offset;
    std::uint16_t size;
    std::uint32_t at;
};

constexpr Site kSites[] = {
#include "frame_rate_sites.inc"
};
#include "frame_rate_lists.inc"

enum List : std::uint8_t { Sixty, Ninety, Uncapped, Sprint };

// Lantern 0.9.44 beta 1 (a4b92fcc6), its PerSecond sites: the attack hitbox velocity, this frame's movement (read at
// 0x1860CC3 and 0x1861281) times these four lanes (the game's 30, the FPS++ lists' 60) is the hitbox's speed a second;
// at 120 the speed was half. Data sites: they follow the frame rate (r) like the other data steps.
constexpr Site kPerSecondSites[] = {
    {0x4902f10, SiteKind::PerSecond, false, false, {}}, {0x4902f14, SiteKind::PerSecond, false, false, {}},
    {0x4902f18, SiteKind::PerSecond, false, false, {}}, {0x4902f1c, SiteKind::PerSecond, false, false, {}},
    {0x4902f70, SiteKind::PerSecond, false, false, {}}, {0x4902f74, SiteKind::PerSecond, false, false, {}},
    {0x4902f78, SiteKind::PerSecond, false, false, {}}, {0x4902f7c, SiteKind::PerSecond, false, false, {}},
};

// Lantern 0.9.44 beta 1 (a4b92fcc6): two loads of a fixed 1/30 step read the frame time (0x535A908) instead. The
// lock-on target bank's refresh accumulator (vaddss xmm0, [0x492577C] -> [0x535A908]) and the ragdoll/clip drive's
// first path (count x [0x4926364] into xmm1, the step into xmm0 from 0x535A908; `add rsp, 8` becomes `pop rax`, the
// freed byte for the reordered loads). The FPS++ lists leave both at 1/30 a frame (twice the pace at 60); its other two
// paths (0x1515FAB, 0x1516030) the lists already point at 0x535A908. In live mode the Deltatime patch's caves do both.
constexpr std::uint8_t kTargetBankBefore[] = {0xc5, 0xfa, 0x58, 0x05, 0x5e, 0x13, 0x68, 0x03};
constexpr std::uint8_t kTargetBankAfter[] = {0xc5, 0xfa, 0x58, 0x05, 0xea, 0x64, 0x0b, 0x04};
constexpr std::uint8_t kClipDriveABefore[] = {0xc5, 0xfa, 0x2a, 0xc9, 0xc5, 0xfa, 0x10, 0x05, 0xf3, 0x03, 0x41, 0x03,
                                              0xc5, 0xf2, 0x59, 0xc8, 0x48, 0x8b, 0x7b, 0x20, 0x8b, 0x80, 0xe1, 0x01,
                                              0x00, 0x00, 0xa8, 0x04, 0x0f, 0x94, 0xc0, 0x0f, 0xb6, 0xc8, 0x4c, 0x89,
                                              0xf6, 0x4c, 0x89, 0xfa, 0x48, 0x83, 0xc4, 0x08};
constexpr std::uint8_t kClipDriveAAfter[] = {0x48, 0x8b, 0x7b, 0x20, 0xc5, 0xfa, 0x2a, 0xc9, 0xc5, 0xf2, 0x59, 0x0d,
                                             0xef, 0x03, 0x41, 0x03, 0xc5, 0xfa, 0x10, 0x05, 0x8b, 0x49, 0xe4, 0x03,
                                             0x31, 0xc9, 0xf6, 0x80, 0xe1, 0x01, 0x00, 0x00, 0x04, 0x0f, 0x94, 0xc1,
                                             0x4c, 0x89, 0xf6, 0x4c, 0x89, 0xfa, 0x58, 0x90};
static_assert(sizeof kTargetBankBefore == sizeof kTargetBankAfter && sizeof kClipDriveABefore == sizeof kClipDriveAAfter);
struct FrameTimeSite {
    std::uint32_t offset;
    const std::uint8_t* before;
    const std::uint8_t* after;
    std::size_t size;
};
constexpr FrameTimeSite kFrameTimeSites[] = {
    {0x12a4416, kTargetBankBefore, kTargetBankAfter, sizeof kTargetBankBefore},
    {0x1515f65, kClipDriveABefore, kClipDriveAAfter, sizeof kClipDriveABefore},
};

// Lantern 0.9.44 beta 1 (a4b92fcc6): the function at 0x18BDB20 accumulates a per-second stat change of the character
// (rate x its frame time); the 90 FPS++ list (our frame_rate_lists.inc `{1, 0x18bdb42, 16, ...}`, Bloodborne.xml
// 0x01CBDB42) loads a fixed 0.0125 there, 12.5 % fast at 90 and wrong at every other rate. The game's load comes back:
// vmovss xmm0, [rbx + 0xe0]; vmovss [rbp - 0x84], xmm0.
constexpr std::size_t kCharacterStep = 0x18bdb42;
constexpr std::uint8_t kCharacterStepLoad[16] = {0xc5, 0xfa, 0x10, 0x83, 0xe0, 0x00, 0x00, 0x00,
                                                 0xc5, 0xfa, 0x11, 0x85, 0x7c, 0xff, 0xff, 0xff};
/// The list's fixed store: mov dword [rbp - 0x84], imm32, then six NOPs.
bool ListCharacterStep(const std::uint8_t* at) {
    constexpr std::uint8_t head[6] = {0xc7, 0x85, 0x7c, 0xff, 0xff, 0xff};
    if (std::memcmp(at, head, sizeof head) != 0) return false;
    for (int i = 10; i < 16; ++i)
        if (at[i] != 0x90) return false;
    return true;
}

constexpr std::size_t kFrameTime = 0x535a908;
constexpr std::size_t kFrameTimeCave = 0x2018e3d;
constexpr std::uint8_t kFrameTimeCaveCode[] = {0xc5, 0xfa, 0x10, 0x83, 0x64, 0x02, 0x00, 0x00};
constexpr float kSlowest = 30.0f;
constexpr int kSettleFrames = 120;
constexpr int kRiseFrames = 30;
constexpr float kDrift = 0.1f;

std::uint8_t* g_image = nullptr;
std::vector<const Site*> g_data, g_code;
float g_target = 60.0f;
float g_code_rate = 60.0f;
float g_held = 0.0f;
int g_drift_frames = 0;
int g_adjustments = 0;
bool g_uncapped = false;
bool g_follow = true;
bool g_data_writable = false;
std::atomic<float> g_shown{0.0f};

bool Switch(const char* name, bool fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    return v[0] != '0';
}

bool CodeKind(SiteKind kind) {
    return kind == SiteKind::Step || kind == SiteKind::ContextStep || kind == SiteKind::HighStep ||
           kind == SiteKind::EffectStep || kind == SiteKind::CountSixth || kind == SiteKind::CountThird;
}

bool TargetKind(SiteKind kind) {
    return kind == SiteKind::FrameModeTime || kind == SiteKind::WaitSleep || kind == SiteKind::LimiterCap;
}

std::int32_t LimiterSleep(float rate) {
    return rate <= 60.0f ? 16000 : rate <= 90.0f ? 10000 : rate <= 120.0f ? 8000 : 6500;
}

std::uint32_t Value(SiteKind kind, float rate) {
    float f = 0.0f;
    std::int32_t i = 0;
    bool integer = false;
    switch (kind) {
    case SiteKind::Step:
    case SiteKind::ContextStep:
    case SiteKind::TargetStep:
    case SiteKind::FrameModeTime: f = 1.0f / rate; break;
    case SiteKind::HighStep: f = rate > 60.0f ? 1.0f / rate : 1.0f / 30.0f; break;
    case SiteKind::EffectStep: f = 1.125f / rate; break;
    case SiteKind::CountSixth: i = std::max(5, int(rate / 6.0f)); integer = true; break;
    case SiteKind::CountThird: i = std::max(10, int(rate / 3.0f)); integer = true; break;
    case SiteKind::Three: f = 3.0f / rate; break;
    case SiteKind::NegThree: f = -3.0f / rate; break;
    case SiteKind::EaseDistance: f = float(1.0 - std::pow(0.9, 30.0 / rate)); break;
    case SiteKind::EaseChase: f = float(1.0 - std::pow(1.0 - 1.0 / 30.0, 30.0 / rate)); break;
    case SiteKind::WaitSleep: i = std::int32_t(990000.0f / rate); integer = true; break;
    case SiteKind::LimiterCap: i = LimiterSleep(rate); integer = true; break;
    case SiteKind::PerSecond: f = rate; break;
    }
    std::uint32_t bits;
    if (integer) std::memcpy(&bits, &i, 4);
    else std::memcpy(&bits, &f, 4);
    return bits;
}

bool Plausible(SiteKind kind, const std::uint8_t* at) {
    float f;
    std::int32_t i;
    std::memcpy(&f, at, 4);
    std::memcpy(&i, at, 4);
    switch (kind) {
    case SiteKind::Step:
    case SiteKind::ContextStep:
    case SiteKind::TargetStep:
    case SiteKind::HighStep:
    case SiteKind::FrameModeTime: return f > 1.0f / 1000.0f && f < 0.034f;
    case SiteKind::EffectStep: return f > 0.0005f && f < 0.04f;
    case SiteKind::CountSixth: return i >= 5 && i <= 200;
    case SiteKind::CountThird: return i >= 10 && i <= 400;
    case SiteKind::Three: return f > 0.002f && f < 0.11f;
    case SiteKind::NegThree: return f < -0.002f && f > -0.11f;
    case SiteKind::EaseDistance: return f > 0.0f && f < 0.2f;
    case SiteKind::EaseChase: return f > 0.0f && f < 0.07f;
    case SiteKind::WaitSleep:
    case SiteKind::LimiterCap: return i >= 500 && i <= 40000;
    case SiteKind::PerSecond: return f >= 29.0f && f <= 1001.0f;
    }
    return false;
}

float TargetRate(bool& uncapped) {
    const char* fps = std::getenv("BB_FPS");
    const std::string v = fps ? fps : "60";
    uncapped = v == "uncap";
    if (uncapped) {
        const char* limit = std::getenv("BB_FPS_LIMIT");
        return float(BbEngine::FpsOptions::CustomOr(limit, 240));
    }
    return float(BbEngine::FpsOptions::CustomOr(v.c_str(), 60));
}

bool Unlock(std::uint8_t* at, std::size_t size) {
    const std::uintptr_t first = reinterpret_cast<std::uintptr_t>(at) & ~std::uintptr_t(0xfff);
    const std::uintptr_t end = (reinterpret_cast<std::uintptr_t>(at) + size + 0xfff) & ~std::uintptr_t(0xfff);
#ifdef _WIN32
    DWORD before = 0;
    return VirtualProtect(reinterpret_cast<void*>(first), end - first, PAGE_EXECUTE_READWRITE, &before) != 0;
#else
    return mprotect(reinterpret_cast<void*>(first), end - first, PROT_READ | PROT_WRITE | PROT_EXEC) == 0;
#endif
}

void ApplyLists(std::uint8_t* image, std::size_t size) {
    bool wanted[4] = {};
    if (g_uncapped) wanted[Uncapped] = wanted[Sprint] = true;
    else if (g_target > 60.0f) wanted[Ninety] = wanted[Sprint] = true;
    else wanted[Sixty] = true;
    int written = 0, already = 0, kept = 0;
    for (const ListWrite& w : kListWrites) {
        if (!wanted[w.list]) continue;
        if (std::size_t(w.offset) + w.size > size) { ++kept; continue; }
        std::uint8_t* at = image + w.offset;
        const std::uint8_t* original = kListBlob + w.at;
        const std::uint8_t* patched = original + w.size;
        if (std::memcmp(at, original, w.size) == 0) {
            if (!Unlock(at, w.size)) { ++kept; continue; }
            std::memcpy(at, patched, w.size);
            ++written;
        } else if (std::memcmp(at, patched, w.size) == 0) {
            ++already;
        } else {
            ++kept;
        }
    }
    host_log("Frame rate: the engine wrote the frame-rate code for %.0f FPS%s (%d writes, %d already in place, %d left "
             "to another patch)",
             double(g_target), g_uncapped ? " uncapped" : "", written, already, kept);
}

/// Lantern a4b92fcc6's ApplyFrameTimeSites: each site at its "before" bytes gets its "after" bytes; already written
/// ones are counted; anything else (another patch) is left.
void ApplyFrameTimeSites(std::uint8_t* image, std::size_t size) {
    int written = 0, already = 0, left = 0;
    for (const FrameTimeSite& s : kFrameTimeSites) {
        std::uint8_t* at = image + s.offset;
        if (s.offset + s.size > size) ++left;
        else if (std::memcmp(at, s.after, s.size) == 0) ++already;
        else if (std::memcmp(at, s.before, s.size) == 0 && Unlock(at, s.size)) {
            std::memcpy(at, s.after, s.size);
            ++written;
        } else ++left;
    }
    host_log("Frame rate: the lock-on refresh and the ragdoll/clip drive's first path read the frame's time (%d written, "
             "%d already, %d left as they were; LANTERN_FRAMERATE_FRAME_TIME_LOADS=0 leaves them)",
             written, already, left);
}

/// The game's load at 0x18BDB42 again where the 90 FPS++ list put its fixed 0.0125 (Lantern a4b92fcc6).
void RestoreCharacterStep(std::uint8_t* image, std::size_t size) {
    if (size < kCharacterStep + sizeof kCharacterStepLoad || !ListCharacterStep(image + kCharacterStep)) return;
    if (!Unlock(image + kCharacterStep, sizeof kCharacterStepLoad)) return;
    std::memcpy(image + kCharacterStep, kCharacterStepLoad, sizeof kCharacterStepLoad);
    host_log("Frame rate: the character's per-second stat change (0x18BDB42) takes the character's frame time again, "
             "not the 90 list's fixed 0.0125 (12.5%% fast at 90)");
}

bool Store(std::uint8_t* at, std::uint32_t bits) {
    std::uint32_t now;
    std::memcpy(&now, at, 4);
    if (now == bits) return true;
    if (!Unlock(at, 4)) return false;
    std::memcpy(at, &bits, 4);
    return true;
}

void WriteCodeSites(float rate) {
    for (const Site* s : g_code) Store(g_image + s->offset, Value(s->kind, rate));
    g_code_rate = rate;
}

bool MakeDataWritable() {
    std::vector<std::uintptr_t> pages;
    for (const Site* s : g_data) {
        const std::uintptr_t page = reinterpret_cast<std::uintptr_t>(g_image + s->offset) & ~std::uintptr_t(0xfff);
        if (std::find(pages.begin(), pages.end(), page) == pages.end()) pages.push_back(page);
    }
    for (const std::uintptr_t page : pages) {
#ifdef _WIN32
        DWORD before = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(page), 0x1000, PAGE_EXECUTE_READWRITE, &before)) return false;
#else
        if (mprotect(reinterpret_cast<void*>(page), 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC)) return false;
#endif
    }
    return true;
}

float Rounded(float rate) {
    return std::clamp(std::round(rate), kSlowest, g_target);
}

// bbport (visy 0.7.7 CL-6857c0, deadinside28's ClothStiffnessFactor, bloodborne_pc 0fc2921c, their
// issue #58; GPL-2.0-or-later): Havok's stiffness factor of a cloth constraint set for one substep
// (+0x1167a80, replaced). `mode` 2 adapts the constraints' stiffness to how often they are solved,
// (substeps x a x b)^-1.725 (a, b the instance's scales); for a set of type 8 the iteration's share
// instead, for types 5 and 10 only the last substep. The substeps are per frame, so above 30 FPS the
// cloth is solved more often by the same factor and is stiffer by as much (cloaks and hair flutter).
// The factor here is the game's x the frame's length in 30 FPS frames (30 / the rate the game holds):
// the cloth is pulled as far per second as at 30 FPS. BB_CLOTH_STIFFNESS=0: off.
constexpr std::size_t kClothFactor = 0x1167a80;
// push rbp; mov rbp, rsp; push r15; push r14; push rbx; push rax; vmovaps xmm2, xmm0 (14 bytes)
constexpr std::uint8_t kClothFactorCode[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41,
                                             0x56, 0x53, 0x50, 0xc5, 0xf8, 0x28, 0xd0};
static_assert(sizeof kClothFactorCode == 14, "the jump below covers exactly these instructions");
constexpr std::size_t kClothExponent = 0x48d7bbc;
constexpr std::size_t kClothBend = 0x7387f4; // Steady cloth's bend-constraint site (scripts/cloth.py BEND)
float g_cloth_exponent = -1.725f;
std::atomic<float> g_cloth_rate{30.0f};
std::atomic<std::uint64_t> g_cloth_calls{0};
// Under the Live FPS clock (#37): the scale follows the step's own time (LiveClock::ClothScale); BB_CLOTH_FIX=0 no
// hook (the game's stiffness, 0.3.1).
std::atomic<bool> g_cloth_live{false};
// Steady cloth time (scripts/cloth_time.py SITE, STEADY_TIME): the step the cloth takes when the start applied it.
constexpr std::size_t kClothTimeSite = 0x76e384, kClothSteadyTime = 0x56d3f9c;
const std::uint8_t* g_cloth_steady = nullptr;

float ClothDt() {
    float steady = 0.0f;
    if (g_cloth_steady) {
        const std::uint32_t bits = __atomic_load_n(reinterpret_cast<const std::uint32_t*>(g_cloth_steady), __ATOMIC_RELAXED);
        std::memcpy(&steady, &bits, 4);
    }
    return LiveClock::ClothStep(steady, LastDt());
}

__attribute__((sysv_abi)) float ClothStiffnessFactor(const std::uint8_t* set, int mode, int iteration, int substeps,
                                                     float a, float b) {
    std::uint32_t type;
    std::memcpy(&type, set + 0x18, 4);
    const float frames = g_cloth_live.load(std::memory_order_relaxed)
                             ? LiveClock::ClothScale(ClothDt())
                             : 30.0f / std::max(g_cloth_rate.load(std::memory_order_relaxed), kSlowest);
    if (g_cloth_calls.fetch_add(1, std::memory_order_relaxed) == 20000)
        host_log("Frame rate: cloth stiffness factor: constraint type %u, %.0f FPS: factor x%.3f", type,
                 double(g_cloth_live ? 1.0f / std::max(ClothDt(), 1e-4f) : 30.0f / frames), double(frames));
    const bool adapts = mode == 2 && !(substeps == 1 && a == 1.0f && b == 1.0f);
    if (adapts && type == 8) return float(iteration + 1) / float(substeps);
    if (adapts && (type == 5 || type == 10)) return substeps - 1 == iteration ? 1.0f : 0.0f;
    const float game = adapts ? std::pow(float(substeps) * a * b, g_cloth_exponent) : 1.0f;
    if (type == 5 || type == 8 || type == 10) return game;
    return game * frames;
}

// The character preview's turn (character creation and the Dream mirror; bbhost f659d6b1d): ChrMake_BG's update
// (0x1b07870) turns the model by a step from this table each frame the right stick is held, so at 60 FPS it turned
// twice as fast and at 120 four times. Three rows of zoom, turn, turn; the lea at 0x1b079ef is the table's one reader.
// Neither the FPS++ lists nor the Deltatime patch touch it, so Tick writes the six turn steps from the frame's time in
// both modes. The zoom column keeps the game's value (bbhost: scaled, its pace went wrong). BB_FRAMERATE_TURN=0: off.
constexpr std::size_t kTurnRead = 0x1b079ef, kTurnTable = 0x47349e0;
constexpr std::uint8_t kTurnReadCode[] = {0x4c, 0x8d, 0x3d, 0xea, 0xcf, 0xc2, 0x02}; // lea r15, [0x47349e0]
constexpr float kTurnGame[9] = {0.02f, 0.04f, 0.04f, 0.02f, 0.04f, 0.04f, 0.04f, 0.03f, 0.03f};
std::uint8_t* g_turn = nullptr; ///< the image while the turn follows the frame's time
bool g_turn_writable = false;

void InstallTurn(std::uint8_t* image, std::size_t size) {
    g_turn = nullptr;
    g_turn_writable = false;
    const char* state = "on: the turn steps by the frame's time (BB_FRAMERATE_TURN=0 off)";
    if (!Switch("BB_FRAMERATE_TURN", true)) state = "off (BB_FRAMERATE_TURN=0)";
    else if (size < kTurnTable + sizeof kTurnGame ||
             std::memcmp(image + kTurnRead, kTurnReadCode, sizeof kTurnReadCode) != 0 ||
             std::memcmp(image + kTurnTable, kTurnGame, sizeof kTurnGame) != 0)
        state = "NOT installed (not the game's code or steps)";
    else g_turn = image;
    host_log("Frame rate: character preview turn %s", state);
}

/// The turn steps for a frame of `dt` s. The table is in the image's read-only segment, which the loader protects again
/// after the install: its page is made writable at the first tick, as the other data sites' pages are.
void TickTurn(float dt) {
    if (!g_turn) return;
    if (!g_turn_writable && !Unlock(g_turn + kTurnTable, sizeof kTurnGame)) {
        host_log("Frame rate: the character preview's turn steps cannot be made writable; they stay the game's");
        g_turn = nullptr;
        return;
    }
    g_turn_writable = true;
    for (int i = 0; i < 9; ++i) {
        if (i % 3 == 0) continue; // zoom
        const float step = LiveClock::PreviewTurn(kTurnGame[i], dt);
        std::uint32_t bits;
        std::memcpy(&bits, &step, 4);
        __atomic_store_n(reinterpret_cast<std::uint32_t*>(g_turn + kTurnTable) + i, bits, __ATOMIC_RELAXED);
    }
}

bool InstallClothFactor(std::uint8_t* image, std::size_t size) {
    const char* v = std::getenv("BB_CLOTH_STIFFNESS");
    if (v && *v && std::strtof(v, nullptr) == 0.0f) {
        host_log("Frame rate: cloth stiffness factor off (BB_CLOTH_STIFFNESS=0)");
        return false;
    }
    // The start's Steady cloth (scripts/cloth.py, bbport.ini steady_cloth, on by default) already
    // eases the cloth above 30 FPS through its bend constraints (a jmp at +0x7387f4); both together
    // would ease it twice. The factor is used only when Steady cloth is off.
    if (size > kClothBend && image[kClothBend] == 0xe9) {
        host_log("Frame rate: cloth stiffness factor left out: Steady cloth already corrects the cloth for the frame rate");
        return false;
    }
    if (size < kClothExponent + 4 || std::memcmp(image + kClothFactor, kClothFactorCode, sizeof kClothFactorCode) != 0) {
        host_log("Frame rate: +0x%zx is not the expected code: cloth stiffness factor not installed", kClothFactor);
        return false;
    }
    std::memcpy(&g_cloth_exponent, image + kClothExponent, 4);
    if (!(g_cloth_exponent < 0.0f && g_cloth_exponent > -4.0f)) {
        host_log("Frame rate: cloth exponent %.3f unexpected: cloth stiffness factor not installed",
                 double(g_cloth_exponent));
        return false;
    }
    // jmp [rip + 0]; the handler's address (14 bytes, whole instructions; nothing jumps into them).
    std::uint8_t jump[14] = {0xff, 0x25, 0, 0, 0, 0};
    const auto target = reinterpret_cast<std::uint64_t>(&ClothStiffnessFactor);
    std::memcpy(jump + 6, &target, 8);
    if (!WriteCode(image + kClothFactor, jump, sizeof jump)) {
        host_log("Frame rate: cloth stiffness factor not installed (code not writable)");
        return false;
    }
    host_log("Frame rate: cloth stiffness factor on (BB_CLOTH_STIFFNESS=0 turns it off)");
    return true;
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    // Nightwatch: the Live FPS clock (live_clock.cpp, chosen by the start with the Deltatime patch)
    // runs the frame rate; the native sites and lists are for the FPS++ code, which is not applied.
    // Tick still counts the steps from the global step the clock writes (Steps, GameSeconds, LastDt).
    if (const char* live = std::getenv("BB_LIVE_FPS_ACTIVE"); live && !std::strcmp(live, "1")) {
        if (!image || size < kFrameTime + 4) return false;
        g_target = TargetRate(g_uncapped);
        g_image = image;
        g_follow = true;
        g_held = g_target;
        host_log("Frame rate: the Live FPS clock runs the frame rate (no native frame-rate sites)");
        InstallTurn(image, size);
        // #37: the Live path had no cloth hook, so above 30 FPS the cloth was solved stiffer (skirt hems
        // riding up into the legs). BB_CLOTH_FIX=0: off.
        const char* fix = std::getenv("BB_CLOTH_FIX");
        if (fix && fix[0] == '0') {
            host_log("Frame rate: cloth fix off (BB_CLOTH_FIX=0)");
        } else {
            if (size > kClothTimeSite && image[kClothTimeSite] == 0xe9) g_cloth_steady = image + kClothSteadyTime;
            g_cloth_live.store(true, std::memory_order_relaxed);
            if (!InstallClothFactor(image, size)) g_cloth_live.store(false, std::memory_order_relaxed);
            else host_log("Frame rate: cloth stiffness follows the Live FPS step, 60 x %s (BB_CLOTH_FIX=0 off)",
                          g_cloth_steady ? "the cloth's steady time" : "frame time");
        }
        return true;
    }
    if (!Switch("LANTERN_FRAMERATE", true)) {
        host_log("Frame rate: native frame rate off (Engine switches); the start's frame-rate patches are used");
        // They store the frame's step too: only the preview's turn follows it (g_follow stays off).
        if (size >= kFrameTime + 4 && StepsByFrame(image, size)) {
            g_image = image;
            g_follow = false;
            InstallTurn(image, size);
        }
        return false;
    }
    g_target = TargetRate(g_uncapped);
    if (!image || size < kFrameTime + 4) return false;
    if (!g_uncapped && g_target <= 30.0f) {
        host_log("Frame rate: the game's own 30 FPS");
        return false;
    }
    if (Switch("LANTERN_FRAMERATE_FROM_ENGINE", false)) ApplyLists(image, size);
    RestoreCharacterStep(image, size);
    if (std::memcmp(image + kFrameTimeCave, kFrameTimeCaveCode, sizeof kFrameTimeCaveCode) != 0) {
        host_log("Frame rate: the frame-time code is not in place; the game runs at its own 30 FPS");
        return false;
    }
    // Nightwatch: after the check above (Lantern writes them before it), so 0x535A908 is the live frame time.
    if (Switch("LANTERN_FRAMERATE_FRAME_TIME_LOADS", true)) ApplyFrameTimeSites(image, size);
    InstallTurn(image, size);
    g_follow = Switch("LANTERN_FRAMERATE_FOLLOW", true);
    int skipped = 0, held = 0, fixed = 0;
    std::vector<const Site*> all;
    for (const Site& s : kSites) all.push_back(&s);
    for (const Site& s : kPerSecondSites) all.push_back(&s);
    for (const Site* site : all) {
        const Site& s = *site;
        if (s.offset + 4 > size) { ++skipped; continue; }
        std::uint8_t* at = image + s.offset;
        if ((s.checked && std::memcmp(at - 4, s.prefix, 4) != 0) || !Plausible(s.kind, at)) {
            ++skipped;
            continue;
        }
        if (TargetKind(s.kind)) {
            if (g_uncapped) continue;
            if (!Store(at, Value(s.kind, g_target))) { ++skipped; continue; }
            ++fixed;
            continue;
        }
        if (s.kind == SiteKind::TargetStep) {
            if (!Store(at, Value(s.kind, g_target))) { ++skipped; continue; }
            ++held;
            continue;
        }
        (CodeKind(s.kind) && s.code ? g_code : g_data).push_back(&s);
    }
    g_image = image;
    for (const Site* s : g_code) Store(image + s->offset, Value(s->kind, g_target));
    for (const Site* s : g_data) Store(image + s->offset, Value(s->kind, g_target));
    g_code_rate = g_target;
    g_held = g_target;
    g_cloth_rate.store(g_target, std::memory_order_relaxed);
    InstallClothFactor(image, size);
    host_log("Frame rate: native at %.0f FPS%s: %zu code, %zu data, %d target and %d fixed sites (%d left as they were); "
             "%s",
             double(g_target), g_uncapped ? " (uncapped limit)" : "", g_code.size(), g_data.size(), fixed, held, skipped,
             g_follow ? "steps follow the frame rate the game holds" : "steps fixed at the target");
    return true;
}

namespace {
std::atomic<std::uint64_t> g_steps{0};
std::atomic<double> g_game_seconds{0.0};
std::atomic<float> g_last_dt{0.0f};
}

std::uint64_t Steps() { return g_steps.load(std::memory_order_relaxed); }
double GameSeconds() { return g_game_seconds.load(std::memory_order_relaxed); }
bool StepsByFrame(const std::uint8_t* image, std::size_t size) {
    constexpr std::size_t at = 0x2018e3d;
    constexpr std::uint8_t game[] = {0x48, 0x8d, 0x05, 0xcc, 0x76, 0x52, 0x03}; // lea rax, [0x5540510]
    return image && size >= at + sizeof game && std::memcmp(image + at, game, sizeof game) != 0;
}
float LastDt() { return g_last_dt.load(std::memory_order_relaxed); }

void Tick() {
    if (!g_image) return;
    float frame;
    std::memcpy(&frame, g_image + kFrameTime, 4);
    if (!(frame > 0.0f) || !std::isfinite(frame)) return;
    TickTurn(frame);
    if (!g_follow) return;
    g_steps.fetch_add(1, std::memory_order_relaxed);
    g_game_seconds.store(g_game_seconds.load(std::memory_order_relaxed) + double(frame), std::memory_order_relaxed);
    g_last_dt.store(frame, std::memory_order_relaxed);
    const float rate = std::clamp(1.0f / frame, kSlowest, g_target);
    g_held = g_held + (rate - g_held) * 0.05f;
    g_shown.store(g_held, std::memory_order_relaxed);
    g_cloth_rate.store(g_held, std::memory_order_relaxed);
    if (!g_data_writable) {
        if (!MakeDataWritable()) {
            host_log("Frame rate: the data sites cannot be made writable; they stay at %.0f FPS", double(g_target));
            g_data.clear();
        }
        g_data_writable = true;
    }
    for (const Site* s : g_data) {
        const std::uint32_t bits = Value(s->kind, rate);
        __atomic_store_n(reinterpret_cast<std::uint32_t*>(g_image + s->offset), bits, __ATOMIC_RELAXED);
    }
    if (g_code.empty()) return;
    const float wanted = Rounded(g_held);
    const bool up = wanted > g_code_rate;
    const bool stall = g_held < kSlowest + 2.0f;
    if (std::fabs(wanted - g_code_rate) > g_code_rate * kDrift && (up || !stall)) {
        if (++g_drift_frames >= (up ? kRiseFrames : kSettleFrames)) {
            ++g_adjustments;
            if (g_adjustments <= 20 || g_adjustments % 50 == 0)
                host_log("Frame rate: the game holds %.0f FPS (target %.0f): steps set for %.0f (%d changes so far)",
                         double(g_held), double(g_target), double(wanted), g_adjustments);
            WriteCodeSites(wanted);
            g_drift_frames = 0;
        }
    } else {
        g_drift_frames = 0;
    }
}

float HeldRate() {
    return g_shown.load(std::memory_order_relaxed);
}
}
