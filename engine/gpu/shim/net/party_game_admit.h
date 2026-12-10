// SPDX-License-Identifier: GPL-3.0-or-later
// Which sources the party port hands to the game. The port is on the internet; a datagram the route table, the
// link, LAN discovery, the relay and the probe/STUN demux did not take is a GAME datagram, and it was queued for a
// game socket whatever its source. The game's own peer-to-peer parser is then reachable by anyone who knows the
// endpoint. This is the rule that decides, pure (no sockets, no game), unit-tested in tests/test_game_admit.cpp.
//
//   armed    the party runtime has set the gate (party mode). Not armed (single player, a title before any party
//            exists in a build without the runtime): nothing is judged, as before this file.
//   admitted loopback; an address `add_known` was given (a peer the game registered: p2p_add_peer); an address the
//            party runtime's callback names (the roster's member addresses on the host, the host's address on a guest).
//   refused  everything else once armed, which includes "armed but no link yet": nothing is admitted before a party.
//
// A refused datagram is dropped, counted, and named once per source per minute by `take_report`.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace bbnet::udp {

class GameAdmit {
public:
    using Clock = std::chrono::steady_clock;
    using Fn = std::function<bool(std::uint32_t addr)>;  // addr in network order

    struct Refusal {
        std::uint32_t addr = 0;     // network order
        std::uint64_t count = 0;    // since the last report that named it
    };

    // Arms the gate. `fn` is asked for addresses that are not known; it may return false for all (no link).
    void arm(Fn fn) {
        std::lock_guard<std::mutex> lk(mu_);
        fn_ = std::move(fn);
        armed_ = true;
        cache_.clear();
    }
    void disarm() {
        std::lock_guard<std::mutex> lk(mu_);
        fn_ = nullptr;
        armed_ = false;
        cache_.clear();
    }
    bool armed() const {
        std::lock_guard<std::mutex> lk(mu_);
        return armed_;
    }
    // Test aid (env BB_PARTY_GAME_ADMIT_JUDGE_LOOPBACK=1): loopback is judged like any other address, so the smoke
    // harness, whose games all sit on 127.0.0.1, exercises the party's rule instead of the free pass.
    void set_judge_loopback(bool on) {
        std::lock_guard<std::mutex> lk(mu_);
        judge_loopback_ = on;
        cache_.clear();
    }
    // A peer the game itself registered (its address is in the session the game knows).
    void add_known(std::uint32_t addr) {
        std::lock_guard<std::mutex> lk(mu_);
        if (known_.size() < kMaxKnown) known_.insert(addr);
    }
    void clear_known() {
        std::lock_guard<std::mutex> lk(mu_);
        known_.clear();
        cache_.clear();
    }

    // True: queue the datagram. False: drop it (counted).
    // The callback walks the party's roster under the link's locks, and this runs for every datagram of the party
    // port: its answer is kept per address for kYesMs (a member) / kNoMs (a stranger; short, so a member who has just
    // joined is not refused for long).
    bool allow(std::uint32_t addr, Clock::time_point now) {
        Fn fn;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!armed_) return true;
            if ((addr & 0xff) == 127 && !judge_loopback_) return true;  // network order: the first byte
            if (known_.count(addr)) return true;
            const auto it = cache_.find(addr);
            if (it != cache_.end() && now < it->second.until) {
                if (it->second.yes) return true;
                return refuse_locked(addr);
            }
            fn = fn_;
        }
        const bool yes = fn && fn(addr);  // outside the lock: the callback takes the link's locks
        std::lock_guard<std::mutex> lk(mu_);
        if (cache_.size() >= kMaxCache) cache_.clear();
        cache_[addr] = {yes, now + std::chrono::milliseconds(yes ? kYesMs : kNoMs)};
        if (yes) return true;
        return refuse_locked(addr);
    }

    std::uint64_t refused() const {
        std::lock_guard<std::mutex> lk(mu_);
        return refused_;
    }
    // The sources refused since the last call that returned them, at most one call a minute
    // (empty in between and when nothing was refused). The caller logs one line naming them.
    std::vector<Refusal> take_report(Clock::time_point now) {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<Refusal> out;
        if (refusals_.empty()) return out;
        if (reported_ && now - last_report_ < std::chrono::seconds(60)) return out;
        for (const auto& [a, c] : refusals_) out.push_back({a, c});
        refusals_.clear();
        last_report_ = now;
        reported_ = true;
        return out;
    }

    static constexpr int kYesMs = 1000;
    static constexpr int kNoMs = 250;
    static constexpr std::size_t kMaxCache = 256;
    static constexpr std::size_t kMaxKnown = 256;
    static constexpr std::size_t kMaxSources = 64;  // distinct strangers remembered between two reports

private:
    bool refuse_locked(std::uint32_t addr) {
        ++refused_;
        if (refusals_.size() < kMaxSources || refusals_.count(addr)) ++refusals_[addr];
        return false;
    }
    struct Decision {
        bool yes = false;
        Clock::time_point until{};
    };
    mutable std::mutex mu_;
    std::map<std::uint32_t, Decision> cache_;
    bool armed_ = false;
    bool judge_loopback_ = false;
    Fn fn_;
    std::set<std::uint32_t> known_;
    std::map<std::uint32_t, std::uint64_t> refusals_;
    std::uint64_t refused_ = 0;
    Clock::time_point last_report_{};
    bool reported_ = false;
};

}  // namespace bbnet::udp
