// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort in the running party (net/party_srelay.h carries the datagrams; the rules are in
// online_relay_rules.h). Switch: bbport.ini party_server_relay / BB_PARTY_SERVER_RELAY (on by default; the launcher sets
// it from its "Relay to Frankfurt server as a last measure" option). Without a token nothing here runs: the launcher
// gets one from the Worker (PROTOCOL.md 11) and hands it over by BB_PARTY_RELAY_TOKEN + BB_PARTY_RELAY_ADDR at start or
// by the "relay_token" command (party_command.json) while the game runs.
// An invader of a party with a password (the launcher's invade request, PROTOCOL.md 3.4) has no party code: the host's
// launcher makes a one-off secret per invader, hands it to the host's game ("relay_invader" command) and, sealed, to the
// invader's launcher, which starts its game with BB_PARTY_RELAY_KEY beside a token and the relay's address. That secret
// keys one relay session (net/party_srelay.h tickets), and the party link takes only an invader's HELLO from it.
//  - host: registers with the relay while it hosts with a token (a keepalive every 20 s, nothing else);
//  - guest: tries the relay once its link has been down for a while (online_relay_rules.h ShouldEngage), keeps it while
//    it carries the link, and goes direct again whenever the host's party port answers (party_srelay.h).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#include "online_relay_rules.h"

namespace party::online::relay {

/// The runtime's log and Network line (party_runtime.cpp, before Host/GuestStart).
void Configure(std::function<void(const std::string&)> log, std::function<void(const std::string&)> network);
/// Host: after the link listens. `secret`: the party code's secret (the end-to-end key comes from it or the password).
void HostStart(bool loopback, const std::string& password, const std::array<std::uint8_t, 8>& secret);
/// Host: the party got a new code (party_runtime new_code_impl): the end-to-end key follows its secret.
void HostNewSecret(const std::string& password, const std::array<std::uint8_t, 8>& secret);
/// Guest: before the link dials (host key network order address, host order port). `invader`: this game joins as an
/// invader, whose link does not keep dialing (a refused dial ends it; its retries are new links on a socket of their
/// own): the relay is tried from the first dial on, and the direct probes move the session to the direct path when
/// the host's port answers.
void GuestStart(const std::string& password, const std::array<std::uint8_t, 8>& secret, bool plain_code,
                std::uint32_t host_addr_nbo, std::uint16_t host_port, bool invader = false);
/// Guest: the link connected (true) or is down / trying (false).
void GuestLink(bool connected);
/// A token from the launcher (b64u) and the relay's address ("a.b.c.d:port"); `from` names the source for the log.
/// False when malformed. Any thread.
bool SetToken(const std::string& token, const std::string& addr, const char* from);
/// Host: an invader's one-off relay secret from the launcher (64 hex digits). False when malformed or not usable now
/// (not hosting, or not registered with a relay). Any thread.
bool AddInvader(const std::string& key);
/// Host: the link endpoint (network order) is a relay session that proved an invader's secret, not the party's key.
bool InvaderOnly(std::uint32_t addr_nbo, std::uint16_t port_nbo);
/// The party link's UDP route hint for the host key: 2 (UDP at once) while the relay is in use for it, else 0.
int RouteHint(std::uint32_t addr_nbo, std::uint16_t port_nbo);
/// Guest: the relay carries the link now.
bool Carrying();
/// Guest: "UDP through the relay server (...)" for the "network path" line; "" while it does not carry.
std::string GuestPathText();
/// Guest: what the relay did in this run; *why: the failure's text (Failed).
Outcome GuestOutcome(std::string* why = nullptr);
/// Host: relayed guests now (confirmed sessions; on the direct path or not).
int HostGuests();
/// Host: "registered", "failed", "off", "unavailable" or "" (not hosting) for party_status.json "relay".
const char* HostWord();
/// party_status.json fields (seamless_launcher.cpp): "path", "relay", "relay_guests".
std::string StatusPath();
std::string StatusRelay();
void Stop();

}  // namespace party::online::relay
