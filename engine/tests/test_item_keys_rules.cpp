// SPDX-License-Identifier: GPL-3.0-or-later
// Quick item and personal effect keys (shim/input/item_keys_rules.h): presses, Square's tap, the menu test.
#include "input/item_keys_rules.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(e) ((e) ? (void)0 : (std::printf("FAIL: test_item_keys_rules.cpp:%d: %s\n", __LINE__, #e), std::abort()))

using namespace ItemKeys;
using PadBits::kSquare;

int main() {
    // The action of a mask: quick items first, then personal effects, one at a time.
    CHECK(First(0).slot == -1 && First(1u << 12).slot == -1);
    CHECK(First(1).slot == 0 && !First(1).personal && First(1u << 5).slot == 5 && !First(1u << 5).personal);
    CHECK(First(1u << 6).slot == 0 && First(1u << 6).personal && First(1u << 11).slot == 5);
    CHECK(First(1u << 7 | 1u << 3).slot == 3 && !First(1u << 7 | 1u << 3).personal);

    // One request per press; a key down when the game starts, or held through a menu, sends nothing.
    Presses p;
    CHECK(p.Step(1, false) == 0 && p.Step(0, false) == 0);
    CHECK(p.Step(1, false) == 1 && p.Step(1, false) == 0 && p.Step(3, false) == 2 && p.Step(0, false) == 0);
    CHECK(p.Step(4, true) == 0 && p.Step(4, false) == 0 && p.Step(4, false) == 0);
    CHECK(p.Step(0, false) == 0 && p.Step(4, false) == 4);
    CHECK(p.Step(1u << 13, false) == 0);

    // Square: two game frames down however often the pad is read, then the player's own buttons again.
    Tap t;
    CHECK(t.Apply(0x10) == 0x10);
    t.Begin(false);
    int frames = 0;
    for (int f = 0; f < 6; ++f, t.Frame()) {
        CHECK((t.Apply(0x10) & 0x10) != 0 && t.Apply(0x10) == t.Apply(0x10));
        frames += (t.Apply(0) & kSquare) != 0;
    }
    CHECK(frames == 2 && t.frame == 0);
    // A frame without a pad read does not count.
    t.Begin(false);
    for (int f = 0; f < 5; ++f) t.Frame();
    CHECK(t.Apply(0) == kSquare);
    t.Frame();
    CHECK(t.Apply(0) == kSquare);
    t.Frame();
    CHECK(t.Apply(0) == 0);
    // Held by the player: up for two frames, down for two, then as held.
    t.Begin(true);
    CHECK(!(t.Apply(kSquare) & kSquare));
    t.Frame();
    CHECK(!(t.Apply(kSquare) & kSquare));
    t.Frame();
    CHECK(t.Apply(0) == kSquare);
    t.Frame();
    CHECK(t.Apply(0) == kSquare);
    t.Frame();
    CHECK(t.Apply(0) == 0 && t.Apply(kSquare) == kSquare);
    t.Begin(false);
    t.Cancel();
    CHECK(t.Apply(0) == 0);

    // The game's own menu test (0x152797e): bits 0x80, 0x800 and the top one never count; 8 alone in two states.
    CHECK(MenusClear(0, 5) && MenusClear(0x80000880u, 5));
    CHECK(MenusClear(8, 0) && MenusClear(8, 9) && !MenusClear(8, 1) && !MenusClear(9, 0) && !MenusClear(0x800008, 0));
    std::puts("item keys: PASS (one request per press, none held through a menu, Square's tap, the menu test)");
}
