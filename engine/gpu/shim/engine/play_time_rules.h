// SPDX-License-Identifier: GPL-3.0-or-later
// The play time above 30 FPS (play_time.cpp): the arithmetic, header only for the native test
// (tests/test_play_time.cpp).
//
// The game adds each frame's step to the play time (milliseconds, the save list's clock) as (int)(seconds * 1000):
// the part of a millisecond is dropped every frame. At its own 30 FPS that is 0.33 of 33.33 ms (1% slow, as on the
// console); at 60 and 120 it is 4%, at 144 14%. Here the dropped part is carried to the next frame instead.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace BbEngine::PlayTime {

/// The part of a millisecond not yet added, in [0, 1).
struct Carry {
    double part = 0.0;
};

/// The longest step taken as a frame (the game's own is at most 1/30 s): anything else is not a frame's time.
constexpr float kLongestStep = 0.5f;

/// The whole milliseconds to add for a frame of `seconds`; `game_ms` is what the game computed and is returned
/// untouched (the carry too) when `seconds` is no frame time (not a number, zero or less, above kLongestStep).
inline std::uint32_t FrameMs(Carry& carry, float seconds, std::uint32_t game_ms) {
    if (!(seconds > 0.0f) || seconds > kLongestStep) return game_ms;
    if (!(carry.part >= 0.0 && carry.part < 1.0)) carry.part = 0.0;
    const double total = carry.part + double(seconds) * 1000.0;
    const double whole = std::floor(total);
    carry.part = total - whole;
    return std::uint32_t(whole);
}

/// Whether the carried count replaces the game's add: never at the game's own 30 FPS, which stays as the game has it.
/// With the Live clock the target changes in the game menu (`live_target`: 30..239, 0 = uncapped); without it the
/// start's preset (BB_FPS: "30", "60", "90", "120", "144", "uncap") holds for the whole run. No preset: the game
/// was not started by the start, nothing is known about its rate.
inline bool Follows(bool live_active, int live_target, const char* preset) {
    if (live_active) return live_target != 30;
    return preset && *preset && std::strcmp(preset, "30") != 0;
}

} // namespace BbEngine::PlayTime
