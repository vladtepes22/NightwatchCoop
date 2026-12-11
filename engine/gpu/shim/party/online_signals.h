// Nightwatch online features, game side: the connection signals of F2 rows 9, 10, 11 (work/briefs/friends.md), the
// game's half. Rules: online_signals_rules.h. Only for a guest started with BB_ONLINE_HELP=1 (the launcher can move the
// party: online features on, an Internet party with a mailbox).
#pragma once

#include <cstdint>

namespace party::online::signals {

/// Game main thread, once a frame (online::Tick): reads the party board, the socket layer's counters and the peers twice a
/// second. Row 9 / 11 ask this player in game (kinds no_traffic / drops: YES = the launcher's "ask the host to move", as
/// the title's unreachable YES, but this game keeps playing until the host's yes); row 10 writes a "peer_lost" signal for
/// the launcher. Each at most once per game.
void Tick(double now, bool world_up);

/// Any thread (party_runtime.cpp, the guest's link): the reconnect's WELCOME did not resume our session (the host
/// restarted: crash or exit-75 relaunch). Row 11 does not count that drop.
void NoteHostRestart();

}  // namespace party::online::signals
