// SPDX-License-Identifier: GPL-3.0-or-later
// Visual effects that count updates instead of time. The effect manager's update (0x22ff340) runs every frame, and
// nothing below it leaves out a step of 0 (0x23053c0 job -> 0x284ff30 effect -> 0x284df80 node -> 0x284e6b0
// emitter), so with the Live clock's effect steps (SfxStep: 0, 1/60 at 120 FPS) these run 60 / 120 times a second:
//  - an emitter whose interval is under a frame emits on every update (0x284eb2d: next = now + interval);
//  - the wobble motions draw a new direction every N calls (0x2a89d10, 0x2a8e430);
//  - an effect's light moves its flicker on by a fixed amount a call (0xf1e660, +0x30).
//
// BB_SFX_PACE (off by default): `1` all three at 30's pace, or a list of `emit`, `wobble`, `light`. Only this PC's
// picture: an emitter that also fires an event (0x2854280, its state's +0x98) keeps the game's own pace.
// BB_SFX_COUNT=1: the counts a second per effect id, every 8 s. `sweep`: also turns the live target through 30, 60,
// 120 and then 60 and 120 with the pace on, 8 s each, in the place the player stands (diagnostics). `sweep,ID`: puts
// weapon ID in the right hand first and presses R1 three times in each phase (weapon trails).
//
// The places and the idea of holding them to 30 a second are BB Vulkan's (lapothecary 45c722499, 87f9e12b8, GPL);
// the emitters' rule (engine/effect_pace_rules.h) and the counter are ours.
#include "bbport_effect_pace.h"

#include "bbport_env.h"
#include "bbport_settings.h"
#include "engine/effect_pace_rules.h"
#include "engine/live_clock.h"
#include "party/coop_hooks.h"
#include "party/game_state.h"
#include "party/world_warper_rules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" void runtime_pad_director_press(std::uint32_t buttons); // src/runtime_pad.c

namespace BbEffectPace {
namespace {

using coop::u64;
using coop::u8;
using u32 = std::uint32_t;
using Clock = std::chrono::steady_clock;

template <class T>
T Load(u64 at) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(at)), sizeof(T));
    return v;
}
template <class T>
void Store(u64 at, T v) {
    std::memcpy(reinterpret_cast<void*>(static_cast<std::uintptr_t>(at)), &v, sizeof(T));
}

constexpr u64 kManagerUpdate = 0x22ff340, kPreroll = 0x28500e0, kEffectUpdate = 0x284ff30, kEmitter = 0x284e6b0;
constexpr u64 kEvent = 0x2854280, kWobbleA = 0x2a89d10, kWobbleB = 0x2a8e430, kLight = 0xf1e660, kDraw = 0x28bcf50;
constexpr u64 kWobbleABase = 0x2a866f0, kWobbleBBase = 0x2a8bfd0; // the motion each wobble runs before it counts
constexpr u64 kRibbonType = 0x52e3620, kParticleType = 0x52eb1d0, kSparkType = 0x52eb120;
constexpr u64 kWorldChrMan = 0x553e878; // +0x60 the player (party_bullet_debug.cpp)
// An effect: +0 its id, +8 its speed. A node: +0x58 its effect, +0x7c its time; an emitter's +0xbc particles asked
// for, +0xd0 its states {count, state -> description, descriptions of 0xa0 bytes}, +0xd8 the state it is in, +0xe0
// emissions, +0xe4 the next one's time, +0xf0 the interval.
constexpr u64 kNodeEffect = 0x58, kNodeTime = 0x7c, kNodeAsked = 0xbc, kNodeStates = 0xd0, kNodeState = 0xd8;
constexpr u64 kNodeEmissions = 0xe0, kNodeNext = 0xe4, kNodeInterval = 0xf0;
constexpr u32 kEmitting = 1; // what the emitter's update returns while it goes on

enum Part : int { kPaceEmit = 1, kPaceWobble = 2, kPaceLight = 4 };
std::atomic<int> g_pace{0};
std::atomic<bool> g_between{false}; // this frame does not close a whole 1/30 s
std::atomic<bool> g_short{false};   // the frame is shorter than 1/30 s
bool g_counting = false, g_sweep = false;
u32 g_weapon = 0; // the sweep's weapon, 0: no swings
thread_local int t_preroll = 0; // an effect's warm-up runs its own fixed steps at any frame rate

// ---- The counter ----
enum Count : int { kUpdates, kZero, kNodes, kClusters, kAsked, kEvents, kWobbles, kRolls, kLights, kFlickers, kPoints, kSpawned, kCounts };
constexpr const char* kNames[kCounts] = {"updates", "zero", "nodes", "clusters", "asked", "events", "wobble", "rolls",
                                         "light", "flicker", "points", "particles"};
struct Row {
    std::atomic<u32> id{0};
    std::array<std::atomic<std::uint64_t>, kCounts> n{};
};
constexpr std::size_t kRows = 1024;
Row g_rows[kRows];
std::atomic<bool> g_open{false}; // counting now
std::atomic<u64> g_event_logged{0};

void Add(u64 effect, Count what, std::uint64_t by = 1) {
    if (!by || !effect || !g_open.load(std::memory_order_relaxed)) return;
    const u32 id = Load<u32>(effect);
    if (!id) return;
    std::size_t at = (id * 2654435761u) >> 22;
    for (std::size_t k = 0; k < 16; ++k, at = (at + 1) % kRows) {
        u32 have = g_rows[at].id.load(std::memory_order_relaxed);
        if (have == 0 && g_rows[at].id.compare_exchange_strong(have, id, std::memory_order_relaxed)) have = id;
        if (have != id) continue;
        g_rows[at].n[what].fetch_add(by, std::memory_order_relaxed);
        return;
    }
}

void Print(const char* phase, double seconds) {
    if (!(seconds > 0.0)) return;
    double total[kCounts] = {};
    for (Row& row : g_rows) {
        const u32 id = row.id.load(std::memory_order_relaxed);
        if (!id) continue;
        char line[400];
        int at = std::snprintf(line, sizeof line, "Effect count: %s: effect %u", phase, id);
        for (int i = 0; i < kCounts; ++i) {
            const double per = double(row.n[i].exchange(0, std::memory_order_relaxed)) / seconds;
            total[i] += per;
            if (per > 0.0 && at < int(sizeof line)) at += std::snprintf(line + at, sizeof line - at, " %s %.1f", kNames[i], per);
        }
        if (at < int(sizeof line) && std::strstr(line, " updates ")) std::printf("%s\n", line);
    }
    std::printf("Effect count: %s: total a second over %.1f s:", phase, seconds);
    for (int i = 0; i < kCounts; ++i) std::printf(" %s %.1f", kNames[i], total[i]);
    std::printf("\n");
    std::fflush(stdout);
}

struct Phase {
    const char* name;
    int fps;
    bool pace;
};
constexpr Phase kSweep[] = {{"30", 30, false}, {"60", 60, false}, {"120", 120, false}, {"60 paced", 60, true}, {"120 paced", 120, true}};
/// R1 for 0.2 s at 2, 3.1 and 4.2 s of a phase.
void Swing(double t) {
    static bool down = false;
    bool want = false;
    for (const double at : {2.0, 3.1, 4.2}) want = want || (t >= at && t < at + 0.2);
    if (want != down) runtime_pad_director_press(want ? 0x800u : 0u);
    down = want;
}

constexpr double kPhaseSeconds = 8.0, kSettle = 1.5;

/// Main thread, before the effects' update: turns the sweep and prints a phase that ended.
void CountTick() {
    static Clock::time_point since{}, opened{};
    static int phase = -1;
    static std::uint64_t steps = 0;
    const u64 slot = coop::Guest(kWorldChrMan);
    const u64 world = slot ? Load<u64>(slot) : 0;
    const auto now = Clock::now();
    if (!world || !Load<u64>(world + 0x60)) { // no player: a title or a load
        g_open.store(false, std::memory_order_relaxed);
        since = {};
        phase = -1;
        return;
    }
    if (since == Clock::time_point{}) since = now + std::chrono::seconds(2);
    const double t = std::chrono::duration<double>(now - since).count();
    if (t < 0.0) return;
    const int at = int(t / kPhaseSeconds);
    if (at != phase) {
        if (g_open.exchange(false, std::memory_order_relaxed)) {
            const Phase& p = kSweep[phase % int(std::size(kSweep))];
            const double seconds = std::chrono::duration<double>(now - opened).count();
            char name[64];
            std::snprintf(name, sizeof name, "%s (%.1f frames a second)", g_sweep ? p.name : "now",
                          double(BbEngine::LiveClock::Steps() - steps) / seconds);
            Print(name, seconds);
        }
        phase = at;
        if (g_weapon && phase == 0)
            std::printf("Effect count: weapon %u in the right hand: %s\n", g_weapon,
                        coop::EquipSlotItem(coop::warper::kSlotRight1, coop::kItemWeapon, g_weapon) ? "ok" : "FAILED");
        if (g_sweep) {
            const Phase& p = kSweep[phase % int(std::size(kSweep))];
            BbSettings::Get().target_fps = p.fps;
            g_pace.store(p.pace ? kPaceEmit | kPaceWobble | kPaceLight : 0, std::memory_order_relaxed);
        }
        return;
    }
    if (g_weapon) Swing(t - at * kPhaseSeconds);
    if (!g_open.load(std::memory_order_relaxed) && t - at * kPhaseSeconds >= kSettle) {
        for (Row& row : g_rows)
            for (auto& n : row.n) n.store(0, std::memory_order_relaxed);
        opened = now;
        steps = BbEngine::LiveClock::Steps();
        g_open.store(true, std::memory_order_relaxed);
    }
}

// ---- The hooks ----
using ManagerFn = void(BB_COOP_SYSV*)(u64 manager, float step);
using PrerollFn = u64(BB_COOP_SYSV*)(u64 effect, u32 steps, u32 heap, float step);
using EffectFn = u64(BB_COOP_SYSV*)(u64 effect, u64 context, float step);
using EmitterFn = u32(BB_COOP_SYSV*)(u64 node, u64 manager, u64 context);
using MotionFn = void(BB_COOP_SYSV*)(u64 motion, u64 node, u64 step, u64 local);
using LightFn = void(BB_COOP_SYSV*)(u64 light, u64 params, u64 context);
using DrawFn = void(BB_COOP_SYSV*)(u64 record, u64 item);
ManagerFn g_manager = nullptr;
PrerollFn g_preroll = nullptr;
EffectFn g_effect = nullptr;
EmitterFn g_emitter = nullptr;
MotionFn g_wobble_a = nullptr, g_wobble_b = nullptr;
LightFn g_light = nullptr;
DrawFn g_draw = nullptr;

bool Paced(int part) { return (g_pace.load(std::memory_order_relaxed) & part) && !t_preroll; }
bool Held(int part) { return Paced(part) && g_between.load(std::memory_order_relaxed); }

void BB_COOP_SYSV ManagerUpdate(u64 manager, float step) {
    g_short.store(BbEngine::LiveClock::Active() && ShortFrame(BbEngine::LiveClock::LastDt()), std::memory_order_relaxed);
    g_between.store(!BbEngine::LiveClock::WholeStep30Exact(), std::memory_order_relaxed);
    if (g_counting) CountTick();
    g_manager(manager, step);
}

u64 BB_COOP_SYSV Preroll(u64 effect, u32 steps, u32 heap, float step) {
    ++t_preroll;
    const u64 r = g_preroll(effect, steps, heap, step);
    --t_preroll;
    return r;
}

u64 BB_COOP_SYSV EffectUpdate(u64 effect, u64 context, float step) {
    Add(effect, kUpdates);
    if (step == 0.0f) Add(effect, kZero);
    return g_effect(effect, context, step);
}

/// The description of the state the emitter is in; 0 when it has none.
u64 Description(u64 node) {
    const u64 states = Load<u64>(node + kNodeStates);
    if (!states) return 0;
    const u64 map = Load<u64>(states + 8), all = Load<u64>(states + 0x10);
    if (!map || !all) return 0;
    const u32 at = Load<u32>(map + 4ull * Load<u32>(node + kNodeState));
    return at < Load<u64>(states) ? all + 0xa0ull * at : 0;
}

u32 BB_COOP_SYSV Emitter(u64 node, u64 manager, u64 context) {
    const u32 before = Load<u32>(node + kNodeEmissions);
    const std::int32_t asked = Load<std::int32_t>(node + kNodeAsked);
    const u32 state = g_emitter(node, manager, context);
    if (state != kEmitting || Load<u32>(node + kNodeEmissions) == before) return state;
    const float now = Load<float>(node + kNodeTime), interval = Load<float>(node + kNodeInterval);
    if (Load<float>(node + kNodeNext) != now + interval) return state; // it emitted no more: another branch
    const u64 description = Description(node);
    if (!description) return state;
    const u64 effect = Load<u64>(node + kNodeEffect);
    if (g_counting && !t_preroll) {
        Add(effect, Load<u32>(description + 4) & 2 ? kNodes : kClusters);
        const std::int32_t more = Load<std::int32_t>(node + kNodeAsked) - asked;
        if (more > 0) Add(effect, kAsked, std::uint64_t(more));
    }
    if (Paced(kPaceEmit) && g_short.load(std::memory_order_relaxed) && !Load<u64>(description + 0x98))
        Store<float>(node + kNodeNext, NextEmission(now, interval, effect ? Load<float>(effect + 8) : 1.0f));
    return state;
}

void BB_COOP_SYSV Event(u64 manager, u64 node, u64 action, u64, u64, u64) {
    const u64 effect = node ? Load<u64>(node + kNodeEffect) : 0;
    Add(effect, kEvents);
    // Who hears an effect's events, and which: the first 24, to tell sounds from game state.
    if (g_event_logged.load(std::memory_order_relaxed) >= 24 || g_event_logged.fetch_add(1) >= 24) return;
    const u64 base = reinterpret_cast<u64>(coop::Image());
    std::printf("Effect count: event %u from effect %u, heard by", u32(action), effect ? Load<u32>(effect) : 0);
    for (u64 at = Load<u64>(manager + 0x18), end = Load<u64>(manager + 0x20); at && at < end; at += 8) {
        const u64 listener = Load<u64>(at);
        const u64 table = listener ? Load<u64>(listener) : 0;
        std::printf(" +0x%llx", table ? (unsigned long long)(Load<u64>(table + 0x10) - base) : 0ull);
    }
    std::printf("\n");
}

/// On a frame between two whole steps a wobble only moves on (the motion it is built on), as it does between draws.
void Wobble(MotionFn game, u64 base, u64 counter, u64 motion, u64 node, u64 step, u64 local) {
    if (Held(kPaceWobble)) return reinterpret_cast<MotionFn>(coop::Guest(base))(motion, node, step, local);
    if (g_counting && !t_preroll) {
        const u64 effect = Load<u64>(node + kNodeEffect);
        Add(effect, kWobbles);
        if (Load<u32>(motion + counter) + 1 >= Load<u32>(motion + counter - 4)) Add(effect, kRolls);
    }
    game(motion, node, step, local);
}
void BB_COOP_SYSV WobbleA(u64 motion, u64 node, u64 step, u64 local) { Wobble(g_wobble_a, kWobbleABase, 0x6c, motion, node, step, local); }
void BB_COOP_SYSV WobbleB(u64 motion, u64 node, u64 step, u64 local) { Wobble(g_wobble_b, kWobbleBBase, 0x7c, motion, node, step, local); }

/// A flicker is one that shows when it moves (+0x80) by some amount (+0x88 / +0x8c / +0x90, the three directions).
void CountLight(u64 light) {
    const u64 effect = Load<u64>(Load<u64>(light + 8) + kNodeEffect);
    Add(effect, kLights);
    const float most = std::max({Load<float>(light + 0x88), Load<float>(light + 0x8c), Load<float>(light + 0x90)});
    if (Load<float>(light + 0x80) != 0.0f && most > 0.0f) Add(effect, kFlickers);
}

/// Between two whole steps the flicker (+0x30, moved by +0x80 x the light's age a call) stands still; the rest of the
/// light goes on every frame.
void BB_COOP_SYSV Light(u64 light, u64 params, u64 context) {
    if (!Held(kPaceLight)) {
        if (g_counting && !t_preroll && Load<u32>(light + 0x7c) && Load<u64>(light + 0x28))
            CountLight(light);
        return g_light(light, params, context);
    }
    const u32 rate = Load<u32>(light + 0x80);
    Store<float>(light + 0x80, 0.0f);
    g_light(light, params, context);
    Store<u32>(light + 0x80, rate);
}

/// Counts only: a trail's new points and the particles a system makes.
void BB_COOP_SYSV Draw(u64 record, u64 item) {
    const u64 type = Load<u64>(record + 8), node = Load<u64>(record + 0x10);
    if (t_preroll || !type || !node || !g_open.load(std::memory_order_relaxed)) return g_draw(record, item);
    const u64 effect = Load<u64>(node + kNodeEffect);
    const u64 table = Load<u64>(type) - reinterpret_cast<u64>(coop::Image());
    if (table == kRibbonType) {
        const u32 last = Load<u32>(type + 0x20);
        g_draw(record, item);
        if (Load<u32>(type + 0x20) != last) Add(effect, kPoints);
        return;
    }
    g_draw(record, item);
    if (table == kParticleType || table == kSparkType) {
        const std::int32_t made = Load<std::int32_t>(type + 0x6b0 + 0x3878);
        if (made > 0) Add(effect, kSpawned, std::uint64_t(made));
    }
}

/// The game's entry: push rbp; mov rbp, rsp; push r15, r14, r13, r12, rbx; sub rsp, ...
bool Replace(u64 at, std::initializer_list<u8> frame, const void* ours, void** game, const char* name) {
    std::vector<u8> code{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48};
    code.insert(code.end(), frame);
    return coop::ReplacePrologue(at, code.data(), code.size(), ours, game, name);
}
template <class F>
bool Replace(u64 at, std::initializer_list<u8> frame, F ours, F* game, const char* name) {
    return Replace(at, frame, reinterpret_cast<const void*>(ours), reinterpret_cast<void**>(game), name);
}

int Parts(const char* v) {
    if (!v || !*v || bbenv::IsOffWord(v)) return 0;
    int parts = (std::strstr(v, "emit") ? kPaceEmit : 0) | (std::strstr(v, "wobble") ? kPaceWobble : 0) |
                (std::strstr(v, "light") ? kPaceLight : 0);
    return parts ? parts : kPaceEmit | kPaceWobble | kPaceLight;
}

} // namespace

void Install() {
    const char* count = std::getenv("BB_SFX_COUNT");
    const int want = Parts(std::getenv("BB_SFX_PACE"));
    const bool live = BbEngine::LiveClock::Active();
    const bool counting = count && *count && !bbenv::IsOffWord(count);
    if (!counting && !want) return;
    if (!live) {
        std::printf("Effect pace: off (it needs the Live clock)\n");
        return;
    }
    // Everything rests on these two: whether the frame closes a whole step, and which steps are a warm-up.
    if (!Replace(kManagerUpdate, {0x81, 0xec, 0x28, 0x5a, 0x00, 0x00}, &ManagerUpdate, &g_manager, "hifps: effect update") ||
        !Replace(kPreroll, {0x81, 0xec, 0xa8, 0x00, 0x00, 0x00}, &Preroll, &g_preroll, "hifps: effect warm-up")) {
        std::printf("Effect pace: NOT installed (other code)\n");
        return;
    }
    const int all = counting ? kPaceEmit | kPaceWobble | kPaceLight : want;
    int have = 0;
    if ((all & kPaceEmit) && Replace(kEmitter, {0x83, 0xec, 0x48}, &Emitter, &g_emitter, "hifps: effect emitters")) have |= kPaceEmit;
    if (all & kPaceWobble) {
        const bool a = Replace(kWobbleA, {0x83, 0xec, 0x78}, &WobbleA, &g_wobble_a, "hifps: effect wobble A");
        const bool b = Replace(kWobbleB, {0x83, 0xec, 0x78}, &WobbleB, &g_wobble_b, "hifps: effect wobble B");
        if (a || b) have |= kPaceWobble;
    }
    if ((all & kPaceLight) && Replace(kLight, {0x81, 0xec, 0x58, 0x01, 0x00, 0x00}, &Light, &g_light, "hifps: effect light flicker"))
        have |= kPaceLight;
    if (counting) {
        Replace(kEffectUpdate, {0x83, 0xec, 0x18}, &EffectUpdate, &g_effect, "hifps: effect count (log)");
        Replace(kDraw, {0x83, 0xec, 0x68}, &Draw, &g_draw, "hifps: effect particles (log)");
        coop::HookPrologue(kEvent, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18},
                           &Event, "hifps: effect events (log)");
        g_sweep = std::strncmp(count, "sweep", 5) == 0;
        if (g_sweep && count[5] == ',') g_weapon = u32(std::strtoul(count + 6, nullptr, 10));
        g_counting = true;
    }
    g_pace.store(want & have);
    std::printf("Effect pace: at 30's pace: emitters %s, wobble %s, light flicker %s (BB_SFX_PACE); count %s (BB_SFX_COUNT)\n",
                want & have & kPaceEmit ? "on" : "off", want & have & kPaceWobble ? "on" : "off",
                want & have & kPaceLight ? "on" : "off", g_sweep ? "sweep" : g_counting ? "on" : "off");
    std::fflush(stdout);
}

} // namespace BbEffectPace
