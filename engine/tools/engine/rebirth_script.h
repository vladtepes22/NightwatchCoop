// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rebirth {
// The talk script and the engine (shim/engine/rebirth.cpp) talk through these flags. They sit in the Dream's per-player
// talk state (721001xx, unused by the game: 72100195-72100199) and the party flag table keeps them never_sync, so one
// player's Rebirth never reaches another player's game.
constexpr std::uint32_t kReqReset = 72100195, kReqUndo = 72100196, kFail = 72100197, kMenu = 72100198;
// On while Enhancements' Rebirth is (the engine sets it every frame in the world): the menu lists Rebirth only then.
constexpr std::uint32_t kOffered = 72100199;
constexpr std::int32_t kTextOption = 14000332, kTextFail = 14000334,
                       kTextAccept = 14000335, kTextUndo = 14000336;
}

// The Doll's talk script (m21_00_00_00 t210304.esd) with Rebirth in each of her menus with a level-up, found by shape
// (talk_menu.h), so a mod's Doll script takes it too (1.09's own gives a known result); and the Altar of Despair's
// (m24_02_00_00 t242307.esd, 1.09's only), used when the Doll's cannot be edited.
bool rebirth_doll_script(std::vector<std::uint8_t>& esd, std::string* why);
bool rebirth_altar_script(std::vector<std::uint8_t>& esd, std::string* why);
