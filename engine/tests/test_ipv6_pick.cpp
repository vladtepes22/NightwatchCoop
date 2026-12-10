// The IPv6 address a party code carries (net/party_ipv6_pick.h). ninja -C out/gpu party-ipv6-pick-test
#include "net/party_ipv6_pick.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

using ipv6pick::Candidate;
using Ip = std::array<std::uint8_t, 16>;

static Ip ip(std::uint8_t a0, std::uint8_t a1, std::uint8_t tail) {
    Ip b{};
    b[0] = a0;
    b[1] = a1;
    b[15] = tail;
    return b;
}

static Candidate cand(Ip a, std::uint32_t pref, std::uint32_t valid, bool mac, bool routed = true) {
    Candidate c;
    c.ip = a;
    c.preferred_lifetime = pref;
    c.valid_lifetime = valid;
    c.mac_based = mac;
    c.adapter = "Ethernet";
    c.routed = routed;
    return c;
}

int main() {
    const Ip mac = ip(0x2a, 0x02, 1), temp = ip(0x2a, 0x02, 2), temp2 = ip(0x2a, 0x02, 3);
    {   // run 2's case: equal lifetimes, the MAC-based address first; Windows sends from the temporary one
        std::vector<Candidate> c{cand(mac, 1063, 7027, true), cand(temp, 1063, 7027, false)};
        auto p = ipv6pick::pick(c, temp);
        CHECK(p.chosen && p.chosen->ip == temp && p.from_os);
    }
    const Ip vpn = ip(0x2a, 0x02, 9);  // what Windows sends from when a virtual adapter owns the default route
    {   // Windows sends from a virtual adapter's address (skipped by the scan): never the MAC-based address while a
        // temporary one exists, even on a tie
        std::vector<Candidate> c{cand(mac, 1063, 7027, true), cand(temp, 1063, 7027, false)};
        auto p = ipv6pick::pick(c, vpn);
        CHECK(p.chosen && p.chosen->ip == temp && !p.from_os && !p.no_route);
        std::vector<Candidate> d{cand(mac, 10, 20, true), cand(temp, 5000, 9000, false)};  // shorter-lived MAC one
        p = ipv6pick::pick(d, vpn);
        CHECK(p.chosen && p.chosen->ip == temp);
    }
    {   // only a MAC-based address: it is still the PC's address
        std::vector<Candidate> c{cand(mac, 1063, 7027, true)};
        auto p = ipv6pick::pick(c, vpn);
        CHECK(p.chosen && p.chosen->ip == mac);
    }
    {   // several temporary addresses: the OS choice wins over the shortest-lived one
        std::vector<Candidate> c{cand(temp, 100, 200, false), cand(temp2, 900, 1000, false)};
        auto p = ipv6pick::pick(c, temp2);
        CHECK(p.chosen && p.chosen->ip == temp2 && p.from_os);
        p = ipv6pick::pick(c, vpn);
        CHECK(p.chosen && p.chosen->ip == temp);
    }
    {   // an adapter with a global address but no IPv6 route (a prefix without a default router): no address at all,
        // whatever the lifetimes say; the codes then carry no IPv6 address
        std::vector<Candidate> c{cand(mac, 1063, 7027, true, false), cand(temp, 1063, 7027, false, false)};
        auto p = ipv6pick::pick(c, std::nullopt);
        CHECK(!p.chosen && p.no_route);
        std::vector<Candidate> one{cand(temp, 100, 200, false, false)};
        p = ipv6pick::pick(one, std::nullopt);
        CHECK(!p.chosen && p.no_route);
    }
    {   // the route is back: the same address is taken again
        std::vector<Candidate> c{cand(mac, 1063, 7027, true), cand(temp, 1063, 7027, false)};
        auto p = ipv6pick::pick(c, temp);
        CHECK(p.chosen && p.chosen->ip == temp && p.from_os && !p.no_route);
    }
    {   // two adapters, Windows sends from a virtual one: only the adapter with a route counts, MAC-based or not
        std::vector<Candidate> c{cand(temp, 100, 200, false, false), cand(mac, 900, 1000, true, true)};
        auto p = ipv6pick::pick(c, vpn);
        CHECK(p.chosen && p.chosen->ip == mac && !p.from_os && !p.no_route);
        c[1].routed = false;
        p = ipv6pick::pick(c, vpn);
        CHECK(!p.chosen && p.no_route);
    }
    {   // the address advertised before stays for the session: also when Windows prefers a newer temporary address,
        // and when it is deprecated by then (preferred lifetime 0, still valid)
        std::vector<Candidate> c{cand(mac, 900, 1000, true), cand(temp, 0, 500, false), cand(temp2, 900, 1000, false)};
        auto p = ipv6pick::pick(c, temp2, temp);
        CHECK(p.chosen && p.chosen->ip == temp && p.kept && !p.from_os);
        p = ipv6pick::pick(c, temp2, temp2);
        CHECK(p.chosen && p.chosen->ip == temp2 && p.kept && p.from_os);
        p = ipv6pick::pick(c, temp2);  // nothing advertised yet: a deprecated address is never a new choice
        CHECK(p.chosen && p.chosen->ip == temp2 && !p.kept && p.from_os);
    }
    {   // not kept: no longer assigned (not in the scan), no longer valid, or without a route; then the usual choice
        std::vector<Candidate> c{cand(mac, 900, 1000, true), cand(temp2, 900, 1000, false)};
        auto p = ipv6pick::pick(c, temp2, temp);
        CHECK(p.chosen && p.chosen->ip == temp2 && !p.kept && p.from_os);
        std::vector<Candidate> d{cand(temp, 0, 0, false), cand(temp2, 900, 1000, false)};
        p = ipv6pick::pick(d, temp2, temp);
        CHECK(p.chosen && p.chosen->ip == temp2 && !p.kept);
        std::vector<Candidate> e{cand(temp, 900, 1000, false, false), cand(temp2, 900, 1000, false)};
        p = ipv6pick::pick(e, temp2, temp);
        CHECK(p.chosen && p.chosen->ip == temp2 && !p.kept);
        std::vector<Candidate> f{cand(temp, 900, 1000, false, false)};  // no route at all: nothing, kept or not
        p = ipv6pick::pick(f, std::nullopt, temp);
        CHECK(!p.chosen && p.no_route);
        Ip ula = ip(0xfd, 0x00, 1);
        std::vector<Candidate> g{cand(ula, 900, 1000, false), cand(temp2, 900, 1000, false)};
        p = ipv6pick::pick(g, temp2, ula);  // never an address that is not eligible
        CHECK(p.chosen && p.chosen->ip == temp2 && !p.kept);
    }
    {   // no address at all is not "no route"
        auto p = ipv6pick::pick({}, std::nullopt);
        CHECK(!p.chosen && !p.no_route);
    }
    {   // Teredo, 6to4, link-local and ULA are never advertised; nor a deprecated address
        Ip teredo{}; teredo[0] = 0x20; teredo[1] = 0x01; teredo[15] = 1;
        Ip six2four = ip(0x20, 0x02, 1), linklocal = ip(0xfe, 0x80, 1), ula = ip(0xfd, 0x00, 1);
        CHECK(!ipv6pick::eligible(teredo) && !ipv6pick::eligible(six2four));
        CHECK(!ipv6pick::eligible(linklocal) && !ipv6pick::eligible(ula));
        std::vector<Candidate> c{cand(teredo, 100, 200, false), cand(six2four, 100, 200, false),
                                 cand(ula, 100, 200, false), cand(temp, 0, 200, false)};
        CHECK(!ipv6pick::pick(c, teredo).chosen);
        CHECK(!ipv6pick::pick(c, temp).chosen);  // preferred lifetime 0 = deprecated
        CHECK(!ipv6pick::pick({}, std::nullopt).chosen);
    }
    std::puts("party-ipv6-pick-test: ok");
    return 0;
}
