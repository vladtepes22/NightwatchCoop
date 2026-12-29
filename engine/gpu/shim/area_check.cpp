// SPDX-License-Identifier: GPL-3.0-or-later
// The area check: see area_check.h. The game calls are the world warper's (party/world_warper.cpp): lamp warp,
// the chr's own warp (vtable +0x5F8), ForceDead, the event flags; its pad director presses the buttons.
#include "area_check.h"
#include "area_check_rules.h"
#include "bbport_compile_progress.h"
#include "bbport_game_menu.h"
#include "bbport_toggles.h"
#include "party/coop_hooks.h"
#include "party/game_state.h"
#include "party/party_b2.h"
#include "party/party_balance.h"
#include "party/party_director.h"
#include "party/party_enemy_census.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" void runtime_pad_director_press(std::uint32_t buttons);        // src/runtime_pad.c
extern "C" void runtime_pad_director_sticks(int lx, int ly, int rx, int ry); // src/runtime_pad.c
extern "C" void runtime_file_io_stats(std::uint64_t* opens, std::uint64_t* reads, std::uint64_t* bytes,
                                      std::uint64_t* read_ns);            // src/runtime_file.c
namespace Vulkan {
extern std::atomic<std::uint32_t> g_bb_compiles_total;                    // vk_pipeline_cache.cpp
}
[[noreturn]] void BbHardExit(int code);                                       // shim/bbgpu.cpp

namespace coop::areacheck {
namespace {

using u32 = std::uint32_t;

constexpr u64 kLampWarp = 0x13cdf30;      // void (u32 ReturnPointParam id): lamp / headstone warp
constexpr u64 kSetDisable = 0x18c6390;    // ChrIns_SetDisable(chr, on): not drawn, no AI (party_balance.cpp)
constexpr u64 kEventFlagMan = 0x553b100;  // singleton slot
constexpr u64 kSetFlagValue = 0x13d0060;  // (man, first, bits, value)
constexpr u32 kPadCross = 0x4000;
constexpr u32 kPadR3 = 0x4;               // lock-on; with no target the camera turns back behind the player
constexpr double kPressEvery = 0.35;      // the title: as the party's AutoContinue presses it
constexpr double kPressHold = 0.15;
constexpr double kFirstWorld = 2.0;       // in the world before the first travel
constexpr double kArrived = 1.0;          // after a load, before the player is put at the view (a placement the travel's
                                          // own spawn undoes is seen in the settle and made again)
constexpr int kMaxRewarps = 5;            // placements again in a settle before the window is left to count it

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char b[700];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::printf("[area-check] %s\n", b);
    std::fflush(stdout);
}

double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double QpcMs() {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / freq;
}

enum class Stage { Title, Next, WaitLoad, Arrive, Settle, Window, Finish };

struct State {
    Options opt;
    bool on = false;
    Stage stage = Stage::Title;
    std::vector<int> route;      // place indexes, all passes
    std::size_t idx = 0;
    int place = -1;
    double start_at = 0, at = 0, stage_at = 0, steady_since = 0, press_until = 0, last_tick = 0;
    float view[4] = {};
    bool has_view = false;
    float window_pos[3] = {};
    double window_qpc = 0;
    double check_at = 0;         // the settle's next at-view check
    SettleRule settle;
    SettleSample settle_from;
    int rewarps = 0;
    std::vector<double> frames;  // the window's tick intervals (ms)
    const char* invalid = nullptr;
    int done = 0, valid = 0, skipped = 0;
} g;

bool Steady(const GameSnapshot& s) {
    return s.world_up && !s.loading;
}

/// The player's live position (the physics module's, as balance::ChrPosition reads every chr): chr +0xC0 is not
/// it (it kept the travel's spot through every warp in the headless check, 1 Dec).
bool PlayerPos(u64 player, float out[3]) {
    return player && balance::ChrPosition(player, out);
}

/// The game's own in-world warp of the local player (b2::LocalChrWarp, 0x154B110): the bare chr warp vfunc +0x5F8
/// left the player where the travel put it (headless check, 1 Dec), and this one also moves the camera, the ground
/// state and the map's draw groups with the player, which a GPU benchmark needs.
bool PlacePlayer(u64 player, const float pos3[3], float yaw) {
    alignas(16) float pos[4] = {pos3[0], pos3[1], pos3[2], 1.0f};
    alignas(16) float rot[4] = {0, yaw, 0, 0};
    return player && b2::LocalChrWarp(player, pos, rot, "area check");
}

template <typename T>
T Field(u64 base, u64 off, T fallback = T{}) {
    T v = fallback;
    if (base) SafeGet(base + off, &v);
    return v;
}

void KeepAlive(u64 player) {
    const u64 dm = Field<u64>(Field<u64>(player, 0x3b0), 0x20);
    if (!dm) return;
    const int hp = Field<int>(dm, 0xf8, -1), max = Field<int>(dm, 0xfc, -1);
    if (hp > 0 && max > 0 && hp < max) SafeWrite(dm + 0xf8, &max, 4);
}

/// Switches off the loaded enemies within kQuietRadius of `at` with the game's own ChrIns_SetDisable (not drawn, no
/// AI), as bbhost's probe does with the Lua "disable character" call: the same scene on both engines, and nothing
/// dies (no death effects, no drops). Bosses are left: they stand behind their fog walls.
int Quiet(const float at[3]) {
    int n = 0;
    for (const auto& e : balance::LoadedEnemies()) {
        if (!e.alive || !e.have_pos || !e.chr || EnemyIsBossEntity(e.entity)) continue;
        const float dx = e.pos[0] - at[0], dy = e.pos[1] - at[1], dz = e.pos[2] - at[2];
        if (dx * dx + dy * dy + dz * dz > kQuietRadius * kQuietRadius) continue;
        reinterpret_cast<void(BB_COOP_SYSV*)(u64, std::uint8_t)>(Guest(kSetDisable))(e.chr, 1);
        ++n;
    }
    return n;
}

void SetFlag(u32 flag) {
    u64 man = 0;
    if (!flag || !SafeGet(Guest(kEventFlagMan), &man) || !man) return;
    reinterpret_cast<void(BB_COOP_SYSV*)(u64, u32, u32, u32)>(Guest(kSetFlagValue))(man, flag, 1, 1);
}

void Press(u32 buttons, double now, double hold) {
    runtime_pad_director_press(buttons);
    g.press_until = now + hold;
}

SettleSample Sample(double now) {
    SettleSample s;
    s.t = now;
    s.frame_ms = g.last_tick > 0 ? (now - g.last_tick) * 1000.0 : 0.0;
    s.compiles = BbCompileProgress::created_total.load(std::memory_order_relaxed) +
                 Vulkan::g_bb_compiles_total.load(std::memory_order_relaxed);
    s.compiling = BbCompileProgress::async_pending.load(std::memory_order_relaxed);
    u64 opens = 0, reads = 0, bytes = 0, ns = 0;
    runtime_file_io_stats(&opens, &reads, &bytes, &ns);
    s.read = bytes;
    s.images = BbStats::images_registered.load(std::memory_order_relaxed);
    return s;
}

void StartSettle(double now) {
    g.stage_at = now;
    g.last_tick = 0;
    g.settle.Start(now, g.opt.settle, g.opt.quiet);
    g.settle_from = Sample(now);
}

void Skip(double now, const char* why) {
    Log("skip %s pass %zu: %s", kPlaces[g.place].id, (g.idx - 1) / g.opt.places.size() + 1, why);
    ++g.skipped;
    g.stage = Stage::Next;
    g.at = now + 1.0;
}

void EndWindow(const GameSnapshot& s, double now) {
    const double end_qpc = QpcMs();
    const Summary m = Summarize(g.frames);
    float pos[3] = {};
    PlayerPos(s.player, pos);
    const bool ok = g.invalid == nullptr;
    const std::size_t pass = (g.idx - 1) / g.opt.places.size() + 1;
    Log("window %s pass %zu begin_qpc_ms %.1f end_qpc_ms %.1f frames %zu fps %.1f p50_ms %.2f p99_ms %.2f "
        "low1_fps %.1f low01_fps %.1f max_ms %.1f valid %d reason %s pos %.2f %.2f %.2f",
        kPlaces[g.place].id, pass, g.window_qpc, end_qpc, m.frames, m.fps, m.p50_ms, m.p99_ms, m.low1_fps,
        m.low01_fps, m.max_ms, ok ? 1 : 0, ok ? "-" : g.invalid, pos[0], pos[1], pos[2]);
    ++g.done;
    if (ok) ++g.valid;
    g.stage = Stage::Next;
    g.at = now;
}

void TickImpl(double now) {
    if (g.press_until > 0 && now >= g.press_until) {
        runtime_pad_director_press(0);
        g.press_until = 0;
    }
    const GameSnapshot s = ReadGameState(false);
    if (s.player && Steady(s) && g.stage >= Stage::Arrive && g.stage <= Stage::Window) KeepAlive(s.player);
    switch (g.stage) {
    case Stage::Title: {
        if (Steady(s)) {
            if (g.steady_since == 0) g.steady_since = now;
            if (now - g.steady_since >= kFirstWorld) {
                Log("in the world: %zu windows to measure (settle at most %.0f s, quiet %.0f s, window %.0f s)",
                    g.route.size(), g.opt.settle, g.opt.quiet, g.opt.window);
                g.stage = Stage::Next;
                g.at = now;
            }
            return;
        }
        g.steady_since = 0;
        if (s.world_up || s.loading) return;  // loading the save
        const auto ms = static_cast<std::int64_t>(now * 1000.0);
        const std::int64_t cont = BbGameMenu::TextSeenMs("Continue"), fresh = BbGameMenu::TextSeenMs("New Game");
        if (BbGameMenu::TextSeenMs("brightness") > 0 || (fresh > 0 && cont == 0 && ms - fresh >= 1000)) {
            Log("FAILED: the title has no Continue: the area check needs a save with a character");
            g.stage = Stage::Finish;
            g.at = now + 2.0;
            return;
        }
        // Cross until the save is continued (the press-any-button screen, then Continue), never while the menu
        // shows New Game without Continue (a Cross there would start a new game).
        if (!(fresh > 0 && cont == 0) && g.press_until == 0 && now - g.at >= kPressEvery) {
            g.at = now;
            Press(kPadCross, now, kPressHold);
        }
        if (now - g.start_at > 300.0) {
            Log("FAILED: no world within 300 s of the start");
            g.stage = Stage::Finish;
            g.at = now + 2.0;
        }
        return;
    }
    case Stage::Next: {
        if (now < g.at || !Steady(s)) return;
        if (g.idx >= g.route.size()) {
            Log("finished: %d windows, %d valid, %d places skipped", g.done, g.valid, g.skipped);
            g.stage = Stage::Finish;
            g.at = now + 1.0;  // the last window's frames reach the capture
            return;
        }
        g.place = g.route[g.idx++];
        const Place& p = kPlaces[g.place];
        for (u32 f : p.flags) SetFlag(f);
        if (p.return_point == 0) {  // no travel: measure where the continued save stands
            Log("at the save's spot %s (%s): no travel", p.id, p.name);
            g.stage = Stage::Arrive;
            g.stage_at = now;
            g.steady_since = 0;
            return;
        }
        Log("travel %s (%s): lamp %u", p.id, p.name, p.return_point);
        reinterpret_cast<void(BB_COOP_SYSV*)(u32)>(Guest(kLampWarp))(p.return_point);
        g.stage = Stage::WaitLoad;
        g.stage_at = now;
        return;
    }
    case Stage::WaitLoad:
        if (!Steady(s)) {
            g.stage = Stage::Arrive;
            g.stage_at = now;
            g.steady_since = 0;
        } else if (now - g.stage_at > 25.0) {
            Skip(now, "no loading screen within 25 s of the travel");
        }
        return;
    case Stage::Arrive: {
        if (!Steady(s)) {
            g.steady_since = 0;
            if (now - g.stage_at > 240.0) {
                Log("FAILED: still loading 240 s after the travel to %s", kPlaces[g.place].id);
                g.stage = Stage::Finish;
                g.at = now;
            }
            return;
        }
        if (g.steady_since == 0) g.steady_since = now;
        if (now - g.steady_since < kArrived) return;
        const Place& p = kPlaces[g.place];
        g.has_view = View(p, g.view);
        if (g.has_view) {
            PlacePlayer(s.player, g.view, g.view[3]);
        } else if (!PlayerPos(s.player, g.view)) {
            Skip(now, "no player position");
            return;
        }
        const int quieted = Quiet(g.view);
        Press(kPadR3, now, 0.1);
        Log("at %s: view %.2f %.2f %.2f%s, %d enemies switched off within %.0f m; settling at most %.0f s", p.id, g.view[0],
            g.view[1], g.view[2], g.has_view ? "" : " (the travel's spot)", quieted, kQuietRadius, g.opt.settle);
        g.stage = Stage::Settle;
        StartSettle(now);
        g.check_at = now + 1.0;
        g.rewarps = 0;
        return;
    }
    case Stage::Settle: {
        if (!Steady(s)) {
            Skip(now, "a loading screen in the settle");
            return;
        }
        // The game can undo the first placement (the travel's own spawn finishing after it): check once a second
        // and place again; the settle counts from the last placement.
        if (g.has_view && now >= g.check_at) {
            g.check_at = now + 1.0;
            if (float pos[3]; PlayerPos(s.player, pos) && !AtView(g.view, pos) && g.rewarps < kMaxRewarps) {
                ++g.rewarps;
                Log("rewarp %s #%d: the player was at %.2f %.2f %.2f", kPlaces[g.place].id, g.rewarps, pos[0], pos[1],
                    pos[2]);
                PlacePlayer(s.player, g.view, g.view[3]);
                Quiet(g.view);
                Press(kPadR3, now, 0.1);
                StartSettle(now);
                return;
            }
        }
        const SettleSample sample = Sample(now);
        g.last_tick = now;
        const char* over = g.settle.Step(sample);
        if (!over) return;
        if (g.opt.quiet > 0) {
            Log("settled %s in %.1f s: %s (%llu compiles, %.1f MB read, %llu new textures)", kPlaces[g.place].id,
                now - g.stage_at, over, static_cast<unsigned long long>(sample.compiles - g.settle_from.compiles),
                double(sample.read - g.settle_from.read) / 1048576.0,
                static_cast<unsigned long long>(sample.images - g.settle_from.images));
        }
        float pos[3] = {};
        if (!PlayerPos(s.player, pos)) {
            Skip(now, "no player position");
            return;
        }
        g.invalid = g.has_view && !AtView(g.view, pos) ? "not-at-view" : nullptr;
        Quiet(g.view);  // again, as bbhost's tour does: enemies the settle streamed in
        std::copy(pos, pos + 3, g.window_pos);
        g.frames.clear();
        g.frames.reserve(static_cast<std::size_t>(g.opt.window * 400));
        g.window_qpc = QpcMs();
        g.last_tick = 0;
        g.stage = Stage::Window;
        g.stage_at = now;
        return;
    }
    case Stage::Window: {
        if (g.last_tick > 0) g.frames.push_back((now - g.last_tick) * 1000.0);
        g.last_tick = now;
        if (!Steady(s)) {
            if (!g.invalid) g.invalid = "loading";
        } else if (float pos[3]; PlayerPos(s.player, pos) && !Stayed(g.window_pos, pos)) {
            if (!g.invalid) g.invalid = "moved";
        }
        if (now - g.stage_at >= g.opt.window) EndWindow(s, now);
        return;
    }
    case Stage::Finish:
        if (now < g.at) return;
        g.on = false;
        runtime_pad_director_press(0);
        runtime_pad_director_sticks(-1, -1, -1, -1);
        Log("ending the game");
        BbHardExit(0);
    }
}

} // namespace

void Install() {
    const char* env = std::getenv("BB_AREA_CHECK");
    g.opt = ParseOptions(env);
    if (!g.opt.error.empty()) {
        Log("NOT started: BB_AREA_CHECK=%s: %s", env, g.opt.error.c_str());
        return;
    }
    if (!g.opt.on) return;
    if (PartyRequested()) {
        Log("off: party mode is on (the area check runs solo only)");
        return;
    }
    if (!MatchesOriginal(kLampWarp, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53}) ||
        !MatchesOriginal(kSetDisable, {0x55, 0x48, 0x89, 0xe5})) {
        Log("NOT started: the code differs from 1.09 (or the hooks are not ready)");
        return;
    }
    for (int pass = 0; pass < g.opt.passes; ++pass) {
        g.route.insert(g.route.end(), g.opt.places.begin(), g.opt.places.end());
    }
    g.on = true;
    Log("on: %zu places x %d passes (BB_AREA_CHECK=%s)", g.opt.places.size(), g.opt.passes, env);
}

void Tick() {
    if (!g.on) return;
    const double now = Now();
    if (g.start_at == 0) g.start_at = now;
    TickImpl(now);
}

} // namespace coop::areacheck
