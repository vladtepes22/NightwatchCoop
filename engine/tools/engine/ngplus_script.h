// SPDX-License-Identifier: GPL-3.0-or-later
// Manual NG+: after an ending the game stays in this cycle; the Doll offers the next one. Two edits of the Hunter's
// Dream's own files as they load, both found by their content so a mod's copies take them too:
// - its events (m21_00_00_00.emevd): each ending event (the three that step the game cycle, 2003[21]) leaves out the
//   cycle step and what goes with it while kOn is on, marks the ending as waiting instead and clears the arena; a new
//   event takes the step once the Doll was asked (kPicked), a second clears the arena again on every load.
// - the Doll's talk script (t210304): a row in each menu with a level-up, listed while an ending waits.
// With kOn off (the setting, or no engine at all) every ending runs as the game's own.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ngplus {
// The engine (shim/engine/ngplus.cpp) keeps kOn equal to the setting, every frame in the world: a per-player Doll
// talk flag (721001xx: 72100191 is unused by the game), never_sync in the party flag table.
constexpr std::uint32_t kOn = 72100191;
// The Dream's own flags (12100730..12100737 are unused by the game and by Nocturne): an ending waits for the next
// cycle; which ending it was (Yharnam Sunrise, Honoring Wishes, Childhood's Beginning); the Doll was asked for it.
// All never_sync: a guest's pick never moves the host's world, and the host's ending never marks a guest's save.
constexpr std::uint32_t kWaiting = 12100730, kSunrise = 12100731, kHonoring = 12100732, kChildhood = 12100733,
                        kPicked = 12100734;
// The two new events (their ids are flags too, set when they end: unused like the flags above).
constexpr std::int64_t kClearArena = 12100736, kNextCycle = 12100737;
constexpr std::int32_t kTextRow = 14000337, kTextBegin = 14000338, kTextNotYet = 14000339;
}

// The Dream's events, decompressed (m21_00_00_00.emevd); refused (unchanged) unless it holds the three ending events
// in the shape the game's own have. 1.09's own file gives a known result.
bool ngplus_events(std::vector<std::uint8_t>& emevd, std::string* why);
// The Doll's talk script (after Rebirth's edit, talk_menu.h): the row in each of her menus with a level-up.
bool ngplus_doll_script(std::vector<std::uint8_t>& esd, std::string* why);
