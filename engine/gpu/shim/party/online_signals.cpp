// Nightwatch online features, game side: the connection signals of F2 rows 9, 10, 11 (online_signals.h).
#include "online_signals.h"

#include "online_ask.h"
#include "online_signals_rules.h"
#include "party_async_io.h"
#include "party_status.h"
#include "../net/bbnet_internal.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace party::online::signals {
namespace {

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Online: ") + line + "\n");
}

bool EnvOn(const char* name) {
    const char* v = std::getenv(name);
    return v && v[0] == '1';
}

// BB_ONLINE_SIGNAL_WAIT: rows 9 / 10's silence in seconds (default 30; tests).
double WaitS() {
    const char* v = std::getenv("BB_ONLINE_SIGNAL_WAIT");
    const double s = v && *v ? std::strtod(v, nullptr) : kWaitS;
    return s >= 5 && s <= 600 ? s : kWaitS;
}

std::string NewId() {
    static std::random_device rd;
    static const char* hex = "0123456789abcdef";
    std::string id;
    for (int i = 0; i < 4; ++i) {
        const unsigned r = rd();
        for (int j = 0; j < 4; ++j) id.push_back(hex[(r >> (j * 4)) & 15]);
    }
    return id;
}

std::string HostName(const status::Board& b) {
    if (const char* h = std::getenv("BB_ONLINE_HOST_NAME"); h && *h) return h;
    for (const status::Member& m : b.members)
        if (m.slot == 0) return m.name;
    return {};
}

// Main thread only.
struct State {
    TrafficWatch traffic{WaitS()};
    PeerWatch peers{WaitS()};
    DropWatch drops = [] {
        int n = kDrops;
        double w = kDropWindowS;
        ParseDrops(std::getenv("BB_ONLINE_DROPS"), &n, &w);  // test aid: "3/600"
        return DropWatch(n, w);
    }();
    double next = 0, next_log = 0;
    bool asked = false;  // a row 9 / 11 question went to the player: no second one in this game
};

State& S() {
    static State* s = new State;
    return *s;
}

void AskPlayer(AskKind kind, const status::Board& b) {
    Ask a;
    a.id = NewId();
    a.kind = kind;
    a.who = HostName(b);
    a.install = EnvOn("BB_ONLINE_VPN_MISSING");
    Enqueue(a);
}

}  // namespace

void Tick(double now, bool world_up) {
    static const bool help = EnvOn("BB_ONLINE_HELP");
    if (!help) return;
    State& s = S();
    if (now < s.next) return;
    s.next = now + 0.5;
    (void)world_up;
    const status::Board b = status::Snapshot();
    if (b.role != status::Role::Guest) return;
    const Phase phase = PhaseOf(status::StateName(b.state));
    const std::uint64_t tx = bbnet::p2p_game_tx_count();
    const std::int64_t rx_age = bbnet::p2p_game_rx_age_ms();

    // Row 9: the link is up but none of the game's data comes back.
    if (!s.asked && s.traffic.Feed(now, phase, tx, rx_age)) {
        s.asked = true;
        Log("row 9: the party link is up but no game data came back for %.0f s (%llu datagrams sent): asking about the "
            "Nightwatch VPN",
            WaitS(), static_cast<unsigned long long>(tx));
        AskPlayer(AskKind::NoTraffic, b);
    }

    // Row 10: another guest in the host's world is heard on no path.
    if (!s.peers.Fired()) {
        std::vector<PeerSample> samples;
        for (const auto& [name, age] : bbnet::p2p_peer_heard()) {
            PeerSample p;
            p.name = name;
            p.silence_ms = age;
            for (const status::Member& m : b.members)
                if (m.name == name && !m.local) p.in_world = m.connected && m.in_world;
            samples.push_back(std::move(p));
        }
        const std::string lost = s.peers.Feed(now, phase == Phase::Joined, samples);
        if (!lost.empty()) {
            Item it;
            it.id = NewId();
            it.type = "signal";
            it.kind = "peer_lost";
            Request(it);
            Log("row 10: %s, in the host's world with us, was not heard on any path for %.0f s: the launcher asks the host "
                "to move the party",
                lost.c_str(), WaitS());
        }
    }

    // Row 11: the link keeps dropping after a working session.
    if (s.drops.Feed(now, phase) && !s.asked) {
        s.asked = true;
        Log("row 11: the party link dropped %zu times within the window after a working session: asking about the "
            "Nightwatch VPN",
            s.drops.Recent());
        AskPlayer(AskKind::Drops, b);
    }

    if (EnvOn("BB_ONLINE_SIGNAL_LOG") && now >= s.next_log) {  // diagnosis: the inputs every 10 s
        s.next_log = now + 10;
        Log("signals: state %s, game tx %llu, rx age %lld ms, %zu recent drop(s)", status::StateName(b.state),
            static_cast<unsigned long long>(tx), static_cast<long long>(rx_age), s.drops.Recent());
    }
}

}  // namespace party::online::signals
