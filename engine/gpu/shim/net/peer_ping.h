// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>

namespace bbnet {
// A guest has the host's RTT in its roster, but needs its own samples for the other guests.
// Only probe peers requested by a current roster. Never treat a path-discovery ack as a sample.
class PeerPing {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    struct Peer {
        std::string name;
        Time bound{}, wanted{}, sent{}, received{};
        std::uint32_t pending = 0, ms = 0;
    };
    std::mutex mu;
    std::map<std::uint64_t, Peer> peers;
    std::uint32_t serial = 0;

public:
    static constexpr std::size_t kMaxPeers = 64;

    // A full table gives up the peer the roster asked for longest ago: a player who left is not read any more, and
    // a party is far smaller than the table.
    void bind(std::uint64_t key, const char* name, Time now = Clock::now()) {
        if (!name || !*name) return;
        std::lock_guard lock(mu);
        for (auto it = peers.begin(); it != peers.end();) {
            if (it->first != key && it->second.name == name) it = peers.erase(it);
            else ++it;
        }
        if (peers.size() >= kMaxPeers && !peers.count(key))
            peers.erase(std::min_element(peers.begin(), peers.end(), [](const auto& a, const auto& b) {
                return std::max(a.second.bound, a.second.wanted) < std::max(b.second.bound, b.second.wanted);
            }));
        auto& p = peers[key];
        if (p.name != name) p = Peer{name};
        p.bound = now;
    }

    std::uint32_t read(const std::string& name, Time now = Clock::now()) {
        std::lock_guard lock(mu);
        for (auto& [key, p] : peers) {
            if (p.name != name) continue;
            p.wanted = now;
            return now - p.received < std::chrono::seconds(4) ? p.ms : 0;
        }
        return 0;
    }

    std::uint32_t start(std::uint64_t key, Time now) {
        std::lock_guard lock(mu);
        auto it = peers.find(key);
        if (it == peers.end()) return 0;
        auto& p = it->second;
        if (p.wanted == Time{} || now - p.wanted > std::chrono::seconds(3) ||
            now - p.sent < std::chrono::seconds(1)) return 0;
        p.sent = now;
        if (++serial == 0) ++serial;
        return p.pending = serial;
    }

    bool known(std::uint64_t key) {
        std::lock_guard lock(mu);
        return peers.count(key) != 0;
    }

    // Return the first fresh sample for diagnostics, without logging every exchange.
    std::uint32_t finish(std::uint64_t key, std::uint32_t id, Time now) {
        std::lock_guard lock(mu);
        auto it = peers.find(key);
        if (!id || it == peers.end() || it->second.pending != id) return 0;
        auto& p = it->second;
        p.pending = 0;
        if (now < p.sent || now - p.sent >= std::chrono::seconds(1)) return 0;
        const bool first = !p.ms || now - p.received >= std::chrono::seconds(4);
        p.received = now;
        p.ms = static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - p.sent).count());
        if (!p.ms) p.ms = 1;
        return first ? p.ms : 0;
    }
};

inline PeerPing& peer_ping() {
    static PeerPing samples;
    return samples;
}
}  // namespace bbnet
