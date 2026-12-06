// SPDX-License-Identifier: GPL-3.0-or-later
// Isz chalice fix (bbport.ini isz_chalice_fix, off by default): the game's own bug, not a co-op one.
// Chalice altars prefer layouts from "unique-item groups": HolygrailExParam rows list groups k, and a group stays
// open while event flag uniqueBaseFlagId + k is unset; when all are set the pool resets to every layout. The Isz
// Root Chalice rows 6530/6532 (base 5280) list 12 groups (flags 5280-5291), but the Isz maps only place treasures
// that set 5280-5289: 5290 and 5291 can never be set, so the pool never resets (336 layouts unreachable).
// The fix sets 5290 and 5291 in the player's own save, once per character load. Setting them early is harmless
// (those groups can never close otherwise) and no event script reads them. Turning the setting off undoes nothing.
#pragma once

#include <cstdint>

namespace coop::iszchalice {

inline constexpr std::uint32_t kFlags[2] = {5290, 5291};

struct Input {
    bool enabled = false;  ///< bbport.ini isz_chalice_fix
    bool world_up = false; ///< ReadGameState: a character is loaded
    bool loading = false;  ///< ReadGameState: a loading screen is up
    int load_mode = -1;    ///< progress::FlagLoadMode(): 0 own world, 1 the host-world overlay, -1 no store
};

/// Per game run: whether this character load was handled.
struct State {
    bool done = false;
};

enum class Step { Wait, Apply };

/// Called on the main thread. A character load (world up) is handled once: Apply when the setting is on, the world
/// is up and steady, and the flag store is this player's own world (never a host's world a guest stands in).
/// The world going down (title, another character) re-arms it. The caller calls MarkDone after a successful read.
inline Step Decide(State& st, const Input& in) {
    if (!in.world_up) {
        st.done = false;
        return Step::Wait;
    }
    if (st.done || !in.enabled || in.loading || in.load_mode != 0) {
        return Step::Wait;
    }
    return Step::Apply;
}

inline void MarkDone(State& st) { st.done = true; }

/// The flags of kFlags still to write, as a bit mask (bit i = kFlags[i]), from their values before.
inline unsigned ToWrite(const bool before[2]) {
    return (before[0] ? 0u : 1u) | (before[1] ? 0u : 2u);
}

} // namespace coop::iszchalice
