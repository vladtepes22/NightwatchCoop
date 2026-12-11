// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort, the game's decisions (online_relay_rules.h).
#include "online_relay_rules.h"

#include <cstdlib>
#include <cstring>

namespace party::online::relay {

const char* OutcomeWord(Outcome o) {
    switch (o) {
    case Outcome::None: return "";
    case Outcome::Off: return "off";
    case Outcome::NotAvailable: return "unavailable";
    case Outcome::Trying: return "trying";
    case Outcome::Worked: return "worked";
    case Outcome::Failed: return "failed";
    }
    return "";
}

bool ShouldEngage(double down_s, bool member_relay_busy) {
    return down_s >= (member_relay_busy ? kEngageLateS : kEngageAloneS);
}

bool ParseToken(const std::string& t, std::vector<std::uint8_t>* out) {
    // 90 bytes = 120 symbols exactly (no padding, no remainder bits).
    if (t.size() != 120) return false;
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    std::vector<std::uint8_t> v;
    v.reserve(kTokenLen);
    for (std::size_t i = 0; i < t.size(); i += 4) {
        std::uint32_t x = 0;
        for (int j = 0; j < 4; ++j) {
            const int d = val(t[i + j]);
            if (d < 0) return false;
            x = x << 6 | static_cast<std::uint32_t>(d);
        }
        v.push_back(static_cast<std::uint8_t>(x >> 16));
        v.push_back(static_cast<std::uint8_t>(x >> 8));
        v.push_back(static_cast<std::uint8_t>(x));
    }
    if (v.size() != kTokenLen) return false;
    *out = std::move(v);
    return true;
}

bool ParseTicket(const std::string& t, std::array<std::uint8_t, 32>* out) {
    if (t.size() != 64) return false;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::array<std::uint8_t, 32> v{};
    for (std::size_t i = 0; i < 32; ++i) {
        const int hi = val(t[2 * i]), lo = val(t[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        v[i] = static_cast<std::uint8_t>(hi << 4 | lo);
    }
    *out = v;
    return true;
}

bool ParseAddr(const std::string& t, std::uint32_t* addr, std::uint16_t* port) {
    const std::size_t colon = t.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= t.size() || t.size() > 21) return false;
    std::uint8_t b[4];
    std::size_t pos = 0;
    for (int i = 0; i < 4; ++i) {
        std::size_t end = pos;
        unsigned v = 0;
        while (end < colon && t[end] >= '0' && t[end] <= '9' && end - pos < 3) v = v * 10 + static_cast<unsigned>(t[end++] - '0');
        if (end == pos || v > 255) return false;
        b[i] = static_cast<std::uint8_t>(v);
        pos = end;
        if (i < 3) {
            if (pos >= colon || t[pos] != '.') return false;
            ++pos;
        }
    }
    if (pos != colon) return false;
    unsigned p = 0;
    for (std::size_t i = colon + 1; i < t.size(); ++i) {
        if (t[i] < '0' || t[i] > '9') return false;
        p = p * 10 + static_cast<unsigned>(t[i] - '0');
        if (p > 65535) return false;
    }
    if (p == 0 || b[0] == 0) return false;
    std::memcpy(addr, b, 4);
    *port = static_cast<std::uint16_t>((p >> 8) | ((p & 0xff) << 8));
    return true;
}

bool SwitchOn(const char* env, bool ini) {
    if (env && (env[0] == '0' || env[0] == '1') && env[1] == 0) return env[0] == '1';
    return ini;
}

}  // namespace party::online::relay
