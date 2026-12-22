// SPDX-License-Identifier: GPL-3.0-or-later
// Light zone blends (shim/engine/zone_blend_rules.h) against the game's arithmetic, at every frame rate and with uneven frames.
#include "zone_blend_rules.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <random>
#include <type_traits>
#include <vector>

namespace R = BbEngine::ZoneBlendRules;

namespace {
// What the game's functions compute (0x29262f0 and its eight siblings), in single precision throughout.
template <typename T> T GameMix(T from, T to, float t) {
    volatile float a = static_cast<float>(to) * t;
    volatile float rest = 1.0f - t;
    volatile float b = rest * static_cast<float>(from);
    volatile float sum = a + b;
    if constexpr (sizeof(T) == 8 && std::is_unsigned_v<T>) return sum >= 0x1p63f ? static_cast<T>(static_cast<std::int64_t>(sum - 0x1p63f)) ^ (T{1} << 63) : static_cast<T>(static_cast<std::int64_t>(sum));
    else return static_cast<T>(static_cast<std::int64_t>(sum));
}
R::Bytes4 GameMix(R::Bytes4 from, R::Bytes4 to, float t) {
    R::Bytes4 out{};
    for (int i = 0; i < 4; ++i) out.v[i] = GameMix(from.v[i], to.v[i], t);
    return out;
}
template <typename T>
bool __attribute__((sysv_abi)) Game(const std::uint8_t* param, std::uint32_t zone, const void* old_value, void* out, float t) {
    const auto* to = R::FindValue<T>(param, zone);
    if (!to) return false;
    const T from = R::Load<T>(old_value), target = R::Load<T>(to);
    const T v = t <= 0.0f ? from : t >= 1.0f ? target : GameMix(from, target, t);
    std::memcpy(out, &v, sizeof(v));
    return true;
}

// A parameter with values for zone 7 (never asked for) and zone 9.
template <typename T> struct Param {
    alignas(8) std::uint8_t object[0x40]{}, other[0x28]{}, node[0x28]{};
    explicit Param(T value) {
        const std::uint8_t *first = other, *second = node;
        const std::uint32_t a = 7, b = 9;
        const T decoy{};
        std::memcpy(object + 0x30, &first, 8);
        std::memcpy(other + 0x10, &second, 8);
        std::memcpy(other + 0x18, &a, 4);
        std::memcpy(node + 0x18, &b, 4);
        std::memcpy(other + (sizeof(T) == 8 ? 0x20 : 0x1c), &decoy, sizeof(T));
        std::memcpy(node + (sizeof(T) == 8 ? 0x20 : 0x1c), &value, sizeof(T));
    }
};

// The zone update's clock (0x2184571): the frame times add up, t = elapsed / blend time, 1 once it is over.
template <typename Next> std::vector<float> Times(float blend_time, Next next) {
    std::vector<float> out;
    volatile float elapsed = 0.0f;
    for (;;) {
        elapsed = elapsed + next();
        if (elapsed > blend_time) break;
        volatile float t = elapsed / blend_time;
        out.push_back(t > 1.0f ? 1.0f : t);
    }
    out.push_back(1.0f);
    return out;
}
std::vector<float> Steady(float blend_time, int fps) {
    return Times(blend_time, [&] { return 1.0f / static_cast<float>(fps); });
}

int g_wrong = 0; // frames on which the game's own result was corrected

template <typename T> void Run(T from, T to, const std::vector<float>& times) {
    Param<T> param(to);
    for (float t : times) {
        T out = from, game{};
        bool corrected = false;
        assert(Game<T>(param.object, 9, &from, &game, t));
        assert(R::Blend<T>(Game<T>, param.object, 9, &from, &out, t, &corrected));
        if (from == to) assert(out == to);
        if (t >= 1.0f) assert(out == to && !corrected);
        assert(corrected == !(out == game));
        g_wrong += corrected;
        if constexpr (std::is_integral_v<T>) {
            const T lo = std::min(from, to), hi = std::max(from, to);
            assert(out >= lo && out <= hi);
            if (game >= lo && game <= hi) assert(out == game); // anything sane is the game's own
        }
        T same = from; // the old value and the result in one place
        assert(R::Blend<T>(Game<T>, param.object, 9, &same, &same, t, &corrected) && same == out);
    }
}

template <typename T> void Kinds(const std::vector<float>& times) {
    using L = std::numeric_limits<T>;
    std::vector<T> values{0, 1, 2, 3, 4, 5, 6, 7, 11, 13, 61, 62, 120, L::max(), static_cast<T>(L::max() - 1), L::min()};
    if constexpr (std::is_signed_v<T>) values.insert(values.end(), {T(-1), T(-3), T(-7)});
    if constexpr (sizeof(T) >= 4) values.insert(values.end(), {T(2048), T(16777217), T(1105602806)});
    for (T from : values) {
        Run<T>(from, from, times);
        for (T to : values) Run<T>(from, to, times);
    }
}
void AllKinds(const std::vector<float>& times) {
    Kinds<std::uint64_t>(times);
    Kinds<std::uint32_t>(times);
    Kinds<std::uint16_t>(times);
    Kinds<std::uint8_t>(times);
    Kinds<std::int64_t>(times);
    Kinds<std::int32_t>(times);
    Kinds<std::int16_t>(times);
    Kinds<std::int8_t>(times);
    for (int i = 0; i < 256; ++i) {
        const auto c = static_cast<std::uint8_t>(i);
        Run<R::Bytes4>({{c, 3, 255, 7}}, {{c, 3, 255, 7}}, times);
        Run<R::Bytes4>({{c, 3, 200, 7}}, {{static_cast<std::uint8_t>(255 - i), 3, 10, 7}}, times);
    }
}

int Drops(int value, const std::vector<float>& times) {
    int n = 0;
    for (float t : times)
        if (t < 1.0f) n += GameMix(value, value, t) != value;
    return n;
}
std::vector<int> Seen(int from, int to, const std::vector<float>& times) {
    std::vector<int> out;
    Param<int> param(to);
    for (float t : times) {
        int v = from;
        bool corrected;
        R::Blend<int>(Game<int>, param.object, 9, &from, &v, t, &corrected);
        if (out.empty() || out.back() != v) out.push_back(v);
    }
    return out;
}
}

int main() {
    // The fault as the game has it: 3 in both zones, half a second.
    assert(Drops(3, Steady(0.5f, 30)) == 0 && Drops(3, Steady(0.5f, 90)) == 0);
    assert(Drops(3, Steady(0.5f, 60)) == 2 && Drops(3, Steady(0.5f, 120)) == 2 && Drops(3, Steady(0.5f, 144)) == 1);

    for (int fps : {30, 40, 48, 60, 72, 75, 90, 100, 120, 144, 165, 180, 239, 240})
        for (float blend_time : {0.1f, 0.5f, 1.0f, 3.0f}) AllKinds(Steady(blend_time, fps));

    // Uneven frames, 240 to 30 FPS from one to the next.
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> dt(1.0f / 240, 1.0f / 30);
    for (int i = 0; i < 40; ++i) AllKinds(Times(0.5f, [&] { return dt(rng); }));
    assert(g_wrong > 0);

    // 3 -> 4 may not start with 2.
    assert(R::Keep(3, 4, 2) == 3 && R::Keep(4, 3, 2) == 3 && R::Keep(-3, -4, -2) == -3 && R::Keep(3, 5, 4) == 4);

    // Different values go through what they go through at 30 FPS, at any rate.
    for (int fps : {30, 60, 90, 120, 144, 240}) {
        const auto times = Steady(0.5f, fps);
        assert((Seen(0, 1, times) == std::vector<int>{0, 1}));
        assert((Seen(1, 0, times) == std::vector<int>{0}));
        assert((Seen(-1, 3, times) == std::vector<int>{0, 1, 2, 3}));
        assert((Seen(3, 1, times) == std::vector<int>{2, 1}));
        assert((Seen(3, 3, times) == std::vector<int>{3}));
    }

    // Outside the blend, and for a zone without a value, the game's answer passes through.
    Param<int> param(5);
    int from = 3, out = 77;
    bool corrected = true;
    assert(!R::Blend<int>(Game<int>, param.object, 8, &from, &out, 0.5f, &corrected) && out == 77 && !corrected);
    assert(R::Blend<int>(Game<int>, param.object, 9, &from, &out, 0.0f, &corrected) && out == 3);
    assert(R::Blend<int>(Game<int>, param.object, 9, &from, &out, 1.0f, &corrected) && out == 5);
    std::printf("zone blend: %d frames corrected\n", g_wrong);
    return 0;
}
