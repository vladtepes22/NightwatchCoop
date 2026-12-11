// Nightwatch: the launcher -> game command file (user\party_command.json), game side (review T2). The launcher keeps one
// queue per game (launcher Core/Online/GameCommandQueue.cs) and writes every command the game has not acknowledged yet:
//
//   {"v":2,"q":"<8-32 hex, the launcher's queue>","cmds":[{"seq":n,"action":...,...}, ...]}
//
// The game claims the file by renaming it before it reads it (seamless_launcher.cpp Poll), takes the commands above its
// cursor in seq order (Take: a re-sent seq is not applied twice; another queue id starts the cursor again) and acknowledges
// in party_status.json ("cmd_q", "cmd_seq": Ack). A game process starts from the ack its previous process left in
// party_status.json (FromStatus), so a party-loop restart does not apply a command twice. A file without "cmds" is one
// legacy command ({"action":...}: tools/smoke-game.py's quit, older launchers), applied as is.
// Pure rules for seamless_launcher.cpp and its native test (party-online-commands-test).
#pragma once

#include "net/json.h"

#include <cstddef>
#include <string>
#include <vector>

namespace party::online::commands {

constexpr std::size_t kMaxFileBytes = 64 * 1024;  // a larger file is dropped unread (the launcher writes at most 60 KiB)
constexpr std::size_t kMaxCommands = 256;         // per file
constexpr double kMaxSeq = 9007199254740991.0;    // 2^53 - 1: exact in a double

struct Cursor {
    std::string queue;  // the launcher queue the seq belongs to ("" = none yet)
    double seq = 0;     // the highest seq applied
};

/// A queue id: 8 to 32 characters of [0-9a-f].
bool ValidQueue(const std::string& q);

/// The commands of one claimed file to apply now, in seq order (each a {"action":...} object; "seq" left in), moving the
/// cursor to the highest. Entries without a whole seq in 1..kMaxSeq or without an "action" string are skipped; a seq twice
/// in one file is taken once. A file with a bad "q" gives nothing.
std::vector<json::Value> Take(const json::Value& file, Cursor& cursor);

/// The cursor a game process starts with: the ack in the party_status.json its previous process wrote (none: empty).
Cursor FromStatus(const json::Value& status);

/// Writes the cursor into a status object ("cmd_q", "cmd_seq").
void Ack(json::Value& status, const Cursor& cursor);

}  // namespace party::online::commands
