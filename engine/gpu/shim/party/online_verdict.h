// Nightwatch online features, game side: what this game measured about the network, for the verdict of a failed direct
// join (online_verdict_rules.h). party_runtime.cpp sets it when the guest's / host's NAT check is done; online_ask.cpp
// (the guest's title), online_signals.cpp (F2 row 9) and party_runtime.cpp (the host's punch) read it. Any thread.
#pragma once

#include "online_verdict_rules.h"

#include <cstdint>

namespace party::online {

/// Guest: its NAT, whether it has an IPv6 endpoint (a BBG6 code) and whether the host's party code carries IPv6.
void SetGuestFacts(verdict::Nat nat, bool own_ipv6, bool host_ipv6);
/// Host: its NAT, whether its party port is open to the Internet, the UPnP outcome, IPv6 in its code, the port.
void SetHostFacts(verdict::Nat nat, bool port_open, verdict::Upnp upnp, bool ipv6, std::uint16_t port);
/// The facts as this side knows them (guest: stage NoLink, the host's port did not answer; host: host_side).
verdict::Facts GuestFacts();
verdict::Facts HostFacts();

}  // namespace party::online
