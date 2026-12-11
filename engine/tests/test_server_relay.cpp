// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort (gpu/shim/net/party_srelay.h, gpu/shim/party/online_relay_rules.h): a host and
// guests over a fake relay (tools/relay-server/relay.js's framing, no token check), with the party runtime's own crypto.
#include "net/party_srelay.h"
#include "party/online_relay_rules.h"
#include "party/party_crypto.h"
#include "../gpu/third_party/monocypher/monocypher.h"

#include <cassert>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace udp = bbnet::udp;
namespace rr = party::online::relay;
using udp::ServerRelay;

namespace {

int g_fail = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);  \
            ++g_fail;                                                           \
        }                                                                       \
    } while (0)

std::uint32_t ip(int a, int b, int c, int d) {
    const std::uint8_t x[4] = {static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(c),
                               static_cast<std::uint8_t>(d)};
    std::uint32_t v;
    std::memcpy(&v, x, 4);
    return v;
}
std::uint16_t port(int p) { return static_cast<std::uint16_t>(((p & 0xff) << 8) | (p >> 8)); }

ServerRelay::Crypto crypto_impl() {
    namespace crypto = party::crypto;
    ServerRelay::Crypto c;
    c.generator = [](const std::uint8_t key[32], const std::uint8_t sid[16], std::uint8_t g[32]) {
        crypto::Key k;
        std::memcpy(k.data(), key, 32);
        crypto::cpace_generator(k, sid, g);
    };
    c.x25519 = [](const std::uint8_t s[32], const std::uint8_t p[32], std::uint8_t o[32]) { return crypto::x25519(s, p, o); };
    c.hash = [](const std::uint8_t* d, std::size_t n, std::uint8_t o[32]) {
        const crypto::Key h = crypto::blake2b256(d, n);
        std::memcpy(o, h.data(), 32);
    };
    c.mac = [](const std::uint8_t key[32], const std::uint8_t* d, std::size_t n, std::uint8_t o[16]) {
        crypto::Key k;
        std::memcpy(k.data(), key, 32);
        crypto::mac16(k, d, n, o);
    };
    c.seal = [](const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                const std::uint8_t* t, std::size_t n, std::uint8_t* ci, std::uint8_t mac[16]) {
        crypto_aead_lock(ci, mac, key, nonce, ad, adn, t, n);
    };
    c.open = [](const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                const std::uint8_t* ci, std::size_t n, const std::uint8_t mac[16], std::uint8_t* t) {
        return crypto_aead_unlock(t, mac, key, nonce, ad, adn, ci, n) == 0;
    };
    c.random = [](void* o, std::size_t n) { crypto::random_bytes(o, n); };
    return c;
}

// tools/relay-server/relay.js, reduced: sessions by source, one party, no token check; the address check's cookie is
// a fixed function of the source, and a guest's data must carry its own id.
struct FakeRelay {
    struct Sess {
        int role = 0;
        std::uint32_t peer = 0, addr = 0;
        std::uint16_t port = 0;
    };
    std::uint32_t addr = ip(192, 0, 2, 9);
    std::uint16_t prt = port(9410);
    std::map<std::uint64_t, Sess> by_src;
    std::uint32_t next_peer = 0x100;
    bool down = false;
    int opens_without_cookie = 0, guest_frames_without_id = 0;
    std::vector<std::uint8_t> seen;  // every payload it forwarded (the privacy check)
    static std::vector<std::uint8_t> cookie(std::uint32_t a, std::uint16_t p) {
        std::vector<std::uint8_t> c(8);
        for (int i = 0; i < 8; ++i) c[i] = static_cast<std::uint8_t>(0x5a ^ (a >> (8 * (i % 4))) ^ (p >> (8 * (i % 2))) ^ i);
        return c;
    }
    static std::uint64_t k(std::uint32_t a, std::uint16_t p) { return a | (static_cast<std::uint64_t>(p) << 32); }
    const Sess* host() const {
        for (const auto& [kk, s] : by_src)
            if (s.role == 1) return &s;
        return nullptr;
    }
    void out(std::vector<std::pair<udp::Wire, std::uint64_t>>* q, std::uint32_t a, std::uint16_t p, std::vector<std::uint8_t> d) {
        udp::Wire w;
        w.addr = a;
        w.port = p;
        w.data = std::move(d);
        q->push_back({std::move(w), k(addr, prt)});
    }
    void in(std::uint32_t sa, std::uint16_t sp, const std::vector<std::uint8_t>& d, std::vector<std::pair<udp::Wire, std::uint64_t>>* q) {
        if (down || d.size() < 2 || d[0] != 0xf9) return;
        auto it = by_src.find(k(sa, sp));
        if (d[1] == 'O' && (d.size() == 92 || d.size() == 100)) {
            const std::vector<std::uint8_t> c = cookie(sa, sp);
            if (d.size() == 92 || !std::equal(c.begin(), c.end(), d.begin() + 92)) {
                ++opens_without_cookie;
                std::vector<std::uint8_t> f{0xf9, 'c'};
                f.insert(f.end(), c.begin(), c.end());
                out(q, sa, sp, std::move(f));
                return;
            }
            if (it == by_src.end()) {
                Sess s;
                s.role = d[3];
                s.addr = sa;
                s.port = sp;
                if (s.role == 2) s.peer = ++next_peer;
                if (s.role == 1)
                    for (auto j = by_src.begin(); j != by_src.end();) j = j->second.role == 1 ? by_src.erase(j) : std::next(j);
                it = by_src.emplace(k(sa, sp), s).first;
            }
            const std::uint32_t pe = it->second.peer;
            out(q, sa, sp, {0xf9, 'o', std::uint8_t(pe >> 24), std::uint8_t(pe >> 16), std::uint8_t(pe >> 8), std::uint8_t(pe), std::uint8_t(host() ? 1 : 0)});
            return;
        }
        if (it == by_src.end()) {
            out(q, sa, sp, {0xf9, 'x', 3});
            return;
        }
        if (d[1] == 'K') {
            out(q, sa, sp, {0xf9, 'k', std::uint8_t(host() ? 1 : 0)});
            return;
        }
        if (d[1] != 'D' || d.size() < 7) return;
        seen.insert(seen.end(), d.begin() + 6, d.end());
        if (it->second.role == 2) {
            const std::uint32_t own = std::uint32_t(d[2]) << 24 | std::uint32_t(d[3]) << 16 | std::uint32_t(d[4]) << 8 | d[5];
            if (own != it->second.peer) {
                ++guest_frames_without_id;
                return;
            }
            const Sess* h = host();
            if (!h) {
                out(q, sa, sp, {0xf9, 'x', 4});
                return;
            }
            const std::uint32_t pe = it->second.peer;
            std::vector<std::uint8_t> f{0xf9, 'd', std::uint8_t(pe >> 24), std::uint8_t(pe >> 16), std::uint8_t(pe >> 8), std::uint8_t(pe)};
            const auto* a = reinterpret_cast<const std::uint8_t*>(&sa);
            const auto* p = reinterpret_cast<const std::uint8_t*>(&sp);
            f.insert(f.end(), a, a + 4);
            f.insert(f.end(), p, p + 2);
            f.insert(f.end(), d.begin() + 6, d.end());
            out(q, h->addr, h->port, std::move(f));
            return;
        }
        const std::uint32_t pe = std::uint32_t(d[2]) << 24 | std::uint32_t(d[3]) << 16 | std::uint32_t(d[4]) << 8 | d[5];
        for (const auto& [kk, s] : by_src)
            if (s.role == 2 && s.peer == pe) {
                std::vector<std::uint8_t> f{0xf9, 'd', 0, 0, 0, 0};
                f.insert(f.end(), d.begin() + 6, d.end());
                out(q, s.addr, s.port, std::move(f));
                return;
            }
        std::vector<std::uint8_t> x{0xf9, 'x', 7, d[2], d[3], d[4], d[5]};
        out(q, sa, sp, std::move(x));
    }
};

std::vector<std::uint8_t> token(int role) {
    std::vector<std::uint8_t> t(90, 0);
    t[0] = 1;
    t[1] = static_cast<std::uint8_t>(role);
    return t;
}

struct Node {
    ServerRelay sr;
    std::uint32_t addr = 0;
    std::uint16_t prt = 0;
    std::uint16_t direct_prt = 0;  // != 0: a symmetric NAT, direct datagrams leave from this port instead
    std::uint64_t src_for(const udp::Wire& w, const FakeRelay& r) const {
        const bool to_relay = w.addr == r.addr && w.port == r.prt;
        return FakeRelay::k(addr, !to_relay && direct_prt ? direct_prt : prt);
    }
    std::vector<std::pair<std::vector<std::uint8_t>, std::uint64_t>> got;  // delivered datagrams and their source key
};

struct World {
    FakeRelay relay;
    Node host, g1, g2;
    bool direct = false;  // host <-> guests directly
    bool direct_to_guests_lost = false;  // ... but what the host sends directly never arrives (a path that works one way)
    udp::RClock::time_point t = udp::RClock::now();
    std::vector<std::vector<std::uint8_t>> to_host;  // relay frames that reached the host (replay tests)
    World() {
        host.addr = ip(198, 51, 100, 1);
        host.prt = port(9307);
        g1.addr = ip(203, 0, 113, 5);
        g1.prt = port(40000);
        g2.addr = ip(203, 0, 113, 6);
        g2.prt = port(40001);
    }
    Node* at(std::uint32_t a, std::uint16_t p) {
        for (Node* n : {&host, &g1, &g2})
            if (n->addr == a && (n->prt == p || (n->direct_prt && n->direct_prt == p))) return n;
        return nullptr;
    }
    // Delivers every datagram (and the answers they cause) until the network is quiet.
    void pump(std::vector<std::pair<udp::Wire, std::uint64_t>> q) {
        for (std::size_t i = 0; i < q.size() && i < 10000; ++i) {
            const udp::Wire w = q[i].first;
            const std::uint32_t sa = static_cast<std::uint32_t>(q[i].second);
            const std::uint16_t sp = static_cast<std::uint16_t>(q[i].second >> 32);
            if (w.addr == relay.addr && w.port == relay.prt) {
                relay.in(sa, sp, w.data, &q);
                continue;
            }
            Node* n = at(w.addr, w.port);
            if (!n) continue;
            const bool from_relay = sa == relay.addr && sp == relay.prt;
            if (!from_relay && !direct) continue;
            if (!from_relay && direct_to_guests_lost && n != &host) continue;
            if (n == &host && from_relay) to_host.push_back(w.data);
            std::vector<udp::Wire> out;
            std::vector<std::uint8_t> data;
            std::uint32_t ka = 0;
            std::uint16_t kp = 0;
            const auto r = n->sr.incoming(sa, sp, w.data.data(), w.data.size(), t, &data, &ka, &kp, &out);
            if (r == ServerRelay::In::Deliver) n->got.push_back({data, FakeRelay::k(ka, kp)});
            if (r == ServerRelay::In::NotOurs) n->got.push_back({w.data, FakeRelay::k(sa, sp)});  // a plain direct datagram
            for (auto& o : out) q.push_back({o, n->src_for(o, relay)});
        }
    }
    void step(int ms = 100) {
        t += std::chrono::milliseconds(ms);
        std::vector<std::pair<udp::Wire, std::uint64_t>> q;
        for (Node* n : {&host, &g1, &g2}) {
            std::vector<udp::Wire> out;
            n->sr.poll(t, &out);
            for (auto& o : out) q.push_back({o, n->src_for(o, relay)});
        }
        pump(std::move(q));
    }
    void run(double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 10); ++i) step();
    }
    // A datagram from `from` to key (a, p) as the game sends it: through the table, or plain.
    void send(Node& from, std::uint32_t a, std::uint16_t p, const std::string& text) {
        std::vector<udp::Wire> out;
        const std::vector<std::uint8_t> d(text.begin(), text.end());
        if (!from.sr.outgoing(a, p, d.data(), d.size(), t, &out)) {
            udp::Wire w;
            w.addr = a;
            w.port = p;
            w.data = d;
            out.push_back(w);
        }
        std::vector<std::pair<udp::Wire, std::uint64_t>> q;
        for (auto& o : out) q.push_back({o, from.src_for(o, relay)});
        pump(std::move(q));
    }
};

ServerRelay::Key key(std::uint8_t x) {
    ServerRelay::Key k;
    k.fill(x);
    return k;
}

void setup(World& w, std::uint8_t host_key = 7, std::uint8_t guest_key = 7) {
    w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(host_key), crypto_impl(), w.t);
    w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(guest_key), w.host.addr, w.host.prt, crypto_impl(), w.t);
}

bool contains(const std::vector<std::uint8_t>& hay, const std::string& needle) {
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end()) != hay.end();
}

void test_rules() {
    CHECK(!rr::ShouldEngage(7.9, false));
    CHECK(rr::ShouldEngage(8.0, false));
    CHECK(!rr::ShouldEngage(30, true));
    CHECK(rr::ShouldEngage(40, true));
    std::vector<std::uint8_t> t;
    const std::string good =
        "AQI0HO_H32VMNZZPUh3fIpraAAABoxhld8CueItvF5dwfNWqFHefoeYXYglxs6uZtLFChEUQszMHjwwwFx1BgR7tfs9L4jnMG-1riM7C_Ni7TjjPDIvS2RcI";
    CHECK(rr::ParseToken(good, &t) && t.size() == 90 && t[0] == 1 && t[1] == 2);
    CHECK(!rr::ParseToken(good.substr(1), &t));
    CHECK(!rr::ParseToken(good + "A", &t));
    std::string bad = good;
    bad[5] = '+';
    CHECK(!rr::ParseToken(bad, &t));
    std::uint32_t a = 0;
    std::uint16_t p = 0;
    CHECK(rr::ParseAddr("192.0.2.9:9410", &a, &p) && a == ip(192, 0, 2, 9) && p == port(9410));
    CHECK(rr::ParseAddr("127.0.0.1:1", &a, &p));
    for (const char* x : {"relay.example:9410", "192.0.2.9", "192.0.2.9:0", "192.0.2.9:65536", "1.2.3:4", "1.2.3.4.5:6",
                          "256.1.1.1:1", "0.1.2.3:4", ":9410", "1.2.3.4:", "1.2.3.4:9x"})
        CHECK(!rr::ParseAddr(x, &a, &p));
    // Connected and the relay not ready: dropped when it never carried the link (or failed), kept while it opens again.
    CHECK(rr::ShouldDisengage(true, true, false, false, false));
    CHECK(rr::ShouldDisengage(true, true, false, true, true));
    CHECK(!rr::ShouldDisengage(true, true, false, false, true));
    CHECK(!rr::ShouldDisengage(true, true, true, false, true));
    CHECK(!rr::ShouldDisengage(false, true, false, true, false));
    CHECK(!rr::ShouldDisengage(true, false, false, false, false));
    CHECK(rr::KeyUsable(false));
    CHECK(!rr::KeyUsable(true));  // a plain address: no code secret, with or without a password
    CHECK(rr::SwitchOn(nullptr, true) && !rr::SwitchOn(nullptr, false));
    CHECK(!rr::SwitchOn("0", true) && rr::SwitchOn("1", false) && rr::SwitchOn("", true) && rr::SwitchOn("yes", true));
    CHECK(std::string(rr::OutcomeWord(rr::Outcome::Worked)) == "worked");
    CHECK(std::string(rr::OutcomeWord(rr::Outcome::NotAvailable)) == "unavailable");
    CHECK(std::string(rr::PathWord(true, true)) == "relay" && std::string(rr::PathWord(false, true)).empty());
}

void test_join_through_relay() {
    World w;
    setup(w);
    w.run(1);
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready);  // registered
    CHECK(w.relay.opens_without_cookie == 1);  // the relay's address check: one open without the cookie, then with it
    // Not engaged: a guest's datagrams for its host are not the table's (plain codes, the direct path first).
    std::vector<udp::Wire> out;
    const std::uint8_t x[3] = {1, 2, 3};
    CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 3, w.t, &out) && out.empty());
    w.g1.sr.engage(w.t);
    // Until the host proved the key, datagrams for the host go their usual way (never into the relay unsealed).
    CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 3, w.t, &out) && out.empty());
    w.run(2);
    CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);
    CHECK(w.g1.sr.carrying(w.t));
    CHECK(w.relay.opens_without_cookie == 2 && w.relay.guest_frames_without_id == 0);
    // The party link's HELLO carries the player's name in plain text: through the relay it is sealed.
    w.send(w.g1, w.host.addr, w.host.prt, "HELLO GuestSecretName");
    const std::string hello = "HELLO GuestSecretName";
    CHECK(w.host.got.size() == 1 && w.host.got[0].first == std::vector<std::uint8_t>(hello.begin(), hello.end()));
    // The host sees the guest at the address the relay saw: the key a direct datagram would have.
    CHECK(!w.host.got.empty() && w.host.got[0].second == FakeRelay::k(w.g1.addr, w.g1.prt));
    CHECK(w.host.sr.relayed(w.g1.addr, w.g1.prt));
    w.send(w.host, w.g1.addr, w.g1.prt, "WELCOME HostSecretName");
    CHECK(w.g1.got.size() == 1 && w.g1.got[0].second == FakeRelay::k(w.host.addr, w.host.prt));
    CHECK(!contains(w.relay.seen, "GuestSecretName") && !contains(w.relay.seen, "HostSecretName") &&
          !contains(w.relay.seen, "HELLO"));
    CHECK(w.host.sr.status().sessions == 1);
    // A large datagram (the game packs up to 9 KB) passes too.
    w.send(w.g1, w.host.addr, w.host.prt, std::string(9200, 'z'));
    CHECK(w.host.got.size() == 2 && w.host.got[1].first.size() == 9200);
    // Replays and forgeries of what the relay forwarded deliver nothing.
    const std::size_t before = w.host.got.size();
    const auto frames = w.to_host;
    for (const auto& f : frames) {
        std::vector<udp::Wire> o;
        std::vector<std::uint8_t> d;
        std::uint32_t ka;
        std::uint16_t kp;
        CHECK(w.host.sr.incoming(w.relay.addr, w.relay.prt, f.data(), f.size(), w.t, &d, &ka, &kp, &o) !=
              ServerRelay::In::Deliver);
        auto g = f;
        g.back() ^= 1;
        CHECK(w.host.sr.incoming(w.relay.addr, w.relay.prt, g.data(), g.size(), w.t, &d, &ka, &kp, &o) !=
              ServerRelay::In::Deliver);
    }
    CHECK(w.host.got.size() == before);
    // A frame that claims to come from the relay but comes from elsewhere is not the relay's.
    {
        std::vector<udp::Wire> o;
        std::vector<std::uint8_t> d;
        std::uint32_t ka;
        std::uint16_t kp;
        CHECK(w.host.sr.incoming(ip(192, 0, 2, 77), w.relay.prt, frames[0].data(), frames[0].size(), w.t, &d, &ka, &kp, &o) !=
              ServerRelay::In::Deliver);
    }
}

void test_wrong_key() {
    World w;
    setup(w, 7, 8);  // another party's key (a wrong password): the PAKE fails, nothing is delivered
    w.run(1);
    w.g1.sr.engage(w.t);
    w.send(w.g1, w.host.addr, w.host.prt, "HELLO x");
    w.run(5);  // three wrong answers end the handshake (each is one guess at the key for whoever answers)
    const auto st = w.g1.sr.status();
    CHECK(st.state == ServerRelay::State::Failed && st.failure == ServerRelay::Failure::WrongKey);
    CHECK(w.host.got.empty());
    CHECK(w.host.sr.status().sessions == 0);
    // Failed: the guest's datagrams for the host go their usual way again (no hang on a dead relay path).
    std::vector<udp::Wire> out;
    const std::uint8_t x[1] = {1};
    CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 1, w.t, &out));
}

void test_no_host_then_host() {
    World w;
    w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(7), w.host.addr, w.host.prt, crypto_impl(), w.t);
    w.g1.sr.engage(w.t);
    w.run(14);
    CHECK(w.g1.sr.status().failure == ServerRelay::Failure::NoHost);
    // The host registers; the guest tries again after its pause and gets in.
    w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
    w.run(32);
    CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);
    w.send(w.g1, w.host.addr, w.host.prt, "late");
    CHECK(w.host.got.size() == 1);
}

void test_direct_switch() {
    World w;
    setup(w);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(2);
    CHECK(w.g1.sr.carrying(w.t));
    w.send(w.g1, w.host.addr, w.host.prt, "link");  // the host's session is confirmed by the first sealed datagram
    w.direct = true;  // the NAT opened (or a port forward appeared): the probes come through
    w.run(5);          // P and its answer (the guest goes direct), then Q (the host does)
    CHECK(!w.g1.sr.carrying(w.t) && w.g1.sr.status(w.t).direct);
    std::vector<udp::Wire> out;
    const std::uint8_t x[1] = {1};
    CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 1, w.t, &out));  // goes direct
    CHECK(!w.host.sr.outgoing(w.g1.addr, w.g1.prt, x, 1, w.t, &out));   // the host answers direct too
    const auto g = w.host.sr.guests(w.t);
    CHECK(g.size() == 1 && g[0].direct);
    w.direct = false;  // the direct path closes again: back through the relay within kDirectHold
    w.run(7);
    CHECK(w.g1.sr.carrying(w.t));
    CHECK(w.host.sr.outgoing(w.g1.addr, w.g1.prt, x, 1, w.t, &out));
    // A probe from another endpoint than the relay names for that guest gets no answer (the host's key would change).
    World v;
    setup(v);
    v.run(1);
    v.g1.sr.engage(v.t);
    v.run(2);
    v.send(v.g1, v.host.addr, v.host.prt, "link");
    v.direct = true;
    v.g1.direct_prt = port(40999);  // a symmetric NAT: the direct path leaves from another port
    v.run(6);
    CHECK(!v.host.sr.guests(v.t).empty() && !v.host.sr.guests(v.t)[0].direct);
    // A path that works one way only (the guest's probes arrive, the host's answers do not): neither side goes direct.
    World u;
    setup(u);
    u.run(1);
    u.g1.sr.engage(u.t);
    u.run(2);
    u.send(u.g1, u.host.addr, u.host.prt, "link");
    u.direct = true;
    u.direct_to_guests_lost = true;
    u.run(8);
    CHECK(u.g1.sr.carrying(u.t) && !u.host.sr.guests(u.t).empty() && !u.host.sr.guests(u.t)[0].direct);
    u.send(u.host, u.g1.addr, u.g1.prt, "still through the relay");
    CHECK(u.g1.got.size() == 1);
    // After a new handshake (the relay restarted) the probes still work: their counters start again with the keys.
    World y;
    setup(y);
    y.run(1);
    y.g1.sr.engage(y.t);
    y.run(2);
    y.send(y.g1, y.host.addr, y.host.prt, "link");
    y.direct = true;
    y.run(60);  // many probes: the windows are far along
    CHECK(y.g1.sr.status(y.t).direct);
    y.direct = false;
    y.relay.by_src.clear();
    y.run(30);
    CHECK(y.g1.sr.carrying(y.t));
    y.send(y.g1, y.host.addr, y.host.prt, "link again");
    y.direct = true;
    y.run(5);
    CHECK(y.g1.sr.status(y.t).direct && !y.host.sr.guests(y.t).empty() && y.host.sr.guests(y.t)[0].direct);
}

void test_host_restart() {
    // The host's game restarts while a guest is on the relay: the relay still has both sessions, the new host knows no
    // key for the guest. The guest hears nothing sealed for a while, proves the key again and is back.
    World w;
    setup(w);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(2);
    w.send(w.g1, w.host.addr, w.host.prt, "before");
    w.send(w.host, w.g1.addr, w.g1.prt, "answer");
    CHECK(w.host.got.size() == 1 && w.g1.got.size() == 1);
    w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
    w.run(1);
    w.send(w.g1, w.host.addr, w.host.prt, "lost");  // sealed under the old keys: the new host cannot open it
    CHECK(w.host.got.size() == 1);
    w.run(9);
    CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);  // not yet: 10 s of silence first
    w.run(3);
    w.send(w.g1, w.host.addr, w.host.prt, "after");
    CHECK(w.host.got.size() == 2 && w.host.sr.status().sessions == 1);
    w.send(w.host, w.g1.addr, w.g1.prt, "answer 2");
    CHECK(w.g1.got.size() == 2);
    // A quiet session (nothing sent) is left alone: no handshake without a datagram that went unanswered.
    auto handshakes = [&] {
        int n = 0;
        for (const auto& f : w.to_host) n += f.size() == 12 + 49 && f[1] == 'd' && f[12] == 'A' ? 1 : 0;
        return n;
    };
    const int before = handshakes();
    w.run(30);
    w.send(w.g1, w.host.addr, w.host.prt, "after a pause");
    CHECK(w.host.got.size() == 3 && handshakes() == before);
}

void test_forged_refusals() {
    World w;
    setup(w);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(2);
    auto forged = [&](Node& n, std::vector<std::uint8_t> f) {
        std::vector<udp::Wire> o;
        std::vector<std::uint8_t> d;
        std::uint32_t ka;
        std::uint16_t kp;
        n.sr.incoming(w.relay.addr, w.relay.prt, f.data(), f.size(), w.t, &d, &ka, &kp, &o);
    };
    // "No session" with the relay's address forged while the host's sealed datagrams keep coming: the guest stays.
    for (int i = 0; i < 20; ++i) {
        w.send(w.g1, w.host.addr, w.host.prt, "up");
        w.send(w.host, w.g1.addr, w.g1.prt, "down");
        forged(w.g1, {0xf9, 'x', 3});
        CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);
        w.step();
    }
    CHECK(w.g1.got.size() == 20);
    // A host knocked back to opening by a forged "no session" and refused by a forged "bad token" registers again by
    // itself (30 s), without a new token; its guests' sessions never stopped.
    forged(w.host, {0xf9, 'x', 3});
    forged(w.host, {0xf9, 'x', 1});
    CHECK(w.host.sr.status().state == ServerRelay::State::Failed);
    w.send(w.g1, w.host.addr, w.host.prt, "meanwhile");
    CHECK(w.host.got.size() == 21);
    w.run(32);
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready);
}

void test_relay_restart_and_kill() {
    World w;
    setup(w);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(2);
    w.send(w.g1, w.host.addr, w.host.prt, "joined");
    // The guest is a party member at its endpoint now (the host's roster): its own return under a new relay id is
    // still let in, a stranger at a member's endpoint would not be (test_member_endpoint_refused).
    w.host.sr.set_member_check([&](std::uint32_t a, std::uint16_t p) { return a == w.g1.addr && p == w.g1.prt; });
    w.host.got.clear();
    w.relay.by_src.clear();  // the relay restarted: every session is gone
    w.send(w.host, w.g1.addr, w.g1.prt, "into the restart");  // refused: the host registers again
    w.step();
    w.step();
    w.send(w.host, w.g1.addr, w.g1.prt, "to an id the relay no longer knows");  // "unknown peer"
    CHECK(w.host.sr.status().sessions == 0);
    w.run(25);               // the keepalives are refused: both open again, the guest proves the key again
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready);
    CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);
    CHECK(w.g1.sr.status().was_ready);  // online_relay.cpp keeps the relay engaged through that (ShouldDisengage)
    w.send(w.g1, w.host.addr, w.host.prt, "after restart");
    CHECK(w.host.got.size() == 1);
    CHECK(w.host.sr.status().sessions == 1);  // the old session under the same key was replaced, not doubled
    // The relay dies for good mid-session: the guest notices (nothing heard), tries to open again, gives up and its
    // datagrams go their usual way: it fails cleanly instead of hanging.
    w.relay.down = true;
    w.run(70);
    const auto st = w.g1.sr.status();
    CHECK(st.state == ServerRelay::State::Failed && st.failure == ServerRelay::Failure::NoAnswer);
    std::vector<udp::Wire> out;
    const std::uint8_t x[1] = {1};
    CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 1, w.t, &out));
}

void test_member_endpoint_refused() {
    World w;
    setup(w);
    // The relay names the guest at an endpoint where a party member's link is: the host refuses that session (a lying
    // relay cannot pull a member's traffic into itself).
    w.host.sr.set_member_check([&](std::uint32_t a, std::uint16_t p) { return a == w.g1.addr && p == w.g1.prt; });
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(14);
    CHECK(w.g1.sr.status().state != ServerRelay::State::Ready);
    CHECK(w.host.sr.status().sessions == 0);
    // Loopback guests only when the relay itself is on loopback (tests).
    World v;
    v.g1.addr = ip(127, 0, 0, 1);
    setup(v);
    v.run(1);
    v.g1.sr.engage(v.t);
    v.run(14);
    CHECK(v.g1.sr.status().state != ServerRelay::State::Ready);
}

void test_two_guests() {
    World w;
    setup(w);
    w.g2.sr.guest(w.relay.addr, w.relay.prt, token(2), key(7), w.host.addr, w.host.prt, crypto_impl(), w.t);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.g2.sr.engage(w.t);
    w.run(3);
    w.send(w.g1, w.host.addr, w.host.prt, "one");
    w.send(w.g2, w.host.addr, w.host.prt, "two");
    CHECK(w.host.got.size() == 2 && w.host.got[0].second == FakeRelay::k(w.g1.addr, w.g1.prt) &&
          w.host.got[1].second == FakeRelay::k(w.g2.addr, w.g2.prt));
    w.send(w.host, w.g2.addr, w.g2.prt, "to two");
    CHECK(w.g2.got.size() == 1 && w.g1.got.empty());
    CHECK(w.host.sr.status().sessions == 2);
}

// An engaged guest whose relay cannot carry it yet (the relay down, or no host on it: the host's relay off) still
// reaches a host that answers directly: an invader engages from its first dial and its link does not dial again.
void test_not_held_back() {
    const std::uint8_t x[1] = {1};
    {
        World w;
        setup(w);
        w.relay.down = true;
        w.direct = true;
        w.g1.sr.engage(w.t);
        w.run(2);
        CHECK(w.g1.sr.status().state == ServerRelay::State::Opening);
        w.send(w.g1, w.host.addr, w.host.prt, "DIAL");
        CHECK(w.host.got.size() == 1 && w.host.got[0].second == FakeRelay::k(w.g1.addr, w.g1.prt));
    }
    {
        World w;
        w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(7), w.host.addr, w.host.prt, crypto_impl(), w.t);
        w.direct = true;
        w.g1.sr.engage(w.t);
        w.run(2);
        CHECK(w.g1.sr.status().state == ServerRelay::State::Handshake);  // no host on the relay
        std::vector<udp::Wire> out;
        CHECK(!w.g1.sr.outgoing(w.host.addr, w.host.prt, x, 1, w.t, &out) && out.empty());
        w.send(w.g1, w.host.addr, w.host.prt, "DIAL");
        CHECK(w.host.got.size() == 1);
    }
}

// The host's new party code (party_runtime new_code_impl): a token of another party id registers again under it, and
// the new code's key is the one new handshakes prove; the old code's key no longer gets in.
std::vector<std::uint8_t> token_of(int role, std::uint8_t party) {
    std::vector<std::uint8_t> t = token(role);
    t[2] = party;
    return t;
}

void test_new_code() {
    World w;
    setup(w);
    w.run(1);
    w.g1.sr.engage(w.t);
    w.run(2);
    w.send(w.g1, w.host.addr, w.host.prt, "old code");
    CHECK(w.host.sr.status().sessions == 1);
    // The 8-minute refresh (same party): nothing changes.
    w.host.sr.set_token(w.relay.addr, w.relay.prt, token(1), w.t);
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready && w.host.sr.status().sessions == 1);
    // New code: the key first (the game), then the new mailbox's token (the launcher).
    w.host.sr.rekey(key(8));
    w.host.sr.set_token(w.relay.addr, w.relay.prt, token_of(1, 1), w.t);
    CHECK(w.host.sr.status().state == ServerRelay::State::Opening && w.host.sr.status().sessions == 0);
    w.run(1);
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready);
    w.g2.sr.guest(w.relay.addr, w.relay.prt, token_of(2, 1), key(8), w.host.addr, w.host.prt, crypto_impl(), w.t);
    w.g2.sr.engage(w.t);
    w.run(3);
    CHECK(w.g2.sr.status().state == ServerRelay::State::Ready);
    w.send(w.g2, w.host.addr, w.host.prt, "new code");
    CHECK(w.host.got.size() == 2 && w.host.got[1].second == FakeRelay::k(w.g2.addr, w.g2.prt));
    w.send(w.host, w.g2.addr, w.g2.prt, "welcome");
    CHECK(w.g2.got.size() == 1);
    // The old code's guest proves its key again (it hears nothing): refused.
    w.send(w.g1, w.host.addr, w.host.prt, "unanswered");
    w.run(30);
    CHECK(w.g1.sr.status().state == ServerRelay::State::Failed && w.g1.sr.status().failure == ServerRelay::Failure::WrongKey);
    CHECK(w.host.sr.status().sessions == 1);
}

// A relay session's handshakes: one a second. Anyone with a party's mailbox id gets guest tokens; its seats at the
// relay must not use up the host's handshake budget (kHandshakeRate) for the guest that has the key.
void test_handshake_flood() {
    World w;
    w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
    w.run(1);
    CHECK(w.host.sr.status().state == ServerRelay::State::Ready);
    std::uint8_t sk[32], pk[32];
    party::crypto::random_bytes(sk, 32);
    crypto_x25519_public_key(pk, sk);
    auto hello = [&](std::uint32_t peer, std::uint8_t cn0) {
        std::vector<std::uint8_t> f{0xf9, 'd', std::uint8_t(peer >> 24), std::uint8_t(peer >> 16), std::uint8_t(peer >> 8),
                                    std::uint8_t(peer)};
        const std::uint32_t a = ip(203, 0, 113, 50);
        const std::uint16_t p = static_cast<std::uint16_t>(port(50000) + peer);
        f.insert(f.end(), reinterpret_cast<const std::uint8_t*>(&a), reinterpret_cast<const std::uint8_t*>(&a) + 4);
        f.insert(f.end(), reinterpret_cast<const std::uint8_t*>(&p), reinterpret_cast<const std::uint8_t*>(&p) + 2);
        f.push_back('A');
        for (int i = 0; i < 16; ++i) f.push_back(static_cast<std::uint8_t>(cn0 + i));
        f.insert(f.end(), pk, pk + 32);
        std::vector<udp::Wire> o;
        std::vector<std::uint8_t> d;
        std::uint32_t ka;
        std::uint16_t kp;
        w.host.sr.incoming(w.relay.addr, w.relay.prt, f.data(), f.size(), w.t, &d, &ka, &kp, &o);
        return o.size();
    };
    std::size_t answered = 0;
    for (int i = 0; i < 200; ++i) answered += hello(1, static_cast<std::uint8_t>(i));  // a fresh nonce every time
    CHECK(answered == 1);
    CHECK(hello(2, 0) == 1);  // another session still gets its answer
    w.t += std::chrono::milliseconds(1100);
    CHECK(hello(1, 77) == 1);
}

}  // namespace

// An invader of a party with a password: a one-off secret from the host's launcher instead of the party's key.
void test_invader_ticket() {
    std::array<std::uint8_t, 32> parsed{};
    CHECK(rr::ParseTicket(std::string(62, '0') + "fF", &parsed) && parsed[31] == 0xff && parsed[0] == 0);
    CHECK(!rr::ParseTicket(std::string(63, '0'), &parsed) && !rr::ParseTicket(std::string(65, '0'), &parsed) &&
          !rr::ParseTicket(std::string(63, '0') + "g", &parsed) && !rr::ParseTicket("", &parsed));
    {
        World w;
        w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
        w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(9), w.host.addr, w.host.prt, crypto_impl(), w.t, true);
        w.g2.sr.guest(w.relay.addr, w.relay.prt, token(2), key(9), w.host.addr, w.host.prt, crypto_impl(), w.t, true);
        w.run(1);
        // no ticket at the host yet: the invader's handshake gets no answer
        w.g1.sr.engage(w.t);
        w.send(w.g1, w.host.addr, w.host.prt, "INVADER HELLO");
        w.run(3);
        CHECK(w.host.got.empty() && w.host.sr.status().sessions == 0);
        CHECK(w.g1.sr.status().state != ServerRelay::State::Ready);
        // the launcher's command arrives: the same handshake goes through, sealed, and the session is an invader's
        w.host.sr.add_ticket(key(9), w.t);
        w.run(3);
        CHECK(w.g1.sr.status().state == ServerRelay::State::Ready);
        w.send(w.g1, w.host.addr, w.host.prt, "INVADER HELLO");
        CHECK(w.host.got.size() == 1 && w.host.got[0].second == FakeRelay::k(w.g1.addr, w.g1.prt));
        CHECK(w.host.sr.ticket_session(w.g1.addr, w.g1.prt) && w.host.sr.relayed(w.g1.addr, w.g1.prt));
        CHECK(!contains(w.relay.seen, "INVADER HELLO"));
        w.send(w.host, w.g1.addr, w.g1.prt, "CHALLENGE");
        CHECK(w.g1.got.size() == 1);
        // one session only: a second holder of the same secret is not answered
        w.g2.sr.engage(w.t);
        w.send(w.g2, w.host.addr, w.host.prt, "SECOND");
        w.run(4);
        CHECK(w.g2.sr.status().state != ServerRelay::State::Ready && w.host.got.size() == 1);
        CHECK(!w.host.sr.ticket_session(w.g2.addr, w.g2.prt) && w.host.sr.status().sessions == 1);
        // the first keeps its session
        w.send(w.g1, w.host.addr, w.host.prt, "STILL HERE");
        CHECK(w.host.got.size() == 2);
    }
    {
        // expired before use; and the secret is no party key: a guest holding the party's key as a "ticket" gets nothing,
        // a party member's session is not an invader's
        World w;
        w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
        w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(9), w.host.addr, w.host.prt, crypto_impl(), w.t, true);
        w.g2.sr.guest(w.relay.addr, w.relay.prt, token(2), key(7), w.host.addr, w.host.prt, crypto_impl(), w.t, true);
        w.host.sr.add_ticket(key(9), w.t);
        w.run(1);
        w.t += ServerRelay::kTicketLife;
        w.run(1);
        w.g1.sr.engage(w.t);
        w.send(w.g1, w.host.addr, w.host.prt, "LATE");
        w.g2.sr.engage(w.t);
        w.send(w.g2, w.host.addr, w.host.prt, "PARTY KEY AS TICKET");
        w.run(4);
        CHECK(w.host.got.empty() && w.host.sr.status().sessions == 0);
        CHECK(w.g1.sr.status().state != ServerRelay::State::Ready && w.g2.sr.status().state != ServerRelay::State::Ready);
    }
    {
        // the other way: an invader's secret given as a party key does not match the ticket (keys of their own)
        World w;
        w.host.sr.host(w.relay.addr, w.relay.prt, token(1), key(7), crypto_impl(), w.t);
        w.host.sr.add_ticket(key(9), w.t);
        w.g1.sr.guest(w.relay.addr, w.relay.prt, token(2), key(9), w.host.addr, w.host.prt, crypto_impl(), w.t);
        w.g2.sr.guest(w.relay.addr, w.relay.prt, token(2), key(7), w.host.addr, w.host.prt, crypto_impl(), w.t);
        w.run(1);
        w.g1.sr.engage(w.t);
        w.send(w.g1, w.host.addr, w.host.prt, "TICKET AS PARTY KEY");
        w.run(5);
        CHECK(w.host.got.empty() && w.g1.sr.status().failure == ServerRelay::Failure::WrongKey);
        w.g2.sr.engage(w.t);
        w.send(w.g2, w.host.addr, w.host.prt, "MEMBER");
        w.run(3);
        w.send(w.g2, w.host.addr, w.host.prt, "MEMBER");
        CHECK(w.host.got.size() == 1 && w.host.sr.relayed(w.g2.addr, w.g2.prt) && !w.host.sr.ticket_session(w.g2.addr, w.g2.prt));
    }
}

int main() {
    test_rules();
    test_invader_ticket();
    test_join_through_relay();
    test_wrong_key();
    test_no_host_then_host();
    test_direct_switch();
    test_host_restart();
    test_forged_refusals();
    test_relay_restart_and_kill();
    test_member_endpoint_refused();
    test_two_guests();
    test_not_held_back();
    test_new_code();
    test_handshake_flood();
    if (g_fail) {
        std::fprintf(stderr, "party-srelay-test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("party-srelay-test: all passed\n");
    return 0;
}
