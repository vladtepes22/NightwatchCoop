// SPDX-License-Identifier: GPL-3.0-or-later
// Light zone blends, the pure part (zone_blend.h). Test: zone-blend-test (tests/test_zone_blend.cpp).
//
// Each frame of a blend the game writes float(new) * t + float(old) * (1 - t) into the graphics parameter, t being the time
// since the zone changed over the blend time. For whole numbers it then cuts the fraction off, and in floats 3 * t + 3 * (1 - t)
// is 2.9999998 for some t: a parameter that is 3 in both zones is 2 for that frame. Which t come up depends on the frame times.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace BbEngine::ZoneBlendRules {

/// The value to store for a parameter that goes from `old_value` to `new_value` when the game's blend gave `blended`.
/// Equal values stay as they are, and a result outside the two (only the rounding does that: 3 -> 4 starting with 2) is the
/// nearer one. Everything between is the game's: it cuts towards zero, so 0 -> 1 changes on the last frame, 1 -> 0 on the
/// first, and -1 -> 3 passes 0, 1 and 2, ids included.
template <typename T>
constexpr T Keep(T old_value, T new_value, T blended) {
    return std::clamp(blended, std::min(old_value, new_value), std::max(old_value, new_value));
}

/// Four bytes in one word (a colour): the game blends each byte by itself.
struct Bytes4 {
    std::uint8_t v[4];
    bool operator==(const Bytes4&) const = default;
};
constexpr Bytes4 Keep(Bytes4 old_value, Bytes4 new_value, Bytes4 blended) {
    Bytes4 out{};
    for (int i = 0; i < 4; ++i) out.v[i] = Keep(old_value.v[i], new_value.v[i], blended.v[i]);
    return out;
}

// The game's parameter object: a list of (zone id, value) at +0x30; a value of 8 bytes is aligned to +0x20.
constexpr std::size_t kList = 0x30, kNext = 0x10, kId = 0x18;
template <typename T> constexpr std::size_t kValue = sizeof(T) == 8 ? 0x20 : 0x1c;

template <typename T> T Load(const void* at) {
    T v;
    std::memcpy(&v, at, sizeof(v));
    return v;
}

template <typename T> const std::uint8_t* FindValue(const std::uint8_t* param, std::uint32_t zone) {
    auto* node = Load<const std::uint8_t*>(param + kList);
    while (node && Load<std::uint32_t>(node + kId) != zone) node = Load<const std::uint8_t*>(node + kNext);
    return node ? node + kValue<T> : nullptr;
}

/// The game's blend: false when the zone has no value for the parameter (`out` is then left alone).
using BlendFn = bool(__attribute__((sysv_abi)) *)(const std::uint8_t* param, std::uint32_t zone, const void* old_value,
                                                  void* out, float t);

/// Runs the game's blend and corrects its result by Keep. True in `*corrected` when it had to.
template <typename T>
bool Blend(BlendFn game, const std::uint8_t* param, std::uint32_t zone, const void* old_value, void* out, float t,
           bool* corrected) {
    *corrected = false;
    if (!(t > 0.0f && t < 1.0f)) return game(param, zone, old_value, out, t); // the game copies the old or the new value
    const T from = Load<T>(old_value); // read first: `out` may be the same place
    if (!game(param, zone, old_value, out, t)) return false;
    const auto* to = FindValue<T>(param, zone);
    if (!to) return true;
    const T blended = Load<T>(out);
    const T kept = Keep(from, Load<T>(to), blended);
    if (!(kept == blended)) {
        std::memcpy(out, &kept, sizeof(kept));
        *corrected = true;
    }
    return true;
}

} // namespace BbEngine::ZoneBlendRules
