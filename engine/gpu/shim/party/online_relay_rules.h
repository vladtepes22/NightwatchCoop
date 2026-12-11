// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort, the game's decisions (online_relay.h runs them; net/party_srelay.h carries the
// datagrams). Pure rules for the native test party-srelay-test.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace party::online::relay {

/// What the relay did for this game, for party_status.json "relay" and the failed join's verdict:
/// Off (the player's switch), NotAvailable (no token: the launcher's online features are off, the Worker has no relay,
/// or the party key is one the relay could know), Trying, Worked (it carries or carried the link), Failed.
enum class Outcome : std::uint8_t { None, Off, NotAvailable, Trying, Worked, Failed };
const char* OutcomeWord(Outcome o);  // "", "off", "unavailable", "trying", "worked", "failed"

/// A guest whose link has been down this long tries the relay: kEngageAloneS while no member relay is being tried (the
/// usual first join), kEngageLateS otherwise (the member relays join the round at 20 s and get their turn first).
constexpr double kEngageAloneS = 8.0;
constexpr double kEngageLateS = 40.0;
bool ShouldEngage(double down_s, bool member_relay_busy);

/// The relay token from the launcher (b64u, exactly 90 bytes, canonical: no padding, unused bits zero).
constexpr std::size_t kTokenLen = 90;
bool ParseToken(const std::string& text, std::vector<std::uint8_t>* out);
/// The relay's address as the launcher resolved it: "a.b.c.d:port" (network order out). No names: the launcher resolves.
bool ParseAddr(const std::string& text, std::uint32_t* addr_nbo, std::uint16_t* port_nbo);

/// The end-to-end key comes from the party's relay key: from the code's secret, or from the password. A plain address
/// without a password has neither (anyone could compute it), so the relay is not used then.
inline bool KeyUsable(bool plain_code, bool have_password) { return !plain_code || have_password; }

/// The switch: BB_PARTY_SERVER_RELAY ("1" / "0", set by the launcher from its "party_relay" option) wins over the ini
/// key party_server_relay; on by default. `env`: the variable's value (nullptr: unset).
bool SwitchOn(const char* env, bool ini);

/// The guest's path word for party_status.json "path": "relay" while the relay carries the party link, else "".
inline const char* PathWord(bool linked, bool carrying) { return linked && carrying ? "relay" : ""; }

}  // namespace party::online::relay
