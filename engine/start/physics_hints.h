// SPDX-License-Identifier: GPL-3.0-or-later
// The hkp physics world's expected shortest step under Live FPS (patches.cpp; header only for
// tests/test_physics_hints.cpp). The measurement is droogie/bbhost's (6d90ba8fb, GPL-3.0-or-later); the
// reading of the game's code and the code below are ours.
//
// What it is (1.09): the hkp world's construction info (sub_a3fad0 in the decomp's naming) holds an
// expected top speed of 200 and an expected shortest step, a float at +0x70, loaded by the 4 bytes at
// 0xa3fc3f (XML address; image offset 0x63fc3f). The two only size how far a body's bounds grow for one
// step; they never step anything. The game has 1/30 there (0x3d088889). The Live FPS base list
// ("60 FPS++ (Deltatime)") writes 1/60 (0x3c888889) like the fixed-rate lists, which grows the bounds half
// as far as the longest step the live clock takes, the game's own 1/30, needs: that is the safe value at
// every frame rate, so with Live FPS on the game's value stays. BB_PHYSICS_HINTS=0 writes the list's 1/60.
//
// The other hint bbhost keeps (hknp's default solver step, 0xf383ca) and the user-service poll's 33 ms
// (0x25629f0) are not in the Live base list at all, so the game's values stand there already.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace physicshints {

constexpr std::uint64_t kExpectedStepAt = 0xA3FC3F; // XML address (image offset + 0x400000)
constexpr std::array<std::uint8_t, 4> kGame{0x89, 0x88, 0x08, 0x3d};   // 1/30
constexpr std::array<std::uint8_t, 4> kListed{0x89, 0x88, 0x88, 0x3c}; // 1/60, what the lists write

enum class Plan {
    Write,    // leave the list's write as it is (switch at 0, or no such write)
    Keep,     // drop the list's write: the game's 1/30 stays
    Differs,  // this executable is not 1.09 there: nothing changes
};

/// `switch_off`: BB_PHYSICS_HINTS=0. `write` is the list's 4 bytes for the site (nullptr: none written).
/// `original` is the executable's own 4 bytes there.
constexpr Plan Decide(bool switch_off, const std::uint8_t* write, const std::uint8_t* original) {
    if (switch_off || !write) return Plan::Write;
    for (std::size_t i = 0; i < 4; ++i) {
        if (write[i] != kListed[i]) return Plan::Write;
    }
    if (!original) return Plan::Differs;
    for (std::size_t i = 0; i < 4; ++i) {
        if (original[i] != kGame[i]) return Plan::Differs;
    }
    return Plan::Keep;
}

} // namespace physicshints
