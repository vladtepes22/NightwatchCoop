// Nightwatch online features: the connection signals' pure rules (online_signals_rules.h).
#include "online_signals_rules.h"

#include <algorithm>
#include <cstdlib>

namespace party::online::signals {

Phase PhaseOf(const std::string& state) {
    if (state == "joined") return Phase::Joined;
    if (state == "waiting_for_world" || state == "ringing_bell" || state == "travelling") return Phase::Up;
    if (state == "connecting" || state == "reconnecting") return Phase::Down;
    return Phase::Other;
}

bool TrafficWatch::Feed(double now, Phase phase, std::uint64_t tx, std::int64_t rx_age_ms) {
    if (fired_ || done_) return false;
    if (phase == Phase::Joined) {
        done_ = true;
        return false;
    }
    if (phase != Phase::Up) {
        armed_ = false;
        first_tx_at_ = -1;
        return false;
    }
    if (!armed_) {
        armed_ = true;
        base_tx_ = tx;
        first_tx_at_ = -1;
        return false;
    }
    if (first_tx_at_ < 0) {
        if (tx > base_tx_) first_tx_at_ = now;
        return false;
    }
    // Anything of the game heard since the first datagram went out: the path answers; watch again from here.
    if (rx_age_ms >= 0 && now - static_cast<double>(rx_age_ms) / 1000.0 >= first_tx_at_ - 0.5) {
        base_tx_ = tx;
        first_tx_at_ = -1;
        return false;
    }
    if (now - first_tx_at_ >= wait_s_ && tx >= base_tx_ + min_sent_) {
        fired_ = true;
        return true;
    }
    return false;
}

std::string PeerWatch::Feed(double now, bool self_in_world, const std::vector<PeerSample>& peers) {
    if (fired_) return {};
    std::map<std::string, double> next;
    std::string found;
    for (const PeerSample& p : peers) {
        if (!self_in_world || !p.in_world || p.name.empty()) continue;
        const auto it = together_since_.find(p.name);
        const double since = it != together_since_.end() ? it->second : now;
        next[p.name] = since;
        // silent since the later of: together, heard last
        const double heard_at = p.silence_ms >= 0 ? now - static_cast<double>(p.silence_ms) / 1000.0 : since;
        if (found.empty() && now - std::max(since, heard_at) >= wait_s_) found = p.name;
    }
    together_since_ = std::move(next);
    if (!found.empty()) fired_ = true;
    return found;
}

bool DropWatch::Feed(double now, Phase phase) {
    if (fired_) return false;
    if (phase == Phase::Joined) worked_ = true;
    const bool drop = worked_ && (prev_ == Phase::Up || prev_ == Phase::Joined) && phase == Phase::Down;
    prev_ = phase;
    while (!times_.empty() && now - times_.front() > window_s_) times_.pop_front();
    if (!drop) return false;
    times_.push_back(now);
    if (static_cast<int>(times_.size()) < drops_) return false;
    fired_ = true;
    return true;
}

bool ParseDrops(const char* text, int* drops, double* window_s) {
    if (!text || !*text) return false;
    char* end = nullptr;
    const long n = std::strtol(text, &end, 10);
    if (end == text || *end != '/' || n < 1 || n > 100) return false;
    const char* w = end + 1;
    const double s = std::strtod(w, &end);
    if (end == w || *end != 0 || s < 1 || s > 86400) return false;
    *drops = static_cast<int>(n);
    *window_s = s;
    return true;
}

}  // namespace party::online::signals
