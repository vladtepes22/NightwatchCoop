// Nightwatch online features, game side: the connection signals of F2 rows 9, 10, 11 (online_signals.h).
#include "online_signals.h"

#include "online_ask.h"
#include "online_signals_rules.h"
#include "online_verdict.h"
#include "party_async_io.h"
#include "party_status.h"
#include "../net/bbnet_internal.h"
#include "../net/party_transport.h"

#include <cstdarg>
#include <cstdio>
#include <atomic>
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

std::atomic<std::uint32_t> g_host_sessions{0};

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
    // The host's UDP port as the net layer hears it (game data, the probes' answers): the path itself, not the game.
    std::uint32_t host_addr = 0;
    std::uint16_t host_port = 0;
    bbnet::party::RemoteGuest* rg = bbnet::party::remote_guest();
    const bool host_known = rg && rg->host_endpoint(&host_addr, &host_port);
    const std::int64_t host_age = host_known ? bbnet::p2p_peer_silence_ms(host_addr, host_port) : -1;

    // Row 9: the link is up but none of the game's data comes back, and the host's UDP port does not answer a probe.
    if (!s.asked && s.traffic.Feed(now, phase, tx, rx_age, host_age)) {
        s.asked = true;
        Log("row 9: the party link is up but no game data came back for %.0f s (%llu datagrams sent) and the host's UDP "
            "port answered no probe: asking about the Nightwatch VPN",
            WaitS(), static_cast<unsigned long long>(tx));
        verdict::Facts f = GuestFacts();
        f.stage = verdict::Stage::NoGameData;
        f.fallback_offer = true;
        coop::asyncio::Print("Online: " + verdict::LogLine(f, HostName(b).empty() ? "the host" : HostName(b)) + "\n");  // past Log's buffer
        AskPlayer(AskKind::NoTraffic, b);
    }
    if (host_known && s.traffic.WantProbe(now)) bbnet::p2p_probe_peer(host_addr, host_port);

    // Row 10: another guest in the host's world is heard on no path.
    if (!s.peers.Fired()) {
        std::vector<PeerSample> samples;
        std::string own_area;
        for (const status::Member& m : b.members)
            if (m.local) own_area = m.area;
        for (const auto& [name, age] : bbnet::p2p_peer_heard()) {
            PeerSample p;
            p.name = name;
            p.silence_ms = age;
            p.same_area = false;
            for (const status::Member& m : b.members)
                if (m.name == name && !m.local) {
                    p.in_world = m.connected && m.in_world;
                    p.same_area = !own_area.empty() && m.area == own_area;
                }
            samples.push_back(std::move(p));
        }
        // Our own path works (the host heard lately): the silence is the peer's, not ours.
        const bool own_path = host_age >= 0 && host_age <= kOwnPathMs;
        const std::string lost = s.peers.Feed(now, phase == Phase::Joined, samples, own_path);
        if (!lost.empty()) {
            Item it;
            it.id = NewId();
            it.type = "signal";
            it.kind = "peer_lost";
            it.to = lost;  // the member nobody hears: the host's question names it
            Request(it);
            Log("row 10: %s, in our area of the host's world, was not heard on any path for %.0f s while the host was: "
                "the launcher asks the host to move the party",
                lost.c_str(), WaitS());
        }
    }

    // Row 11: the link keeps dropping after a working session.
    if (s.drops.Feed(now, phase, g_host_sessions.load(std::memory_order_relaxed)) && !s.asked) {
        s.asked = true;
        Log("row 11: the party link dropped %zu times within the window after a working session: asking about the "
            "Nightwatch VPN",
            s.drops.Recent());
        AskPlayer(AskKind::Drops, b);
    }

    if (EnvOn("BB_ONLINE_SIGNAL_LOG") && now >= s.next_log) {  // diagnosis: the inputs every 10 s
        s.next_log = now + 10;
        Log("signals: state %s, game tx %llu, rx age %lld ms, host heard %lld ms ago, %zu recent drop(s), %d host "
            "restart(s)",
            status::StateName(b.state), static_cast<unsigned long long>(tx), static_cast<long long>(rx_age),
            static_cast<long long>(host_age), s.drops.Recent(), s.drops.HostRestarts());
    }
}

void NoteHostRestart() { g_host_sessions.fetch_add(1, std::memory_order_relaxed); }

}  // namespace party::online::signals
