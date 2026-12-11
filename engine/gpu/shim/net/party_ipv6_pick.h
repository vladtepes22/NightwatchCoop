// Which IPv6 address this PC advertises in its party codes (the host's "+6" tail, the guest's BBG6 code, the log's
// "IPv6: on; this PC is [...]"). Pure rule for local_ipv6 (net_socket.cpp) and its native test.
//
// The party's IPv6 socket is bound to [::], so Windows picks the source address of every datagram itself (RFC 6724:
// the temporary privacy address where it makes one). A code must carry that same address: stateful router firewalls
// pass only replies from the exact address a flow went to. The OS's choice is learnt by connecting a UDP socket to a
// public IPv6 address (no packet is sent) and reading its local address; it is kept when it is one of this PC's
// eligible addresses (global unicast, not Teredo / 6to4, on a real adapter that is up). When Windows sends from an
// address that is not eligible (a virtual adapter's), the shortest-lived preferred address is taken, and never the
// MAC-based one (suffix from the link-layer address) while another candidate exists. An address Windows has no route to
// the IPv6 Internet from (an adapter with a prefix but no default router) is never taken: nobody could reach it, and a
// code that carries it makes the other side wait for an attempt that cannot work.
//
// The address stays for the session: once advertised (`keep`), it is taken again while it is still assigned and has a
// route, also when Windows prefers a newer temporary address by then. The party port sets it as the source of every
// IPv6 datagram (net_socket.cpp), so a flow keeps the address the other side's firewall and codes know.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ipv6pick {

struct Candidate {
    std::array<std::uint8_t, 16> ip{};
    std::string adapter;
    std::uint32_t preferred_lifetime = 0;
    std::uint32_t valid_lifetime = 0;
    bool mac_based = false;  // suffix origin: the link-layer address (EUI-64)
    bool routed = true;      // Windows has a route to the IPv6 Internet from this address
};

// Global unicast (2000::/3) and not Teredo (2001::/32) or 6to4 (2002::/16): tunnels that rarely pass.
inline bool eligible(const std::array<std::uint8_t, 16>& b) {
    if ((b[0] & 0xE0) != 0x20) return false;
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0 && b[3] == 0) return false;
    if (b[0] == 0x20 && b[1] == 0x02) return false;
    return true;
}

struct Pick {
    const Candidate* chosen = nullptr;
    bool from_os = false;   // the address Windows sends from
    bool kept = false;      // the address advertised before (`keep`)
    bool no_route = false;  // nothing chosen although an eligible address exists: none has a route
};

// `cands`: preferred or deprecated (DAD done; deprecated: preferred lifetime 0) addresses of up, non-loopback,
// non-tunnel, non-virtual adapters.
// `os_source`: the local address of a UDP socket connected to a public IPv6 address, if any (none: no IPv6 route).
// `keep`: the address advertised earlier in this session, if any.
inline Pick pick(const std::vector<Candidate>& cands, const std::optional<std::array<std::uint8_t, 16>>& os_source,
                 const std::optional<std::array<std::uint8_t, 16>>& keep = std::nullopt) {
    Pick p;
    if (keep && eligible(*keep))
        for (const Candidate& c : cands)
            if (c.ip == *keep && c.valid_lifetime != 0 && c.routed) {
                p.chosen = &c;
                p.kept = true;
                p.from_os = os_source && *os_source == c.ip;
                return p;
            }
    if (os_source && eligible(*os_source))
        for (const Candidate& c : cands)
            if (c.ip == *os_source && c.preferred_lifetime != 0) {
                p.chosen = &c;
                p.from_os = true;
                return p;
            }
    bool any_other = false;
    for (const Candidate& c : cands) {
        if (!eligible(c.ip) || c.preferred_lifetime == 0) continue;
        if (!c.routed) p.no_route = true;
        else if (!c.mac_based) any_other = true;
    }
    for (const Candidate& c : cands) {
        if (!eligible(c.ip) || c.preferred_lifetime == 0 || !c.routed) continue;
        if (c.mac_based && any_other) continue;
        if (!p.chosen || c.preferred_lifetime < p.chosen->preferred_lifetime ||
            (c.preferred_lifetime == p.chosen->preferred_lifetime && c.valid_lifetime < p.chosen->valid_lifetime))
            p.chosen = &c;
    }
    if (p.chosen) p.no_route = false;
    return p;
}

}  // namespace ipv6pick
