// SPDX-License-Identifier: GPL-3.0-or-later
// Keys and controller buttons for the quick item slots 1-6 and the personal effects 1-6 (item_keys.cpp), the pure
// part for item-keys-rules-test: which presses count, and Square tapped for the "select and use" setting.
#pragma once
#include "pad.h"
#include <cstdint>

namespace ItemKeys {

constexpr int kSlots = 6;
// One bit per action in the order of bind.quick_item_1.. / bind.personal_effect_1.. (BbPcPad::items too).
constexpr std::uint32_t kAll = (1u << (2 * kSlots)) - 1;

struct Action {
    bool personal = false;
    int slot = -1;  // -1: none
};
/// One action per game frame: the lowest bit (quick items first).
constexpr Action First(std::uint32_t mask) {
    for (int i = 0; i < 2 * kSlots; ++i)
        if (mask >> i & 1) return {i >= kSlots, i % kSlots};
    return {};
}

/// The new presses of one read. blocked (a menu, a text box, a key capture, the overlay): none, and a key held
/// meanwhile counts again only once it was let go of.
struct Presses {
    std::uint32_t was = kAll;
    std::uint32_t Step(std::uint32_t held, bool blocked) {
        const std::uint32_t fresh = blocked ? 0 : held & ~was & kAll;
        was = blocked ? kAll : held;
        return fresh;
    }
};

/// Square pressed for two game frames that read the pad (Frame: once per game frame; so no length in ms, the same at
/// every frame rate, and never over before the game saw it). Held by the player already: let go of for two frames first, else the game sees no new press.
struct Tap {
    static constexpr int kHold = 2;
    int frame = 0;
    bool let_go = false, read = false;
    void Begin(bool square_held) {
        frame = 1;
        let_go = square_held;
        read = false;
    }
    void Cancel() { frame = 0; }
    void Frame() {
        if (frame && read && ++frame > (let_go ? 2 * kHold : kHold)) frame = 0;
        read = false;
    }
    std::uint32_t Apply(std::uint32_t buttons) {
        if (!frame) return buttons;
        read = true;
        return let_go && frame <= kHold ? buttons & ~PadBits::kSquare : buttons | PadBits::kSquare;
    }
};

/// The game's own test before it reads the hunter's buttons (PadManipulator, 0x1527979): its open-menu bits, and
/// MenuMan +0x78 for the one bit (8) it lets through in two states.
constexpr bool MenusClear(std::uint32_t menu_bits, int menu_78) {
    const std::uint32_t open = menu_bits & 0x7ffff77fu;
    return open == 0 || (open == 8 && (menu_78 == 0 || menu_78 == 9));
}

}  // namespace ItemKeys
