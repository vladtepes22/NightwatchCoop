// SPDX-License-Identifier: GPL-3.0-or-later
// HUD bars (shim/engine/hud_bars_rules.h): the yellow part against the game's own 30 FPS sequence.
#include "hud_bars_rules.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <random>
#include <vector>

namespace H = BbEngine::HudBars;

namespace {
/// The game's update as 0x1b58510 does it, up to the drawing.
struct Bar {
    H::State s{};
    bool started = false;
    void Game(const H::Input& in, float dt) {
        if (!started) {
            s = {in.value, in.value, in.second, 0.0f, in.max, 0.0f};
            started = in.max >= 0;
            return;
        }
        if (in.max != s.max) {
            s.value = s.value < 0 ? 0 : std::min(s.value, in.max);
            s.fill = s.fill < 0 ? 0 : std::min(s.fill, in.max);
            s.max = in.max;
        }
        const std::int32_t before = s.value;
        s.value = in.value;
        if (in.value != before && s.fill >= before) s.fill = in.value;
        else if (in.value > s.fill) {
            s.fill = std::min(in.value, s.fill + std::max(1, in.max / 10));
            s.hold = 1.0f;
        }
        if (in.second >= 0) { s.yellow = in.second; return; }
        s.yellow = std::max(s.yellow, s.fill);
        if (s.hold > 0.0f) s.hold -= dt;
        if (s.hold > 0.0f) return;
        const std::int32_t step = std::max(1, in.max / 45);
        s.yellow = s.yellow - in.value > step ? s.yellow - step : in.value;
    }
    void Frame(const H::Input& in, float dt) {
        H::BeforeUpdate(s, in, started, H::Frames30(dt));
        Game(in, dt);
    }
};

bool Same(const Bar& a, const Bar& b) {
    return a.s.value == b.s.value && a.s.fill == b.s.fill && a.s.yellow == b.s.yellow && a.s.hold == b.s.hold &&
           a.s.max == b.s.max && a.started == b.started;
}

/// A full bar on the screen (the first update leaves the yellow part at the -1 it is given, the next fills it in).
Bar Shown(int value, int max) {
    Bar bar;
    bar.Frame({value, -1, max}, 1.0f / 60);
    bar.Frame({value, -1, max}, 1.0f / 60);
    return bar;
}

/// The 30 FPS yellow values after a hit from `from` to `to`.
std::vector<int> At30(int max, int from, int to) {
    Bar bar = Shown(from, max);
    std::vector<int> out{from};
    while (bar.s.yellow > to) { bar.Game({to, -1, max}, 1.0f / 30); out.push_back(bar.s.yellow); }
    return out;
}

constexpr int kBars[][3] = {{719, 719, 300}, {100, 100, 20}, {44, 44, 3}, {7, 7, 0}, {1, 1, 0}, {45, 45, 0},
                            {89, 80, 1},     {25000, 25000, 11111}, {1489, 1300, 1299}, {2000, 1999, 1000}};
}

int main() {
    // The game's own code at 30: a random life of a bar, rally values, new maximums and new owners included, is the
    // same to the point with the rules in front.
    std::mt19937 rng{30};
    for (int run = 0; run < 200; ++run) {
        Bar game, ours;
        H::Input in{500, -1, 500};
        for (int i = 0; i < 500; ++i) {
            const auto r = rng() % 100;
            if (r < 8) in.value = int(rng() % unsigned(in.max + 1));
            else if (r < 10) { in.max = 1 + int(rng() % 3000); in.value = std::min(in.value, in.max); }
            else if (r < 13) in.second = in.second < 0 ? in.value + int(rng() % 50) : -1;
            else if (r < 14) game = ours = {};
            game.Game(in, 1.0f / 30);
            ours.Frame(in, 1.0f / 30);
            assert(Same(game, ours));
            assert(ours.s.fill == in.value && ours.s.hold == 0.0f); // the rising fill and its hold never run
        }
    }

    // Whole multiples of 30: on every 1/30 s the same number as at 30.
    for (const auto& [max, from, to] : kBars) {
        const auto want = At30(max, from, to);
        for (int fps : {60, 90, 120, 240}) {
            Bar bar = Shown(from, max);
            for (std::size_t i = 1; i < want.size() + 3; ++i) {
                for (int k = 0; k < fps / 30; ++k) bar.Frame({to, -1, max}, 1.0f / fps);
                assert(bar.s.yellow == want[std::min(i, want.size() - 1)]);
                assert(bar.s.fill == to);
            }
            assert(bar.s.carry == 0.0f);
        }
        // Other rates and uneven frames: never more than a point off the straight line through the 30 FPS values,
        // never back up, and the end on the same 1/30 s, give or take a frame.
        for (int fps : {0, 37, 75, 144, 165, 239}) {
            Bar bar = Shown(from, max);
            const double step = std::max(1, max / 45);
            double t = 0;
            float dt = 0;
            for (int last = from; bar.s.yellow > to; last = bar.s.yellow) {
                dt = fps ? 1.0f / float(fps) : 1.0f / float(30 + rng() % 210);
                bar.Frame({to, -1, max}, dt);
                t += dt;
                assert(bar.s.yellow <= last);
                assert(std::abs(bar.s.yellow - std::max(double(to), from - step * 30 * t)) <= 1.01);
            }
            const double end = (from - to) / (step * 30); // the time the line reaches the value
            assert(t >= end - 1e-3 && t <= end + 1.0 / 30 + 1e-3);
        }
    }

    // A slow frame (max_dt_hz below 30) takes its share too.
    {
        Bar bar = Shown(450, 450);
        bar.Frame({0, -1, 450}, 0.05f);
        assert(bar.s.yellow == 435);
        bar.Frame({0, -1, 450}, 0.1f);
        assert(bar.s.yellow == 405);
    }
    // Bars do not share fractions, and one that is given its yellow part, refilled or new starts without any.
    {
        Bar a = Shown(50, 50), b = Shown(50, 50);
        for (int i = 0; i < 3; ++i) a.Frame({10, -1, 50}, 1.0f / 120);
        assert(a.s.yellow == 50 && a.s.carry > 0.7f && b.s.carry == 0.0f);
        b.Frame({10, -1, 50}, 1.0f / 120);
        assert(b.s.yellow == 50);
        a.Frame({10, -1, 50}, 1.0f / 120);
        assert(a.s.yellow == 49);
        a.Frame({10, -1, 50}, 1.0f / 120);
        assert(a.s.carry > 0.0f);
        Bar given = a, healed = a, reused = a;
        given.Frame({10, 30, 50}, 1.0f / 120);
        assert(given.s.yellow == 30 && given.s.carry == 0.0f);
        healed.Frame({50, -1, 50}, 1.0f / 120);
        assert(healed.s.yellow == 50 && healed.s.fill == 50 && healed.s.carry == 0.0f);
        reused.started = false;
        reused.Frame({20, -1, 20}, 1.0f / 120);
        assert(reused.s.carry == 0.0f);
    }
    // A time or fraction that cannot be right: the game's own step.
    assert(H::Frames30(0.0f) == 1.0 && H::Frames30(-1.0f) == 1.0);
    assert(H::Frames30(std::numeric_limits<float>::quiet_NaN()) == 1.0 && H::Frames30(10.0f) == 4.0);
    {
        Bar bar = Shown(90, 90);
        bar.s.carry = std::numeric_limits<float>::quiet_NaN();
        bar.Frame({0, -1, 90}, 1.0f / 30);
        assert(bar.s.yellow == 88);
    }
    return 0;
}
