// SPDX-License-Identifier: GPL-3.0-or-later
// UPnP port mapping for the party host, spoken directly to the router (no Windows UPnP service:
// that one finds nothing on a network Windows marks Public, and its search leaves by whichever
// adapter Windows picks, often a VPN's):
//  - the search (SSDP M-SEARCH) goes out of the default route's adapter, the adapter of the game's
//    own address and every other up adapter with a LAN address, each from a socket bound to it;
//  - the router's description gives the WAN connection service, whose SOAP actions map TCP + UDP
//    of the party port to this PC, description "Bloodborne party" (text side: upnp_rules.h);
//  - the mappings have a lease that is renewed while the game runs (permanent on routers that
//    take nothing else) and are removed again on stop(). Only a mapping that is ours (our
//    description, this PC as the internal client) is ever replaced or removed; a port the router
//    already forwards to another device is reported as a conflict and left alone.
// A router can take seconds to answer, so all of it runs on a background thread and callers only
// ever wait with a timeout. BB_PARTY_UPNP=0 disables it. No admin rights, no Windows setting changed.
// Non-Windows: always reports "not available".
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "upnp_rules.h"

namespace party {

struct UpnpResult {
    bool done = false;         // the attempt finished (successfully or not)
    bool ok = false;           // both mappings are in place
    bool disabled = false;     // BB_PARTY_UPNP=0
    std::string external_ip;   // when the router reports it (may be empty even when ok)
    std::string message;       // human-readable outcome, e.g. the manual port-forward hint
    upnp::Outcome outcome = upnp::Outcome::Pending;  // which case `message` describes
    int error = 0;             // the router's UPnP error code when it said no (606, 718, ...)
    std::string local_ip;      // this PC's address towards the router (the mapping's internal client)
    std::string router;        // the router's address ("" = none answered)
    bool permanent = false;    // the router took only a mapping without a lease
};

class UpnpMapper {
public:
    UpnpMapper();
    ~UpnpMapper();  // stop()
    UpnpMapper(const UpnpMapper&) = delete;
    UpnpMapper& operator=(const UpnpMapper&) = delete;

    // Starts mapping `port` (TCP and UDP, external = internal) to this PC. `local_ip` (dotted IPv4;
    // empty = best_local_ipv4()) names an adapter to search from besides the default route's; the
    // mapping goes to the address this PC has towards the router that answered. Returns immediately.
    void start(std::uint16_t port, const std::string& local_ip = {});
    // Waits up to timeout_ms for the attempt; returns the state at that point (done = false on
    // timeout: the message then already carries the manual port-forward hint).
    UpnpResult wait(int timeout_ms);
    UpnpResult result() const;
    // Removes the mappings (waits up to timeout_ms for the router; a hung thread is abandoned).
    void stop(int timeout_ms = 3000);

    static bool enabled_by_env();  // BB_PARTY_UPNP != "0"
    static std::string manual_hint(std::uint16_t port);  // "forward UDP+TCP port N to this PC"

    // For a start with UPnP off: removes, in the background, a mapping of `port` that an earlier
    // session of the game on this PC left in the router (a crash, or a router that kept it).
    // `log` gets one line when a mapping was removed or the router would not remove it; nothing
    // otherwise. Does nothing when the game's address is loopback (local tests).
    static void remove_leftover(std::uint16_t port, std::function<void(const std::string&)> log = {});

    struct State;  // shared with the (possibly abandoned) worker thread

private:
    std::shared_ptr<State> state_;
};

// The router conversation itself (blocking, each call bounded by its timeout): what UpnpMapper
// runs on its thread, also used by the live check tool (tests/upnp_live_check.cpp).
namespace upnp {

struct Gateway {
    Url control;              // the WAN connection service's control URL
    std::string service_type;
    std::string local_ip;     // this PC's address on the connection to the router
    std::string external_ip;  // GetExternalIPAddress ("" when the router reports none)
};

struct Search {
    std::vector<std::string> adapters;  // the local addresses searched from, in order
    std::string answered_on;            // the one whose search the gateway answered ("" = none)
    std::string location;               // the description URL that was used
};

// Finds the gateway (see the file comment for the adapters). False when none answered
// (search->answered_on empty) or the one that answered gave no usable description / SOAP answer.
// `cancel` set from another thread ends it early.
bool discover(const std::string& game_ip, int timeout_ms, Gateway* out, Search* search = nullptr,
              const std::atomic<bool>* cancel = nullptr);

// Each returns 0, the router's UPnP error code, or kNoAnswer. `protocol`: "UDP" / "TCP".
int get_mapping(const Gateway& gw, std::uint16_t port, const char* protocol, MappingEntry* out);
int add_mapping(const Gateway& gw, std::uint16_t port, const char* protocol, const std::string& description,
                std::uint32_t lease_seconds);
int delete_mapping(const Gateway& gw, std::uint16_t port, const char* protocol);

}  // namespace upnp

}  // namespace party
