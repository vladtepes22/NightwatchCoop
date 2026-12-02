// SPDX-License-Identifier: GPL-3.0-or-later
// Rows added to a talk script's menu (the Doll's: Rebirth, and other Nightwatch options) by its shape, not by its
// bytes, so an edit lands on the game's script and on a mod's alike. Edits chain: each reads the script the one before
// wrote (talk_menu::Edit), takes the next free state ids of the group and the lowest free row slot.
#pragma once
#include "esd.h"

#include <cstdint>
#include <string>
#include <vector>

namespace talk_menu {

// A menu with a level-up entry: the state that lists the rows (c1_19 ..., then one way on to the choice), the choice
// (shows the list with a c1_10 / c1_76 and reads the pick into register 0 in its first condition), the level-up state
// (c1_31) and the state the level-up goes on to when it closes (`back`: where an added entry ends too).
struct Menu {
    std::int64_t group = 0;
    esd::Ref rows = esd::kNone, choice = esd::kNone, back = esd::kNone;
    esd::Ref show = esd::kNone;   // the choice's command that shows the list (copied for an entry's own lists)
    esd::Ref leave = esd::kNone;  // the Leave row (slot 50) among the rows' commands, kept last; kNone if there is none
};

// Every such menu of the script, in group order (the Doll: her full menu and her level-up-only one).
std::vector<Menu> LevelUpMenus(const esd::Script& s);
// The lowest row slot from 1 that no state of the menu's group lists and its choice does not pick (50 is Leave's).
std::int64_t FreeSlot(const esd::Script& s, const Menu& m);
// The next unused state id of the group.
std::int64_t NextStateId(const esd::Script& s, std::int64_t group);
// The row `text` on `slot`, listed while `shown` holds, before Leave; `first` is the first of its three new state ids (gate, row, Leave).
void AddRow(esd::Script& s, const Menu& m, std::int64_t first, std::int64_t slot, std::int32_t text, const esd::Bytes& shown);
// The choice goes to `to` on `slot` (right after its first condition, which reads the pick).
void Choose(esd::Script& s, const Menu& m, std::int64_t slot, esd::Ref to);

// Reads `bytes`, lets `edit` change the script and writes it back, read again to prove it is whole.
bool Edit(std::vector<std::uint8_t>& bytes, std::string* why, bool (*edit)(esd::Script&, std::string*));

}
