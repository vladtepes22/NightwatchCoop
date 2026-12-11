// SPDX-License-Identifier: GPL-3.0-or-later
// Boss fight effects the whole party carries (wetnurse083), the game side. Rules and wire: party_fightfx_rules.h.
#pragma once

#include "party_fightfx_rules.h"

#include <cstdint>
#include <string>

struct GameSnapshot;

namespace party {
class PartyLink;
}

namespace coop::fightfx {

/// The EMEVD dispatch hook (the game's event thread): a "has SpEffect" condition record (4[5]) is about to run.
void NoteEffectWait(std::uint64_t event, std::uint64_t instr, int event_id);
/// The link's callback thread: EVENT fight_fx from `slot`.
void OnEvent(int slot, const std::string& body);
/// Main thread, once a frame (the director).
void Tick(const GameSnapshot& s, party::PartyLink* link, bool in_world);

}  // namespace coop::fightfx
