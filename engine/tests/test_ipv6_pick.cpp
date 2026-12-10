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

static Candidate cand(Ip a, std::uint32_t pref, std::uint32_t valid, bool mac, const char* adapter = "Ethernet") {
    Candidate c;
    c.ip = a;
    c.preferred_lifetime = pref;
    c.valid_lifetime = valid;
    c.mac_based = mac;
    c.adapter = adapter;
    return c;
}

int main() {
    const Ip mac = ip(0x2a, 0x02, 1), temp = ip(0x2a, 0x02, 2), temp2 = ip(0x2a, 0x02, 3);
    {   // run 2's case: equal lifetimes, the MAC-based address first; Windows sends from the temporary one
        std::vector<Candidate> c{cand(mac, 1063, 7027, true), cand(temp, 1063, 7027, false)};
        auto p = ipv6pick::pick(c, temp);
        CHECK(p.chosen && p.chosen->ip == temp && p.from_os);
    }
    {   // no OS answer (no IPv6 route): never the MAC-based address while a temporary one exists, even on a tie
        std::vector<Candidate> c{cand(mac, 1063, 7027, true), cand(temp, 1063, 7027, false)};
        auto p = ipv6pick::pick(c, std::nullopt);
        CHECK(p.chosen && p.chosen->ip == temp && !p.from_os);
        std::vector<Candidate> d{cand(mac, 10, 20, true), cand(temp, 5000, 9000, false)};  // shorter-lived MAC one
        p = ipv6pick::pick(d, std::nullopt);
        CHECK(p.chosen && p.chosen->ip == temp);
    }
    {   // only a MAC-based address: it is still the PC's address
        std::vector<Candidate> c{cand(mac, 1063, 7027, true)};
        auto p = ipv6pick::pick(c, std::nullopt);
        CHECK(p.chosen && p.chosen->ip == mac);
    }
    {   // several temporary addresses: the OS choice wins over the shortest-lived one
        std::vector<Candidate> c{cand(temp, 100, 200, false), cand(temp2, 900, 1000, false)};
        auto p = ipv6pick::pick(c, temp2);
        CHECK(p.chosen && p.chosen->ip == temp2 && p.from_os);
        p = ipv6pick::pick(c, std::nullopt);
        CHECK(p.chosen && p.chosen->ip == temp);
    }
    {   // the OS answer is not one of ours (a virtual adapter's, skipped by the scan): fall back
        std::vector<Candidate> c{cand(temp, 100, 200, false)};
        auto p = ipv6pick::pick(c, ip(0x2a, 0x02, 9));
        CHECK(p.chosen && p.chosen->ip == temp && !p.from_os);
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
