// Nightwatch online features, game side (work/briefs/friends.md F2 rows 9, 10, 11): the connection signals a guest's game
// gives when its party is in trouble the title's login wait (row 6) cannot see. Pure rules for online_signals.cpp and its
// native test (party-online-signals-test): the caller feeds what it reads twice a second, a rule says once when to act.
//
//   row 9  TrafficWatch: the party link is up (TCP), the game sends its datagrams, nothing of the game comes back
//          (the game's UDP is blocked) and the join never reached the host's world -> the guest is asked in game.
//   row 10 PeerWatch:    another guest in the host's world with this one is not heard through any path (direct, IPv6 or
//          the host relay) -> the launcher asks the host to move the party (every member asked).
//   row 11 DropWatch:    after a working session the link keeps dropping (kDrops lost links within kDropWindowS)
//          -> the guest is asked in game.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace party::online::signals {

constexpr double kWaitS = 30.0;           // rows 9 and 10: silence this long
constexpr std::uint64_t kMinSent = 3;     // row 9: the game sent at least this many datagrams in that time (an unanswered
                                         // join sends few: 11 in 80 s in the udp=0 row)
constexpr int kDrops = 3;                 // row 11: this many lost links ...
constexpr double kDropWindowS = 600.0;    // ... within this long (10 minutes)

/// The board's state as the rules read it (party_status.h StateName): the link up and in the host's world, up but not
/// there (title, own world, ringing, travelling), down (connecting, reconnecting), or anything else (off, error).
enum class Phase : std::uint8_t { Other, Down, Up, Joined };

/// party_status.h StateName -> Phase.
Phase PhaseOf(const std::string& state);

/// Row 9. Feed(now, ...) twice a second; true once: the link has been up, the game sent at least `min_sent` datagrams
/// over `wait_s` since its first one after the link came up, and not one game datagram came back in that time. A game
/// datagram heard resets the wait (the path answers); being in the host's world ends the watch for good (later trouble
/// is row 11's).
class TrafficWatch {
public:
    explicit TrafficWatch(double wait_s = kWaitS, std::uint64_t min_sent = kMinSent) : wait_s_(wait_s), min_sent_(min_sent) {}
    /// `tx`: game datagrams sent so far (a counter); `rx_age_ms`: since the last game datagram received (-1 never).
    bool Feed(double now, Phase phase, std::uint64_t tx, std::int64_t rx_age_ms);
    bool Fired() const { return fired_; }
    bool Done() const { return done_; }

private:
    double wait_s_;
    std::uint64_t min_sent_;
    bool fired_ = false, done_ = false, armed_ = false;
    std::uint64_t base_tx_ = 0;
    double first_tx_at_ = -1;
};

/// What the net layer knows of another guest (row 10).
struct PeerSample {
    std::string name;            // the peer's party name (the game's online id)
    bool in_world = false;       // the roster has it in the host's world, connected
    std::int64_t silence_ms = -1;  // since anything came from it on any path; -1 never
};

/// Row 10. Feed(now, ...) twice a second; returns, once, the name of a guest that has been in the host's world together
/// with this one for `wait_s` and was not heard on any path for `wait_s` ("" otherwise). Leaving the world (either side)
/// restarts that peer's clock.
class PeerWatch {
public:
    explicit PeerWatch(double wait_s = kWaitS) : wait_s_(wait_s) {}
    std::string Feed(double now, bool self_in_world, const std::vector<PeerSample>& peers);
    bool Fired() const { return fired_; }

private:
    double wait_s_;
    bool fired_ = false;
    std::map<std::string, double> together_since_;
};

/// Row 11. Feed(now, phase) twice a second; true once: `drops` times the link went from up to down within `window_s`, all
/// after this guest had been in the host's world (a working session). Off / error in between is no drop.
class DropWatch {
public:
    explicit DropWatch(int drops = kDrops, double window_s = kDropWindowS) : drops_(drops), window_s_(window_s) {}
    bool Feed(double now, Phase phase);
    bool Fired() const { return fired_; }
    std::size_t Recent() const { return times_.size(); }

private:
    int drops_;
    double window_s_;
    bool fired_ = false, worked_ = false;
    Phase prev_ = Phase::Other;
    std::deque<double> times_;
};

/// "3/600" (drops / seconds) for the test aid BB_ONLINE_DROPS; false (outputs untouched) for anything else.
bool ParseDrops(const char* text, int* drops, double* window_s);

}  // namespace party::online::signals
