// SPDX-License-Identifier: GPL-3.0-or-later
#include "loading.h"
#include "engine_hooks.h"
#include "frame_rate.h"
#include "live_clock.h"
#include "loading_rules.h"
#include "bbport_platform.h"
#include "bbport_settings.h"
#include "dlss_rules.h"
#include "party/party_seam.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace BbEngine::Loading {
namespace {
constexpr std::size_t kLoadAsked = 0x556286b;
constexpr std::size_t kNowLoadingHelper = 0x553e8b8;
// The loading card's own object and its state: 0 before the first load, 1 raising / up, 3 from the drop on
// (it stays 3 until the next load: nothing says when the card's fade over the world has ended, so the card
// counts as up for kCardFade after the drop began; measured from dumped frames).
constexpr std::size_t kNowLoading = 0x5562878, kCardState = 0x804;
constexpr auto kCardFade = std::chrono::milliseconds(1200);
constexpr std::size_t kWorldShownA = 0x50, kWorldShownB = 0x51;
constexpr std::size_t kRemo = 0x5540058, kRemoManager = 8, kRemoPlaying = 0x168;
constexpr std::size_t kPacerMode = 0xc, kPacerVblanks = 0x10, kPacerTarget = 0x18;

constexpr std::size_t kTargetStores[] = {0x2034840, 0x203485a, 0x203487e, 0x20348b3};
constexpr std::uint8_t kTargetStore[] = {0x41, 0xc7, 0x44, 0x24, 0x18};
float g_loading_target = 1.0f / LoadingRules::kGameFps; // 0 = unpaced (BB_LOADING_UNPACED=1)
char g_pace_name[16] = "30fps";

using Clock = std::chrono::steady_clock;
std::uint8_t* g_image = nullptr;
std::atomic<bool> g_up{false};
std::atomic<bool> g_requested{false}, g_world{false};
bool g_asked = false; // the game's load request last frame (Tick, main thread)
Clock::time_point g_started, g_load_began;
double g_game_began = 0; // the game's own seconds at that moment
std::uint64_t g_frames = 0;
bool g_world_seen = false;
bool g_fast_allowed = false, g_fast_set = false, g_fast_this_load = false;
float g_game_targets[4]{};
float g_target_before = 0;

template <typename T> bool Peek(std::uint64_t at, T* out) {
    return at && BbPlatform::ReadProcessMemory(reinterpret_cast<const void*>(at), out, sizeof(T));
}
std::uint64_t Follow(std::uint64_t at) {
    std::uint64_t v = 0;
    return Peek(at, &v) ? v : 0;
}
std::uint64_t Image() { return reinterpret_cast<std::uint64_t>(g_image); }

bool CutscenePlaying() {
    const std::uint64_t manager = Follow(Follow(Image() + kRemo) + kRemoManager);
    std::uint32_t state = 0;
    return manager && Peek(manager + kRemoPlaying, &state) && (state & 1);
}

void SetLoadingPace(bool on) {
    if (on == g_fast_set || !g_fast_allowed) return;
    for (int i = 0; i < 4; ++i) {
        std::uint8_t* imm = g_image + kTargetStores[i] + sizeof kTargetStore;
        if (on) std::memcpy(&g_game_targets[i], imm, sizeof(float));
        const float value = on ? g_loading_target : g_game_targets[i];
        WriteCode(imm, &value, sizeof value);
    }
    g_fast_set = on;
    g_fast_this_load |= on;
}

struct Pace {
    std::uint32_t mode = 0, vblanks = 0;
    float target = 0;
};
Pace PaceOf(std::uint64_t pacer) {
    Pace p;
    Peek(pacer + kPacerMode, &p.mode);
    Peek(pacer + kPacerVblanks, &p.vblanks);
    Peek(pacer + kPacerTarget, &p.target);
    return p;
}
}

void Install(std::uint8_t* image) {
    g_image = image;
    g_started = Clock::now();
    const int loading_fps = LoadingRules::Fps(std::getenv("BB_LOADING_FPS"), std::getenv("BB_LOADING_UNPACED"), LiveClock::Active());
    g_loading_target = LoadingRules::Target(loading_fps);
    if (loading_fps > 0) std::snprintf(g_pace_name, sizeof g_pace_name, "%dfps", loading_fps);
    else std::snprintf(g_pace_name, sizeof g_pace_name, "unpaced");
    const char* fast = std::getenv("BB_FAST_LOADING");
    const char* fps = std::getenv("BB_FPS");
    if (!fast || std::strcmp(fast, "1") != 0) return;
    if (fps && !std::strcmp(fps, "30")) {
        std::printf("Loading: fast loading not needed at 30 FPS\n");
        return;
    }
    for (const std::size_t at : kTargetStores) {
        if (std::memcmp(image + at, kTargetStore, sizeof kTargetStore) != 0) {
            std::printf("Loading: fast loading off: the frame pacer's code is not 1.09's\n");
            return;
        }
    }
    g_fast_allowed = true;
    std::printf("Loading: fast loading on (loading screens: %s; BB_LOADING_FPS=%d..%d sets it)\n", g_pace_name,
                LoadingRules::kGameFps, LoadingRules::kMaxFps);
}

bool ScreenUp() { return g_up.load(std::memory_order_relaxed); }
bool Requested() { return g_requested.load(std::memory_order_relaxed); }
bool WorldShown() { return g_world.load(std::memory_order_relaxed); }
bool FastPace() { return g_fast_set; }
float Target() { return g_loading_target; } // the main thread's (Tick and the Live FPS step both run on it)

void Tick(std::uint64_t pacer) {
    if (!g_image) return;
    std::uint8_t asked = 0, shown_a = 0, shown_b = 0;
    Peek(Image() + kLoadAsked, &asked);
    const std::uint64_t helper = Follow(Image() + kNowLoadingHelper);
    const bool world = helper && ((Peek(helper + kWorldShownA, &shown_a) && shown_a) ||
                                  (Peek(helper + kWorldShownB, &shown_b) && shown_b));
    const bool loading = asked && !world;
    std::int32_t card = 0;
    if (const std::uint64_t screen = Follow(Image() + kNowLoading)) Peek(screen + kCardState, &card);
    static std::int32_t card_before = 0;
    static Clock::time_point dropped{};
    if (card == 3 && card_before != 3) {
        dropped = Clock::now();
    }
    card_before = card;
    const bool card_up = card == 1 || card == 2 || (card == 3 && Clock::now() - dropped < kCardFade);
    g_requested.store((asked != 0 && !CutscenePlaying()) || coop::seam::ScreenHeld() || card_up,
                      std::memory_order_relaxed);
    g_world.store(world, std::memory_order_relaxed);
    // The load request clearing (lamp travel, a death's reload, any area load) cuts the upscaler's
    // history: the first frames after it must not blend with the frames before the load.
    if (BbDlss::LoadArrived(g_asked, asked != 0)) BbSettings::Get().history_cuts.fetch_add(1, std::memory_order_relaxed);
    g_asked = asked != 0;
    const auto now = Clock::now();
    ++g_frames;
    const bool was = g_up.exchange(loading, std::memory_order_relaxed);
    if (g_fast_allowed) SetLoadingPace(loading && !CutscenePlaying());

    if (loading && !was) {
        g_load_began = now;
        g_game_began = FrameRate::GameSeconds();
        g_frames = 0;
        const Pace p = PaceOf(pacer);
        if (p.target != g_loading_target) g_target_before = p.target;
        std::printf("Loading: begins; pacer mode %u, %u vblank(s) a frame, target %.1f ms\n", p.mode, p.vblanks,
                    p.target * 1000.0f);
    } else if (!loading && was) {
        const double seconds = std::chrono::duration<double>(now - g_load_began).count();
        const bool cutscene = CutscenePlaying();
        float live = 0;
        if (g_fast_this_load && !cutscene && g_target_before > 0 && Peek(pacer + kPacerTarget, &live) &&
            live == g_loading_target) {
            *reinterpret_cast<volatile float*>(pacer + kPacerTarget) = g_target_before;
            std::printf("Loading: the frame pace back to %.1f ms (the loading pace stayed set)\n",
                        g_target_before * 1000.0f);
        }
        const bool paced_load = g_fast_this_load;
        g_fast_this_load = false;
        const Pace p = PaceOf(pacer);
        std::printf("Loading: %.2f s (%.0f ms), pace=%s, %llu frames (%.1f ms each), %.2f s of game time%s; pacer mode %u, %u vblank(s), target %.1f ms\n",
                    seconds, seconds * 1000.0, paced_load ? g_pace_name : "game", static_cast<unsigned long long>(g_frames),
                    g_frames ? seconds * 1000.0 / double(g_frames) : 0.0, FrameRate::GameSeconds() - g_game_began, cutscene ? ", a cutscene follows" : "",
                    p.mode, p.vblanks, p.target * 1000.0f);
    }
    if (world && !g_world_seen) {
        g_world_seen = true;
        std::printf("Loading: the first in-game frame, %.1f s after the game started\n",
                    std::chrono::duration<double>(now - g_started).count());
    }
}
}
