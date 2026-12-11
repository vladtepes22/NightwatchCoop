// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort in the running party (online_relay.h).
#include "online_relay.h"

#include "party_crypto.h"
#include "party_link.h"
#include "party_runtime.h"
#include "../bbport_settings.h"
#include "../net/bbnet_internal.h"
#include "../net/party_route.h"
#include "../net/party_srelay.h"
#include "../../third_party/monocypher/monocypher.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace party::online::relay {

namespace {

using Clock = std::chrono::steady_clock;
namespace udp = bbnet::udp;

struct State {
    std::mutex mu;
    bool started = false, host = false, on = true, key_ok = false;
    bool ticket = false;  // guest: base is an invader's one-off secret (BB_PARTY_RELAY_KEY)
    bool at_once = false;  // guest: an invader: the relay is tried from the first dial on
    crypto::Key base{};
    std::uint32_t h_addr = 0;  // guest: the host's key, network order
    std::uint16_t h_port = 0;
    std::vector<std::uint8_t> token;
    std::uint32_t r_addr = 0;
    std::uint16_t r_port = 0;
    bool configured = false;  // the table was set up (host() / guest())
    bool connected = false;
    Clock::time_point down_since = Clock::now();
    bool said_unavailable = false, was_carrying = false;
    std::function<void(const std::string&)> log, network;
};
State& S() {
    static State* s = new State;
    return *s;
}
std::atomic<bool> g_stop{false};

// Host: the endpoints of connected members' links (snapshot, so the table's check takes no other lock: the party link
// sends through the table while it holds its own).
std::mutex g_members_mu;
std::set<std::uint64_t> g_members;
std::uint64_t key_of(std::uint32_t a, std::uint16_t p) { return a | (static_cast<std::uint64_t>(p) << 32); }

void Log(const std::string& line) {
    std::function<void(const std::string&)> f;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        f = S().log;
    }
    if (f) f(line);
}

udp::ServerRelay::Crypto MakeCrypto() {
    udp::ServerRelay::Crypto c;
    c.generator = [](const std::uint8_t key[32], const std::uint8_t sid[16], std::uint8_t g[32]) {
        crypto::Key k;
        std::memcpy(k.data(), key, 32);
        crypto::cpace_generator(k, sid, g);
    };
    c.x25519 = [](const std::uint8_t sc[32], const std::uint8_t pt[32], std::uint8_t out[32]) { return crypto::x25519(sc, pt, out); };
    c.hash = [](const std::uint8_t* d, std::size_t n, std::uint8_t out[32]) {
        const crypto::Key h = crypto::blake2b256(d, n);
        std::memcpy(out, h.data(), 32);
    };
    c.mac = [](const std::uint8_t key[32], const std::uint8_t* d, std::size_t n, std::uint8_t out[16]) {
        crypto::Key k;
        std::memcpy(k.data(), key, 32);
        crypto::mac16(k, d, n, out);
    };
    c.seal = [](const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                const std::uint8_t* text, std::size_t n, std::uint8_t* cipher, std::uint8_t mac[16]) {
        crypto_aead_lock(cipher, mac, key, nonce, ad, adn, text, n);
    };
    c.open = [](const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                const std::uint8_t* cipher, std::size_t n, const std::uint8_t mac[16], std::uint8_t* text) {
        return crypto_aead_unlock(text, mac, key, nonce, ad, adn, cipher, n) == 0;
    };
    c.random = [](void* out, std::size_t n) { crypto::random_bytes(out, n); };
    return c;
}

// The relay's end-to-end key material (online_relay_rules.h KeyUsable): the party's relay key bound to the party code's
// secret, BLAKE2b-256("nightwatch server relay secret v1" || relay key || secret). net/party_srelay derives the PAKE's
// own key from it.
crypto::Key EndToEndKey(const std::string& password, const std::array<std::uint8_t, 8>& secret) {
    static const char kLabel[] = "nightwatch server relay secret v1";
    const crypto::Key base = crypto::relay_key_for(password, secret.data());
    std::vector<std::uint8_t> m(kLabel, kLabel + sizeof kLabel - 1);
    m.insert(m.end(), base.begin(), base.end());
    m.insert(m.end(), secret.begin(), secret.end());
    const crypto::Key out = crypto::blake2b256(m.data(), m.size());
    crypto::wipe(m.data(), m.size());
    return out;
}

// mu held: sets the table up once the switch, the key and a token are all there.
void configure_locked(State& s) {
    if (s.configured || !s.on || !s.key_ok || s.token.empty() || !s.started) return;
    s.configured = true;
    if (s.host) {
        udp::server_relay().set_member_check([](std::uint32_t a, std::uint16_t p) {
            std::lock_guard<std::mutex> lk(g_members_mu);
            return g_members.count(key_of(a, p)) != 0;
        });
        udp::server_relay().host(s.r_addr, s.r_port, s.token, s.base, MakeCrypto(), udp::RClock::now());
    } else {
        udp::server_relay().guest(s.r_addr, s.r_port, s.token, s.base, s.h_addr, s.h_port, MakeCrypto(), udp::RClock::now(),
                                  s.ticket);
        if (s.at_once) udp::server_relay().engage(udp::RClock::now());
    }
}

void tick() {
    State& s = S();
    const auto now = Clock::now();
    bool host, configured, connected;
    std::string unavailable;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        host = s.host;
        configured = s.configured;
        connected = s.connected;
        const double down = std::chrono::duration<double>(now - s.down_since).count();
        if (!host && !connected && !configured && s.on && !s.said_unavailable && ShouldEngage(down, false)) {
            s.said_unavailable = true;
            unavailable = !s.key_ok ? "a plain address has no party code secret for the relay's end-to-end key"
                                    : "no relay token from the launcher (its online features are off, or the Worker has no relay)";
        }
    }
    if (!unavailable.empty()) Log("server relay: not available for this join: " + unavailable);
    if (host) {
        static int every = 0;
        if (++every % 4 == 0) {  // once a second: the connected members' link endpoints
            std::set<std::uint64_t> m;
            if (PartyLink* l = runtime_link())
                for (const RosterEntry& e : l->roster())
                    if (e.connected && e.slot > 0 && e.peer_addr) m.insert(key_of(e.peer_addr, e.peer_port));
            std::lock_guard<std::mutex> lk(g_members_mu);
            g_members.swap(m);
        }
        return;
    }
    if (!configured) return;
    udp::ServerRelay& r = udp::server_relay();
    const udp::ServerRelay::Status st = r.status();
    if (!connected && !st.engaged) {
        const udp::Router::ClientState ms = bbnet::p2p_router().relay_state();
        const bool busy = ms == udp::Router::ClientState::Handshake || ms == udp::Router::ClientState::Ready;
        double down;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            down = std::chrono::duration<double>(now - s.down_since).count();
        }
        if (ShouldEngage(down, busy)) r.engage(udp::RClock::now());
    }
    // Connected another way while the relay never got going (or it failed): it is not needed.
    if (ShouldDisengage(connected, st.engaged, st.state == udp::ServerRelay::State::Ready,
                        st.state == udp::ServerRelay::State::Failed, st.was_ready))
        r.disengage();
    const bool carrying = r.carrying();
    std::function<void(const std::string&)> net;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        changed = carrying != s.was_carrying && s.connected;
        s.was_carrying = carrying;
        net = s.network;
    }
    if (changed && net)
        net(carrying ? "Connected over " + GuestPathText() + "."
                     : std::string("Connected over UDP (straight to the host again; the relay server stays as a spare)."));
}

void start_thread() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            while (!g_stop.load()) {
                tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        }).detach();
    });
}

void read_env_token() {
    const char* t = std::getenv("BB_PARTY_RELAY_TOKEN");
    const char* a = std::getenv("BB_PARTY_RELAY_ADDR");
    if (t && *t && a && *a) SetToken(t, a, "BB_PARTY_RELAY_TOKEN");
}

}  // namespace

void Configure(std::function<void(const std::string&)> log, std::function<void(const std::string&)> network) {
    std::lock_guard<std::mutex> lk(S().mu);
    S().log = std::move(log);
    S().network = std::move(network);
}

void HostStart(bool /*loopback*/, const std::string& password, const std::array<std::uint8_t, 8>& secret) {
    State& s = S();
    const bool on = SwitchOn(std::getenv("BB_PARTY_SERVER_RELAY"), BbSettings::Get().party_server_relay.load());
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.started) return;
    }
    const crypto::Key base = EndToEndKey(password, secret);  // Argon2i: not under the lock
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.started) return;
        s.started = true;
        s.host = true;
        s.on = on;
        s.base = base;
        s.key_ok = true;  // a host always has its code's secret
    }
    Log(on ? "server relay: on (with a token from the launcher this party registers with the relay of last resort)"
           : "server relay: off (BB_PARTY_SERVER_RELAY=0 / party_server_relay=0)");
    read_env_token();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        configure_locked(s);
    }
    start_thread();
}

void HostNewSecret(const std::string& password, const std::array<std::uint8_t, 8>& secret) {
    State& s = S();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.started || !s.host) return;
    }
    const crypto::Key base = EndToEndKey(password, secret);  // Argon2i: not under the lock
    bool configured;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.base = base;
        configured = s.configured;
    }
    if (configured) udp::server_relay().rekey(base);
    Log("server relay: the party's new code keys the relay from now on (it registers again with the launcher's next token)");
}

void GuestStart(const std::string& password, const std::array<std::uint8_t, 8>& secret, bool plain_code,
                std::uint32_t host_addr_nbo, std::uint16_t host_port, bool invader) {
    State& s = S();
    const bool on = SwitchOn(std::getenv("BB_PARTY_SERVER_RELAY"), BbSettings::Get().party_server_relay.load());
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.started) return;
    }
    // An invader with a one-off secret from the host's launcher (this start only): that keys the relay, nothing else.
    crypto::Key ticket{};
    const char* env_ticket = std::getenv("BB_PARTY_RELAY_KEY");
    const bool by_ticket = env_ticket && *env_ticket && ParseTicket(env_ticket, &ticket);
    const bool key_ok = by_ticket || KeyUsable(plain_code);
    const crypto::Key base = by_ticket ? ticket : key_ok ? EndToEndKey(password, secret) : crypto::Key{};  // Argon2i: not under the lock
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.started) return;
        s.started = true;
        s.host = false;
        s.on = on;
        s.key_ok = key_ok;
        s.ticket = by_ticket;
        s.at_once = invader;
        s.base = base;
        s.h_addr = host_addr_nbo;
        s.h_port = static_cast<std::uint16_t>((host_port >> 8) | (host_port << 8));
        s.down_since = Clock::now();
    }
    Log(!on ? "server relay: off (BB_PARTY_SERVER_RELAY=0 / party_server_relay=0)"
        : invader ? "server relay: on (an invader's dial goes through the relay of last resort from the start, sealed end "
                    "to end, and moves to the direct path when the host's port answers)"
            : "server relay: on (if the host cannot be reached directly or through a member, the join goes through the "
              "relay of last resort, sealed end to end)");
    read_env_token();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        configure_locked(s);
    }
    start_thread();
}

void GuestLink(bool connected) {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mu);
    if (connected == s.connected) return;
    s.connected = connected;
    if (!connected) s.down_since = Clock::now();
}

bool SetToken(const std::string& token, const std::string& addr, const char* from) {
    std::vector<std::uint8_t> t;
    std::uint32_t a = 0;
    std::uint16_t p = 0;
    if (!ParseToken(token, &t) || !ParseAddr(addr, &a, &p)) {
        Log(std::string("server relay: a malformed token or address from ") + from + " (ignored)");
        return false;
    }
    State& s = S();
    bool fresh, configured;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        fresh = s.token.empty();
        s.token = t;
        s.r_addr = a;
        s.r_port = p;
        configured = s.configured;
        configure_locked(s);
    }
    if (configured) udp::server_relay().set_token(a, p, t);
    if (fresh) Log(std::string("server relay: token from ") + from + " (relay " + udp::key_text(a, p) + ")");
    return true;
}

bool AddInvader(const std::string& key) {
    crypto::Key k{};
    State& s = S();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.host || !s.configured) return false;
    }
    if (!ParseTicket(key, &k)) {
        Log("server relay: a malformed invader key from the launcher (ignored)");
        return false;
    }
    udp::server_relay().add_ticket(k, udp::RClock::now());
    crypto::wipe(k.data(), k.size());
    Log("server relay: the launcher let one invader in through the relay (one session, 10 minutes)");
    return true;
}

bool InvaderOnly(std::uint32_t a, std::uint16_t p) {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        if (!S().host || !S().configured) return false;
    }
    return udp::server_relay().ticket_session(a, p);
}

int RouteHint(std::uint32_t a, std::uint16_t p) {
    State& s = S();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.host || !s.configured || a != s.h_addr || p != s.h_port) return 0;
    }
    const udp::ServerRelay::Status st = udp::server_relay().status();
    if (!st.engaged || st.direct) return 0;
    using St = udp::ServerRelay::State;
    return st.state == St::Opening || st.state == St::Handshake || st.state == St::Ready ? 2 : 0;
}

bool Carrying() {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        if (S().host || !S().configured) return false;
    }
    return udp::server_relay().carrying();
}

std::string GuestPathText() {
    if (!Carrying()) return {};
    std::uint32_t a;
    std::uint16_t p;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        a = S().r_addr;
        p = S().r_port;
    }
    return "UDP through the relay server (" + udp::key_text(a, p) +
           ", sealed end to end): the host cannot be reached directly or through a member";
}

Outcome GuestOutcome(std::string* why) {
    State& s = S();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.started || s.host) return Outcome::None;
        if (!s.on) return Outcome::Off;
        if (!s.key_ok || !s.configured) return Outcome::NotAvailable;
    }
    const udp::ServerRelay::Status st = udp::server_relay().status();
    if (st.ever_ready) return Outcome::Worked;
    if (st.state == udp::ServerRelay::State::Failed) {
        if (why) *why = udp::ServerRelay::failure_text(st.failure);
        return Outcome::Failed;
    }
    if (st.engaged) return Outcome::Trying;
    return Outcome::None;
}

int HostGuests() {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        if (!S().host || !S().configured) return 0;
    }
    return static_cast<int>(udp::server_relay().status().sessions);
}

const char* HostWord() {
    {
        std::lock_guard<std::mutex> lk(S().mu);
        if (!S().started || !S().host) return "";
        if (!S().on) return "off";
        if (!S().configured) return "unavailable";
    }
    switch (udp::server_relay().status().state) {
    case udp::ServerRelay::State::Ready: return "registered";
    case udp::ServerRelay::State::Failed: return "failed";
    default: return "registering";
    }
}

std::string StatusPath() {
    bool host, connected;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        host = S().host;
        connected = S().connected;
    }
    return host ? std::string() : std::string(PathWord(connected, Carrying()));
}

std::string StatusRelay() {
    bool host;
    {
        std::lock_guard<std::mutex> lk(S().mu);
        host = S().host;
    }
    return host ? std::string(HostWord()) : std::string(OutcomeWord(GuestOutcome()));
}

void Stop() {
    g_stop.store(true);
    udp::server_relay().stop();
}

}  // namespace party::online::relay
