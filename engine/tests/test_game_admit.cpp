// SPDX-License-Identifier: GPL-3.0-or-later
// The party port's game-datagram gate (net/party_game_admit.h): who may reach the game's sockets.
// Build and run: ninja -C out/gpu game-admit-test && out/gpu/game-admit-test.exe
#include "net/party_game_admit.h"

#include <cstdio>
#include <cstdlib>
#include <set>

using bbnet::udp::GameAdmit;
using Clock = GameAdmit::Clock;

static int g_fail = 0;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                      \
            ++g_fail;                                                             \
        }                                                                         \
    } while (0)

// Network order of a.b.c.d on a little-endian host: a is the lowest byte.
static std::uint32_t ip(int a, int b, int c, int d) {
    return static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b) << 8 | static_cast<std::uint32_t>(c) << 16 |
           static_cast<std::uint32_t>(d) << 24;
}

int main() {
    const auto t0 = Clock::now();
    const std::uint32_t member = ip(10, 8, 0, 2), stranger = ip(203, 0, 113, 9), other = ip(10, 8, 0, 3);
    {   // not armed (single player, no runtime): nothing is judged, as before the gate
        GameAdmit g;
        CHECK(!g.armed());
        CHECK(g.allow(stranger, t0));
        CHECK(g.refused() == 0);
    }
    {   // armed, no link yet: only loopback; a stranger and a would-be member are both refused
        GameAdmit g;
        g.arm([](std::uint32_t) { return false; });
        CHECK(g.allow(ip(127, 0, 0, 1), t0));
        CHECK(!g.allow(stranger, t0));
        CHECK(!g.allow(member, t0));
        CHECK(g.refused() == 2);
    }
    {   // test aid: loopback judged like any address (the smoke games all sit on 127.0.0.1)
        GameAdmit g;
        g.set_judge_loopback(true);
        std::set<std::uint32_t> roster{ip(127, 0, 0, 1)};
        g.arm([&](std::uint32_t a) { return roster.count(a) != 0; });
        CHECK(g.allow(ip(127, 0, 0, 1), t0));
        roster.clear();
        CHECK(!g.allow(ip(127, 0, 0, 1), t0 + std::chrono::seconds(5)));
        CHECK(!g.allow(ip(127, 0, 0, 2), t0));
    }
    {   // host side: the roster's addresses
        GameAdmit g;
        std::set<std::uint32_t> roster{member};
        g.arm([&](std::uint32_t a) { return roster.count(a) != 0; });
        CHECK(g.allow(member, t0));
        CHECK(!g.allow(stranger, t0));
        CHECK(!g.allow(other, t0));
        const auto later = t0 + std::chrono::seconds(2);  // past the kept answers
        roster.insert(other);  // an invader's link comes up
        CHECK(g.allow(other, later));
        roster.erase(other);   // and goes down
        CHECK(!g.allow(other, later + std::chrono::seconds(2)));
    }
    {   // guest side: the host by the callback, the other members as the game registers them (add_known)
        GameAdmit g;
        const std::uint32_t host = ip(192, 168, 1, 5);
        g.arm([host](std::uint32_t a) { return a == host; });
        CHECK(g.allow(host, t0));
        CHECK(!g.allow(other, t0));
        g.add_known(other);
        CHECK(g.allow(other, t0));
        CHECK(!g.allow(stranger, t0));
        g.clear_known();
        CHECK(!g.allow(other, t0));
    }
    {   // relayed, IPv6-routed and aliased datagrams: the caller judges the primary address they map to.
        // Here: the same gate with the primary the route table would give (a member), and with an unknown source.
        GameAdmit g;
        g.arm([&](std::uint32_t a) { return a == member; });
        CHECK(g.allow(member, t0));        // a member relay frame unwrapped to the member's key
        CHECK(!g.allow(stranger, t0));     // the same relay path from someone who is not in the party
        // an IPv6 source becomes its IPv4 key in the route table; a key nobody holds is a stranger
        CHECK(!g.allow(ip(100, 64, 0, 1), t0));
    }
    {   // the report names every refused source once a minute, with its count
        GameAdmit g;
        g.arm([](std::uint32_t) { return false; });
        for (int i = 0; i < 5; ++i) g.allow(stranger, t0);
        g.allow(other, t0);
        auto r = g.take_report(t0);
        CHECK(r.size() == 2);
        std::uint64_t n = 0;
        for (auto& x : r)
            if (x.addr == stranger) n = x.count;
        CHECK(n == 5);
        CHECK(g.take_report(t0).empty());                      // nothing new
        g.allow(stranger, t0 + std::chrono::seconds(10));
        CHECK(g.take_report(t0 + std::chrono::seconds(10)).empty());  // under a minute since the last line
        r = g.take_report(t0 + std::chrono::seconds(61));
        CHECK(r.size() == 1 && r[0].count == 1);
        CHECK(g.refused() == 7);
    }
    {   // many strangers cannot grow the tables
        GameAdmit g;
        g.arm([](std::uint32_t) { return false; });
        for (std::uint32_t i = 1; i <= 5000; ++i) g.allow(ip(1 + (i >> 16), (i >> 8) & 255, i & 255, 7), t0);
        CHECK(g.take_report(t0).size() <= GameAdmit::kMaxSources);
        CHECK(g.refused() == 5000);
        for (std::uint32_t i = 0; i < 1000; ++i) g.add_known(ip(20, 0, i >> 8, i & 255));
        // known list is capped: an address past the cap is refused
        CHECK(!g.allow(ip(20, 0, 3, 200), t0));
    }
    {   // the callback is asked once per address per second (it walks the roster under the link's locks)
        GameAdmit g;
        int calls = 0;
        std::set<std::uint32_t> roster;
        g.arm([&](std::uint32_t a) { ++calls; return roster.count(a) != 0; });
        roster.insert(member);
        for (int i = 0; i < 1000; ++i) CHECK(g.allow(member, t0 + std::chrono::milliseconds(i / 2)));  // 0..499 ms
        CHECK(calls == 1);
        for (int i = 0; i < 1000; ++i) CHECK(!g.allow(stranger, t0 + std::chrono::milliseconds(i / 10)));  // 0..99 ms
        CHECK(calls == 2);
        CHECK(g.allow(member, t0 + std::chrono::milliseconds(1001)));  // asked again after a second
        CHECK(calls == 3);
        roster.erase(member);  // it left: refused once the answer has expired
        CHECK(g.allow(member, t0 + std::chrono::milliseconds(1500)));
        CHECK(!g.allow(member, t0 + std::chrono::milliseconds(2100)));
        CHECK(!g.allow(other, t0 + std::chrono::seconds(3)));  // a stranger...
        roster.insert(other);  // ...who has just joined is refused for at most a quarter of a second
        CHECK(g.allow(other, t0 + std::chrono::seconds(3) + std::chrono::milliseconds(251)));
        g.arm([](std::uint32_t) { return false; });  // arming again forgets what was answered
        CHECK(!g.allow(other, t0 + std::chrono::seconds(3) + std::chrono::milliseconds(252)));
    }
    {   // the cache is bounded
        GameAdmit g;
        g.arm([](std::uint32_t) { return true; });
        for (std::uint32_t i = 1; i <= 3000; ++i) CHECK(g.allow(ip(30, i >> 8, i & 255, 1), t0));
    }
    {   // disarm: judged no more
        GameAdmit g;
        g.arm([](std::uint32_t) { return false; });
        CHECK(!g.allow(stranger, t0));
        g.disarm();
        CHECK(g.allow(stranger, t0));
    }
    if (g_fail) std::printf("game-admit-test: %d FAILED\n", g_fail);
    else std::printf("game-admit-test: all passed\n");
    return g_fail ? 1 : 0;
}
