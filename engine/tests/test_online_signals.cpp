// The connection signals of F2 rows 9, 10, 11 (party/online_signals_rules.h). ninja -C out/gpu party-online-signals-test
#include "party/online_signals_rules.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);   \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

using namespace party::online::signals;

static void Phases() {
    CHECK(PhaseOf("joined") == Phase::Joined);
    for (const char* s : {"waiting_for_world", "ringing_bell", "travelling"}) CHECK(PhaseOf(s) == Phase::Up);
    for (const char* s : {"connecting", "reconnecting"}) CHECK(PhaseOf(s) == Phase::Down);
    for (const char* s : {"off", "error", "starting", "hosting", ""}) CHECK(PhaseOf(s) == Phase::Other);
}

// Row 9: sends without an answer for 30 s fire once; an answer, a join or the link going down do not.
static void Traffic() {
    {  // UDP blocked: the link is up, the game sends 2 datagrams a tick, nothing comes back
        TrafficWatch w(30, 20);
        std::uint64_t tx = 5;  // sent before the link came up (the title's own traffic) does not count
        bool fired = false;
        double at = 0;
        for (double t = 0; t <= 60; t += 0.5) {
            if (t >= 2) tx += 2;
            if (w.Feed(t, Phase::Up, tx, -1)) {
                CHECK(!fired);
                fired = true;
                at = t;
            }
        }
        CHECK(fired && w.Fired());
        CHECK(at >= 32 && at <= 33);  // first datagram after the link was up at 2.5 s, plus 30 s
    }
    {  // the host answers: game data heard after our first datagram resets the wait, every time
        TrafficWatch w(30, 20);
        std::uint64_t tx = 0;
        for (double t = 0; t <= 120; t += 0.5) {
            tx += 2;
            const std::int64_t age = 200;  // heard 0.2 s ago, always
            CHECK(!w.Feed(t, Phase::Up, tx, age));
        }
    }
    {  // heard once early, then silence: the wait restarts at the next datagram
        TrafficWatch w(30, 20);
        std::uint64_t tx = 0;
        bool fired = false;
        double at = 0, heard_at = 10;
        for (double t = 0; t <= 80; t += 0.5) {
            tx += 1;
            const std::int64_t age = t >= heard_at ? static_cast<std::int64_t>((t - heard_at) * 1000) : -1;
            if (w.Feed(t, Phase::Up, tx, age) && !fired) {
                fired = true;
                at = t;
            }
        }
        CHECK(fired && at >= 40 && at <= 42);
    }
    {  // the defaults on what the udp=0 row showed: an unanswered join sends few (5 before the link, 16 by 80 s)
        TrafficWatch w;
        bool fired = false;
        double at = 0;
        for (double t = 0; t <= 90; t += 0.5) {
            const std::uint64_t tx = t < 10 ? 5 : t < 30 ? 7 : t < 40 ? 9 : t < 50 ? 13 : 16;
            if (w.Feed(t, t < 2 ? Phase::Down : Phase::Up, tx, -1) && !fired) {
                fired = true;
                at = t;
            }
        }
        CHECK(fired && at >= 40 && at <= 40.5);  // first datagram after the link at 10 s, 30 s on, 4 sent by then
    }
    {  // one datagram in 30 s (a stray keepalive) is not a join that tries: no signal
        TrafficWatch w;
        for (double t = 0; t <= 100; t += 0.5) CHECK(!w.Feed(t, Phase::Up, t >= 5 ? 1 : 0, -1));
    }
    {  // too few datagrams (the game is not trying): no signal
        TrafficWatch w(30, 20);
        for (double t = 0; t <= 100; t += 0.5) CHECK(!w.Feed(t, Phase::Up, t > 1 ? 5 : 0, -1));
    }
    {  // in the host's world once: the watch ends (row 11 takes later trouble)
        TrafficWatch w(30, 20);
        std::uint64_t tx = 0;
        CHECK(!w.Feed(0, Phase::Up, tx, -1));
        CHECK(!w.Feed(1, Phase::Joined, tx, 100));
        CHECK(w.Done());
        for (double t = 2; t <= 100; t += 0.5) CHECK(!w.Feed(t, Phase::Up, tx += 5, -1));
    }
    {  // the link went down meanwhile: the clock starts again once it is up
        TrafficWatch w(30, 20);
        std::uint64_t tx = 0;
        for (double t = 0; t <= 25; t += 0.5) CHECK(!w.Feed(t, Phase::Up, tx += 2, -1));
        CHECK(!w.Feed(25.5, Phase::Down, tx, -1));
        bool fired = false;
        for (double t = 26; t <= 50; t += 0.5) fired = w.Feed(t, Phase::Up, tx += 2, -1) || fired;
        CHECK(!fired);
        for (double t = 50.5; t <= 60; t += 0.5) fired = w.Feed(t, Phase::Up, tx += 2, -1) || fired;
        CHECK(fired);
    }
    {  // on the title before the link (Down / Other): nothing
        TrafficWatch w(30, 20);
        for (double t = 0; t <= 100; t += 0.5) CHECK(!w.Feed(t, t < 50 ? Phase::Down : Phase::Other, 1000 + t, -1));
    }
    {  // the host's game is silent (a load, the NG+ credits) but its UDP port answers the probe: no signal
        TrafficWatch w(30, 3);
        std::uint64_t tx = 0;
        int probes = 0;
        double answered = -1;
        for (double t = 0; t <= 200; t += 0.5) {
            tx += 1;
            const std::int64_t host = answered < 0 ? -1 : static_cast<std::int64_t>((t - answered) * 1000);
            CHECK(!w.Feed(t, Phase::Up, tx, -1, host));
            if (w.WantProbe(t)) {
                ++probes;
                answered = t;  // answered at once
            }
        }
        CHECK(probes >= 95 && probes <= 101);  // every 2 s while up
    }
    {  // UDP blocked both ways: the probes go unanswered as well: the signal
        TrafficWatch w(30, 3);
        std::uint64_t tx = 0;
        bool fired = false;
        for (double t = 0; t <= 60 && !fired; t += 0.5) {
            fired = w.Feed(t, Phase::Up, tx += 1, -1, -1);
            if (!fired) w.WantProbe(t);
        }
        CHECK(fired && !w.WantProbe(100));  // no probes once fired
    }
    {  // no probes on the title, after the host's world or before the link
        TrafficWatch w(30, 3);
        w.Feed(0, Phase::Down, 0, -1);
        CHECK(!w.WantProbe(0));
        w.Feed(1, Phase::Up, 0, -1);
        CHECK(w.WantProbe(1) && !w.WantProbe(2) && w.WantProbe(3));
        w.Feed(4, Phase::Joined, 1, 10);
        CHECK(!w.WantProbe(10));
    }
    {  // an old answer (before our first datagram) does not count
        TrafficWatch w(30, 3);
        std::uint64_t tx = 0;
        bool fired = false;
        for (double t = 0; t <= 50; t += 0.5) fired = w.Feed(t, Phase::Up, t >= 5 ? ++tx : tx, -1, static_cast<std::int64_t>((t + 100) * 1000)) || fired;
        CHECK(fired);
    }
}

// Row 10: a peer in the host's world with us, silent for 30 s on every path.
static void Peers() {
    {
        PeerWatch w(30);
        std::string got;
        double at = 0;
        for (double t = 0; t <= 60; t += 0.5) {
            // Bob answers always; Cara went silent at t = 10 (heard before that)
            const std::int64_t cara = t < 10 ? 100 : static_cast<std::int64_t>((t - 10) * 1000);
            const std::string r = w.Feed(t, true, {{"Bob", true, 50}, {"Cara", true, cara}});
            if (!r.empty()) {
                CHECK(got.empty());
                got = r;
                at = t;
            }
        }
        CHECK(got == "Cara" && at >= 40 && at <= 40.5 && w.Fired());
    }
    {  // never heard: counted from the moment both are in the world
        PeerWatch w(30);
        std::string got;
        double at = 0;
        for (double t = 0; t <= 60; t += 0.5) {
            const std::string r = w.Feed(t, t >= 5, {{"Dan", t >= 8, -1}});
            if (!r.empty() && got.empty()) {
                got = r;
                at = t;
            }
        }
        CHECK(got == "Dan" && at >= 38 && at <= 38.5);
    }
    {  // the peer in its own world (or this guest out of the host's world): silence is expected, no signal
        PeerWatch w(30);
        for (double t = 0; t <= 100; t += 0.5) {
            CHECK(w.Feed(t, true, {{"Eve", false, -1}}).empty());
            CHECK(w.Feed(t, false, {{"Eve", true, -1}}).empty());
        }
    }
    {  // another area (split travel), or a load between areas: silence is expected; the clock restarts
        PeerWatch w(30);
        for (double t = 0; t <= 100; t += 0.5) CHECK(w.Feed(t, true, {{"Gil", true, -1, false}}).empty());
        for (double t = 100.5; t <= 125; t += 0.5) CHECK(w.Feed(t, true, {{"Gil", true, -1, true}}).empty());
        CHECK(w.Feed(126, true, {{"Gil", true, -1, false}}).empty());
        for (double t = 126.5; t <= 150; t += 0.5) CHECK(w.Feed(t, true, {{"Gil", true, -1, true}}).empty());
        CHECK(w.Feed(157, true, {{"Gil", true, -1, true}}) == "Gil");
    }
    {  // this guest does not hear the host either: its own path is the trouble (rows 9 / 11), not the peer
        PeerWatch v(30);
        std::string got;
        double at = 0;
        for (double t = 0; t <= 100 && got.empty(); t += 0.5) {
            got = v.Feed(t, true, {{"Ivy", true, -1}}, !(t >= 20 && t < 25));
            at = t;
        }
        CHECK(got == "Ivy" && at >= 55 && at <= 55.5);  // 30 s from the moment its own path worked again
        PeerWatch u(30);
        for (double t = 0; t <= 100; t += 0.5) CHECK(u.Feed(t, true, {{"Jo", true, -1}}, false).empty());
    }
    {  // leaving the world in between restarts the clock
        PeerWatch w(30);
        for (double t = 0; t <= 25; t += 0.5) CHECK(w.Feed(t, true, {{"Fay", true, -1}}).empty());
        CHECK(w.Feed(25.5, false, {{"Fay", true, -1}}).empty());
        for (double t = 26; t <= 55; t += 0.5) CHECK(w.Feed(t, true, {{"Fay", true, -1}}).empty());
        CHECK(w.Feed(56.5, true, {{"Fay", true, -1}}) == "Fay");
        CHECK(w.Feed(100, true, {{"Fay", true, -1}}).empty());  // once
    }
}

// Row 11: 3 lost links within 10 minutes after a working session, each confirmed by a reconnect to the same host
// session (up for kDropConfirmS); a reconnect that found a fresh host session (the host restarted) is no drop.
static void Drops() {
    {
        DropWatch w(3, 600);
        double t = 0;
        auto step = [&](Phase p, double dt) { t += dt; return w.Feed(t, p); };
        // before any working session: drops while joining do not count
        for (int i = 0; i < 5; ++i) {
            CHECK(!step(Phase::Up, 5));
            CHECK(!step(Phase::Down, 5));
        }
        CHECK(w.Recent() == 0);
        CHECK(!step(Phase::Up, 5));
        CHECK(!step(Phase::Joined, 30));
        CHECK(!step(Phase::Down, 60));  // 1
        CHECK(!step(Phase::Down, 1));   // still down: the same drop
        CHECK(w.Recent() == 0);         // not confirmed while down
        CHECK(!step(Phase::Up, 3));
        CHECK(!step(Phase::Joined, 5));  // up 5 s on the same session: confirmed
        CHECK(w.Recent() == 1);
        CHECK(!step(Phase::Down, 120));  // 2
        CHECK(!step(Phase::Joined, 5));  // the first sample up
        CHECK(w.Recent() == 1);
        CHECK(!step(Phase::Joined, 3));  // up 3 s: confirmed
        CHECK(w.Recent() == 2);
        CHECK(!step(Phase::Down, 120));  // 3 within 10 minutes: fires once its reconnect confirms it
        CHECK(!step(Phase::Joined, 1));
        CHECK(!step(Phase::Joined, 1));
        CHECK(step(Phase::Joined, 2));
        CHECK(w.Fired());
        CHECK(!step(Phase::Down, 5));  // once
        CHECK(!step(Phase::Joined, 5));
    }
    {  // spread out: the oldest leave the window
        DropWatch w(3, 600);
        double t = 0;
        CHECK(!w.Feed(t, Phase::Joined));
        for (int i = 0; i < 6; ++i) {
            t += 400;
            CHECK(!w.Feed(t, Phase::Down));
            t += 5;
            CHECK(!w.Feed(t, Phase::Joined));
            t += 5;
            CHECK(!w.Feed(t, Phase::Joined));
        }
        CHECK(w.Recent() <= 2 && !w.Fired());
    }
    {  // leaving (off / error) and coming back is no drop
        DropWatch w(2, 600);
        double t = 0;
        CHECK(!w.Feed(t += 1, Phase::Joined));
        CHECK(!w.Feed(t += 1, Phase::Other));
        CHECK(!w.Feed(t += 1, Phase::Down));
        CHECK(!w.Feed(t += 1, Phase::Up));
        CHECK(!w.Feed(t += 1, Phase::Other));
        CHECK(!w.Feed(t += 1, Phase::Down));
        CHECK(!w.Feed(t += 5, Phase::Up));
        CHECK(w.Recent() == 0);
        CHECK(!w.Feed(t += 1, Phase::Down));  // 1: up -> down after a working session
        CHECK(!w.Feed(t += 1, Phase::Up));
        CHECK(!w.Feed(t += 1, Phase::Down));  // 2 (1 came back for a moment on the same session: counted)
        CHECK(w.Recent() == 1);
        CHECK(!w.Feed(t += 1, Phase::Up));
        CHECK(w.Feed(t += 3, Phase::Up));
    }
    {  // the host restarts (crash, exit-75 relaunch): its reconnects find a fresh session and are no drops
        DropWatch w(3, 600);
        double t = 0;
        std::uint32_t sessions = 0;
        CHECK(!w.Feed(t += 1, Phase::Joined, sessions));
        for (int i = 0; i < 5; ++i) {
            CHECK(!w.Feed(t += 30, Phase::Down, sessions));
            CHECK(!w.Feed(t += 40, Phase::Down, sessions));  // the host's game relaunches
            ++sessions;                                       // its WELCOME did not resume ours
            CHECK(!w.Feed(t += 1, Phase::Up, sessions));
            CHECK(!w.Feed(t += 10, Phase::Joined, sessions));
        }
        CHECK(!w.Fired() && w.Recent() == 0 && w.HostRestarts() == 5);
        // the session count may change a moment after the link shows up again: still within the confirmation time
        CHECK(!w.Feed(t += 30, Phase::Down, sessions));
        CHECK(!w.Feed(t += 5, Phase::Up, sessions));
        CHECK(!w.Feed(t += 1, Phase::Up, ++sessions));
        CHECK(!w.Feed(t += 10, Phase::Joined, sessions));
        CHECK(w.Recent() == 0 && w.HostRestarts() == 6);
        // and real drops between restarts still count
        for (int i = 0; i < 2; ++i) {
            CHECK(!w.Feed(t += 30, Phase::Down, sessions));
            CHECK(!w.Feed(t += 5, Phase::Up, sessions));
            CHECK(!w.Feed(t += 5, Phase::Joined, sessions));
        }
        CHECK(w.Recent() == 2 && !w.Fired());
        CHECK(!w.Feed(t += 30, Phase::Down, sessions));
        CHECK(!w.Feed(t += 5, Phase::Joined, sessions));
        CHECK(w.Feed(t += 5, Phase::Joined, sessions));
    }
    {  // the test aid
        int n = 0;
        double s = 0;
        CHECK(ParseDrops("3/600", &n, &s) && n == 3 && s == 600);
        CHECK(ParseDrops("2/90.5", &n, &s) && n == 2 && s == 90.5);
        n = 7;
        for (const char* bad : {"", "3", "3/", "/600", "0/600", "3/0", "3/600x", "x/1", "101/60"}) CHECK(!ParseDrops(bad, &n, &s));
        CHECK(!ParseDrops(nullptr, &n, &s) && n == 7);
    }
}

int main() {
    Phases();
    Traffic();
    Peers();
    Drops();
    std::puts("party-online-signals-test: ok");
    return 0;
}
