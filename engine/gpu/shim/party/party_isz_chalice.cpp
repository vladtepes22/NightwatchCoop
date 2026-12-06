// SPDX-License-Identifier: GPL-3.0-or-later
#include "party_isz_chalice.h"

#include "game_state.h"
#include "party_isz_chalice_rules.h"
#include "party_progress.h"
#include "bbport_settings.h"

#include <chrono>
#include <cstdio>

namespace coop::iszchalice {
namespace {
State g_state;
std::chrono::steady_clock::time_point g_next{};

char Bit(bool v) { return v ? '1' : '0'; }
} // namespace

void Tick() {
    if (!BbSettings::Get().isz_chalice_fix.load(std::memory_order_relaxed)) {
        return;
    }
    // Twice a second is enough: it acts once per character load, and a title or character change lasts seconds.
    const auto now = std::chrono::steady_clock::now();
    if (now < g_next) {
        return;
    }
    g_next = now + std::chrono::milliseconds(500);
    const GameSnapshot s = ReadGameState(false);
    Input in;
    in.enabled = true;
    in.world_up = s.world_up;
    in.loading = s.loading;
    in.load_mode = s.world_up && !s.loading ? progress::FlagLoadMode() : -1;
    if (Decide(g_state, in) != Step::Apply) {
        return;
    }
    bool before[2] = {false, false};
    if (!ReadEventFlag(kFlags[0], &before[0]) || !ReadEventFlag(kFlags[1], &before[1])) {
        return; // the flag manager is not ready: try again
    }
    MarkDone(g_state);
    const unsigned write = ToWrite(before);
    for (int i = 0; i < 2; ++i) {
        if (write & (1u << i)) {
            WriteEventFlag(kFlags[i], true);
        }
    }
    bool after[2] = {before[0], before[1]};
    ReadEventFlag(kFlags[0], &after[0]);
    ReadEventFlag(kFlags[1], &after[1]);
    std::printf("[coop] Isz chalice fix: flags %u %u %c%c->%c%c\n", kFlags[0], kFlags[1], Bit(before[0]),
                Bit(before[1]), Bit(after[0]), Bit(after[1]));
    std::fflush(stdout);
}

} // namespace coop::iszchalice
