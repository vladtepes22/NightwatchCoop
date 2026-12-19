// SPDX-License-Identifier: GPL-3.0-or-later
// Dodge, Backstep and Sprint on keys or controller buttons of their own (Lantern 0.9.41 / 0.9.43
// host_bindings_dodge; pure here for pad-actions-rules-test). The game has one button for all three (Circle: a tap
// dodges, a tap with the left stick at rest steps back, a hold sprints after 0.4 s), so each is made from Circle:
// - Dodge: a tap of Circle one game frame long, also while Circle is held for a sprint (let go one step first).
// - Backstep: the same tap with the left stick at rest, so the hunter steps back while moving or sprinting.
// - Sprint: Circle held; the caller sets the game's sprint wait to 0 while Step returns true (sprint at once).
// The tap's step length follows the slowest recent gap between pad reads (a game frame), 20 to 67 ms.
#pragma once
#include "pad.h"
#include <algorithm>
#include <cstdint>

namespace PadActions {

// The controller's action byte (BbPcPad::actions, runtime_pad.c): one bit per pad.dodge / pad.backstep / pad.sprint.
constexpr std::uint8_t kDodge = 1, kBackstep = 2, kSprint = 4;

constexpr std::uint64_t kShortestStepMs = 20, kLongestStepMs = 67, kSprintTailMs = 150;
constexpr int kGaps = 8;

struct State {
    bool was_dodge = false, was_backstep = false, from_sprint = false, still = false;
    std::uint64_t began = 0, step_ms = kLongestStepMs, last_read = 0, last_sprint = 0;
    std::uint64_t gaps[kGaps] = {};
    int gap_at = 0;
};

// One pad read. dodge / backstep / sprint: held this read (a key or a button). Changes pad's Circle (and the left
// stick for a backstep); returns true while the game's sprint wait should be 0 (sprint key held, a short tail after).
inline bool Step(State& s, std::uint64_t now_ms, bool menu, bool dodge, bool backstep, bool sprint, PadState& pad) {
    using PadBits::kCircle;
    if (s.last_read && now_ms > s.last_read) {
        s.gaps[s.gap_at] = now_ms - s.last_read;
        s.gap_at = (s.gap_at + 1) % kGaps;
    }
    s.last_read = now_ms;
    const bool dodge_pressed = dodge && !s.was_dodge, backstep_pressed = backstep && !s.was_backstep;
    s.was_dodge = dodge;
    s.was_backstep = backstep;
    if (menu) {
        s.began = 0;
        s.last_sprint = 0;
        return false;
    }
    if (sprint) {
        s.last_sprint = std::max<std::uint64_t>(now_ms, 1);
        pad.buttons |= kCircle;
    }
    const bool at_once = s.last_sprint && now_ms - s.last_sprint < kSprintTailMs;
    if ((dodge_pressed || backstep_pressed) && !s.began) {
        s.began = std::max<std::uint64_t>(now_ms, 1);
        s.from_sprint = (pad.buttons & kCircle) != 0;
        s.still = backstep_pressed;
        const std::uint64_t frame = *std::max_element(s.gaps, s.gaps + kGaps);
        s.step_ms = std::clamp<std::uint64_t>(frame + frame / 4, kShortestStepMs, kLongestStepMs);
    }
    if (!s.began) return at_once;
    // Step 0: Circle let go (only when it was held: a sprint), 1: Circle pressed, 2: let go again, then done.
    const std::uint64_t step = (now_ms - s.began) / s.step_ms + (s.from_sprint ? 0 : 1);
    if (step > 2) {
        s.began = 0;
        return at_once;
    }
    if (step == 1) pad.buttons |= kCircle;
    else pad.buttons &= ~std::uint32_t(kCircle);
    if (s.still) pad.lx = pad.ly = kStickRest;
    return at_once && step == 0;
}

}  // namespace PadActions
