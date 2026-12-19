// SPDX-License-Identifier: GPL-3.0-or-later
// Dodge / Backstep / Sprint made from Circle (shim/input/pad_actions_rules.h; keys bind.dodge / bind.backstep /
// bind.sprint, buttons pad.dodge / pad.backstep / pad.sprint).
#include "input/pad_actions_rules.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(e) ((e) ? (void)0 : (std::printf("FAIL: test_pad_actions_rules.cpp:%d: %s\n", __LINE__, #e), std::abort()))

namespace {
using PadBits::kCircle;

struct Read {
    PadState pad;
    bool at_once;
};

Read Read1(PadActions::State& s, std::uint64_t now, bool dodge, bool backstep, bool sprint, bool menu = false,
          PadState pad = {}) {
    const bool at_once = PadActions::Step(s, now, menu, dodge, backstep, sprint, pad);
    return {pad, at_once};
}

bool Circle(const Read& r) { return (r.pad.buttons & kCircle) != 0; }

void DodgeTap() {
    PadActions::State s;
    // First read: no frame gap seen yet, the shortest step (20 ms). Circle down for one step, then up, then done.
    Read r = Read1(s, 1000, true, false, false);
    CHECK(Circle(r) && !r.at_once);
    CHECK(Circle(Read1(s, 1016, true, false, false)));  // held: no new tap, the first goes on
    CHECK(!Circle(Read1(s, 1021, true, false, false)));
    CHECK(!Circle(Read1(s, 1041, true, false, false)) && s.began == 0);
    // Still held after the tap: nothing (a press is an edge).
    CHECK(!Circle(Read1(s, 1060, true, false, false)) && s.began == 0);
    // Let go, pressed again: a new tap.
    Read1(s, 1080, false, false, false);
    CHECK(Circle(Read1(s, 1100, true, false, false)));
}

void StepFollowsFrames() {
    PadActions::State s;
    for (std::uint64_t t = 0; t <= 330; t += 33) Read1(s, 1000 + t, false, false, false);
    Read1(s, 1363, true, false, false);
    CHECK(s.step_ms == 33 + 33 / 4);
    PadActions::State slow;
    for (std::uint64_t t = 0; t <= 1000; t += 100) Read1(slow, 1000 + t, false, false, false);
    Read1(slow, 2100, true, false, false);
    CHECK(slow.step_ms == PadActions::kLongestStepMs);
}

void Sprint() {
    PadActions::State s;
    Read r = Read1(s, 1000, false, false, true);
    CHECK(Circle(r) && r.at_once);  // held: Circle, and the game's wait off
    CHECK(Read1(s, 1100, false, false, true).at_once);
    r = Read1(s, 1200, false, false, false);  // let go: no Circle, the wait stays off a short tail
    CHECK(!Circle(r) && r.at_once);
    CHECK(!Read1(s, 1100 + PadActions::kSprintTailMs, false, false, false).at_once);
}

void DodgeWhileSprinting() {
    PadActions::State s;
    Read1(s, 1000, false, false, true);
    // Dodge pressed while sprint is held: Circle let go for a step first, then pressed, then let go, then the sprint's
    // Circle again.
    Read r = Read1(s, 1020, true, false, true);
    CHECK(!Circle(r) && r.at_once && s.from_sprint);
    const std::uint64_t step = s.step_ms;
    CHECK(Circle(Read1(s, 1020 + step, true, false, true)));
    CHECK(!Circle(Read1(s, 1020 + 2 * step, true, false, true)));
    r = Read1(s, 1020 + 3 * step, true, false, true);
    CHECK(Circle(r) && s.began == 0);
}

void Backstep() {
    PadActions::State s;
    PadState moving;
    moving.lx = 0;
    moving.ly = 40;
    Read r = Read1(s, 1000, false, true, false, false, moving);
    CHECK(Circle(r) && r.pad.lx == kStickRest && r.pad.ly == kStickRest);  // the stick at rest: a step back
    PadActions::State d;
    r = Read1(d, 1000, true, false, false, false, moving);
    CHECK(Circle(r) && r.pad.lx == 0 && r.pad.ly == 40);  // a dodge keeps the stick: a roll that way
}

void Menu() {
    PadActions::State s;
    Read r = Read1(s, 1000, true, true, true, true);
    CHECK(!Circle(r) && !r.at_once && s.began == 0);
    // Out of the menu with the dodge still held: no tap (it was pressed in the menu).
    CHECK(!Circle(Read1(s, 1020, true, false, false)));
    // A tap cut short by a menu opening ends there.
    PadActions::State t;
    Read1(t, 1000, true, false, false);
    Read1(t, 1005, true, false, false, true);
    CHECK(t.began == 0 && !Circle(Read1(t, 1010, true, false, false)));
}
}  // namespace

int main() {
    DodgeTap();
    StepFollowsFrames();
    Sprint();
    DodgeWhileSprinting();
    Backstep();
    Menu();
    std::puts("PASS: pad actions (dodge tap, step length from frame gaps, sprint at once and its tail, dodge while "
              "sprinting, backstep with the stick at rest, menus)");
}
