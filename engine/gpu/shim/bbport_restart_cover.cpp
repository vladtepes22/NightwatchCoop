// SPDX-License-Identifier: GPL-3.0-or-later
#include "bbport_restart_cover.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <SDL3/SDL.h>

#include "../party_env.h"
#include "../restart_cover.h"
#include "bbport_frame_state.h"
#include "bbport_headless.h"
#include "party/party_status.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace BbRestartCover {
namespace {

std::atomic<bool> g_hidden{false};
#ifdef _WIN32
std::string g_gone_name;  // the owner's event (BB_COVER_GONE_PREFIX + token)
#endif
std::chrono::steady_clock::time_point g_made{};
std::uint64_t g_next_look_ms = 0;
bool g_until_world = false;

/// The cover has ended: its event is set, or gone with its owner. Opened for each look: a handle kept here would keep
/// the event alive, unset, after its owner died.
bool CoverGone() {
#ifdef _WIN32
    const HANDLE gone = OpenEventA(SYNCHRONIZE, FALSE, g_gone_name.c_str());
    if (!gone) return true;
    const bool set = WaitForSingleObject(gone, 0) != WAIT_TIMEOUT;
    CloseHandle(gone);
    return set;
#else
    return true;
#endif
}

} // namespace

bool StartHidden() {
#ifdef _WIN32
    if (BbHeadless::On()) return false;
    const char* token = std::getenv(BB_RESTART_COVER_ENV);
    if (!bb_cover_token_ok(token)) return false;
    g_gone_name = std::string(BB_COVER_GONE_PREFIX) + token;
    if (CoverGone()) {
        std::printf("Restart cover: none stands any more; the window shows at once\n");
        return false;
    }
    g_until_world = bb_reveal_until_world(bb_party_value_on(std::getenv("BB_PARTY")), std::getenv("BB_PARTY_AUTOCONTINUE"));
    g_made = std::chrono::steady_clock::now();
    g_hidden = true;
    std::printf("Restart cover: the window stays hidden until %s\n",
                g_until_world ? "the character is in the world" : "the first frame");
    std::fflush(stdout);
    return true;
#else
    return false;
#endif
}

bool Hidden() {
    return g_hidden.load(std::memory_order_relaxed);
}

void Poll(SDL_Window* window, bool asks_player) {
    if (!g_hidden.load(std::memory_order_relaxed) || !window) return;
    const std::uint64_t now_ms = SDL_GetTicks();
    if (now_ms < g_next_look_ms) return;
    g_next_look_ms = now_ms + 100;

    bb_reveal_seen seen{};
    seen.cover_gone = CoverGone();
    seen.since_window_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_made).count();
    seen.frames = BbFrameState::game_frames.load(std::memory_order_relaxed);
    seen.until_world = g_until_world;
    seen.scene = BbFrameState::SceneActive();
    seen.loading = BbFrameState::game_loading.load(std::memory_order_relaxed) ||
                   BbFrameState::SteadyMs() < BbFrameState::loading_hide_until_ms.load(std::memory_order_relaxed);
    seen.needs_player = asks_player;
    {
        const party::status::Board board = party::status::Snapshot();  // a join refused or failed, a host's notice
        if (board.state == party::status::State::Error || !board.alert.empty()) seen.needs_player = 1;
        for (const auto& member : board.members)
            if (member.local && member.in_world) seen.in_world = 1;
    }
    if (!bb_reveal_now(&seen)) return;

    std::printf("Restart cover: the window shows after %.1f s (%s)\n", seen.since_window_s,
                seen.cover_gone ? "the cover ended" : seen.needs_player ? "the player must see it"
                : seen.since_window_s > BB_REVEAL_LIMIT_S ? "time limit"
                : g_until_world ? "the character is in the world" : "first frame");
    std::fflush(stdout);
    g_hidden = false;
    SDL_ShowWindow(window);  // a fullscreen setting is applied now (SDL keeps it for a hidden window)
    SDL_RaiseWindow(window);
}

} // namespace BbRestartCover
