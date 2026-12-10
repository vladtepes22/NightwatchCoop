// Nightwatch online features, game side: the launcher's in-game YES / NO questions and the game -> launcher request
// file (work/briefs/friends.md D, F). Rules: online_ask_rules.h.
#pragma once

#include "online_ask_rules.h"

#include <cstdint>
#include <string>

namespace party::online {

/// Any thread (the launcher command file): queue a question. False when refused (bad id / kind, full, repeated).
bool Enqueue(const Ask& a);
/// Any thread: the next waiting question (false: none). Used by Tick.
bool PopAsk(Ask* out);
/// Any thread: the launcher withdrew a question that has not opened yet (an expired invite).
void Cancel(const std::string& id);
/// Game main thread, once a frame (party director): opens the next question when the menu is free, reads the
/// answer. `world_up`: the player is in the world (questions wait during loads and on the title).
void Tick(double now, bool world_up);
/// Any thread: a request the player made in game (the Friends page's Invite), for the launcher.
void Request(const Item& item);
/// The request file's content and its sequence number (changes with every new item).
std::uint64_t RequestsSeq();
std::string RequestsJson();
/// The NG cycle of the world this player is in (0 = the first playthrough, 1..7 = NG+n; -1 unknown), for
/// party_status.json "ng" (the friends status line, the lobby row). Set by Tick in the world; kept after it.
void SetNgCycle(int ng);
int NgCycle();

}  // namespace party::online
