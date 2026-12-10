// Nightwatch online features, game side: the launcher's in-game YES / NO questions and the game -> launcher request
// file (work/briefs/friends.md D, F). Rules: online_ask_rules.h.
#pragma once

#include "online_ask_rules.h"

#include <cstdint>
#include <string>

namespace party::online {

/// Any thread (the launcher command file): queue a question. False when refused (bad id / kind, full, repeated). A
/// MoveHost question is parked instead (ParkedAsk: a banner, opened from the System menu).
bool Enqueue(const Ask& a);
/// The parked move request (any thread): its asker's name; false when none waits.
bool ParkedRequest(std::string* who);
/// The player opened it (the menu row, any thread): the question opens once the menu is closed. False when none waits.
bool OpenParked();
/// Main thread (Tick): the parked request that just came (once, for the banner) / the one the player opened.
bool TakeFreshParked(Ask* out);
bool TakeOpenedParked(Ask* out);
/// Any thread (party_command.json "online_host"): what the launcher says about the host of this join (`id` must be
/// BB_ONLINE_JOIN_ID); the title asks about the VPN only while it says live.
void SetHostWord(const std::string& id, bool live);
HostWord GetHostWord();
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
