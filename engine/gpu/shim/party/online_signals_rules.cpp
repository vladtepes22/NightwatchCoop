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

bool TrafficWatch::WantProbe(double now) {
    if (fired_ || done_ || phase_ != Phase::Up || now - probed_at_ < kProbeEveryS) return false;
    probed_at_ = now;
    return true;
}

bool TrafficWatch::Feed(double now, Phase phase, std::uint64_t tx, std::int64_t rx_age_ms, std::int64_t host_age_ms) {
    phase_ = phase;
    if (fired_ || done_) return false;
    // Anything from the host's UDP port (the probe's answer) answers as well as the game's own data.
    if (host_age_ms >= 0 && (rx_age_ms < 0 || host_age_ms < rx_age_ms)) rx_age_ms = host_age_ms;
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

std::string PeerWatch::Feed(double now, bool self_in_world, const std::vector<PeerSample>& peers, bool own_path_ok) {
    if (fired_) return {};
    std::map<std::string, double> next;
    std::string found;
    for (const PeerSample& p : peers) {
        if (!self_in_world || !own_path_ok || !p.in_world || !p.same_area || p.name.empty()) continue;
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

void DropWatch::Confirm(double now) {
    pending_ = false;
    times_.push_back(pending_at_);
    while (!times_.empty() && now - times_.front() > window_s_) times_.pop_front();
}

bool DropWatch::Feed(double now, Phase phase, std::uint32_t host_sessions) {
    if (fired_) return false;
    if (phase == Phase::Joined) worked_ = true;
    const bool up = phase == Phase::Up || phase == Phase::Joined;
    const bool drop = worked_ && (prev_ == Phase::Up || prev_ == Phase::Joined) && phase == Phase::Down;
    prev_ = phase;
    while (!times_.empty() && now - times_.front() > window_s_) times_.pop_front();
    // The reconnect of the drop waiting for its confirmation found a fresh host session: the host restarted.
    if (pending_ && host_sessions != pending_sessions_) {
        pending_ = false;
        ++restarts_;
    }
    if (drop) {
        // A drop before the last one was confirmed: that one came back on the same session (it would have been
        // discarded above otherwise), only not for long.
        if (pending_) Confirm(now);
        pending_ = true;
        pending_at_ = now;
        pending_sessions_ = host_sessions;
        up_since_ = -1;
    } else if (pending_ && up) {
        if (up_since_ < 0) up_since_ = now;
        if (now - up_since_ >= kDropConfirmS) Confirm(now);
    } else if (!up) {
        up_since_ = -1;
    }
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
