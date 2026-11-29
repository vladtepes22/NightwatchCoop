// SPDX-License-Identifier: GPL-3.0-or-later
// The play time above 30 FPS (gpu/shim/engine/play_time_rules.h): the milliseconds added over simulated minutes
// against the real time, and when the game's own count stays.
#include "gpu/shim/engine/play_time_rules.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <limits>

namespace P = BbEngine::PlayTime;

namespace {
int g_failed = 0;

void Check(bool ok, const char* what, double got = 0.0) {
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s (%.6f)\n", what, got);
}

/// The game's own count for a step: (int)(seconds * 1000) in single precision.
std::uint32_t GameMs(float seconds) {
    return std::uint32_t(std::int64_t(seconds * 1000.0f));
}

struct Run {
    double real_ms = 0.0;      // the steps' own sum
    std::uint64_t ours = 0;    // FrameMs
    std::uint64_t games = 0;   // the game's truncation
};

Run Steady(double fps, double minutes) {
    Run run;
    P::Carry carry;
    const float step = float(1.0 / fps);
    const auto frames = std::uint64_t(minutes * 60.0 * fps);
    for (std::uint64_t i = 0; i < frames; ++i) {
        run.real_ms += double(step) * 1000.0;
        run.ours += P::FrameMs(carry, step, GameMs(step));
        run.games += GameMs(step);
        Check(carry.part >= 0.0 && carry.part < 1.0, "the carry stays below a millisecond", carry.part);
    }
    return run;
}
}

int main() {
    // Steady rates over ten minutes: never ahead of the real time, never a whole millisecond behind it.
    for (const double fps : {60.0, 90.0, 120.0, 144.0, 239.0}) {
        const Run run = Steady(fps, 10.0);
        const double behind = run.real_ms - double(run.ours);
        Check(behind >= 0.0 && behind < 1.0, "the count is within a millisecond of the steps' sum", behind);
        Check(std::fabs(double(run.ours) - 600000.0) < 1.0 + 600000.0 / fps / 1000.0 + 1.0,
              "ten minutes of frames count ten minutes", double(run.ours));
    }
    // What the game's own count loses (the reason for all this): 4% at 60 and 120, 14% at 144.
    Check(Steady(60.0, 10.0).games == 576000, "the game's count at 60 is 16 ms a frame");
    Check(Steady(120.0, 10.0).games == 576000, "the game's count at 120 is 8 ms a frame");
    Check(Steady(144.0, 10.0).games == 518400, "the game's count at 144 is 6 ms a frame");
    Check(Steady(60.0, 10.0).ours > 599998, "ours at 60 keeps them", double(Steady(60.0, 10.0).ours));

    // A frame's count is the game's or one more, never less than a millisecond off the step.
    {
        P::Carry carry;
        const float step = 1.0f / 60.0f;
        std::uint32_t ones = 0;
        for (int i = 0; i < 3; ++i) ones += P::FrameMs(carry, step, 16) - 16;
        Check(ones == 2, "three 60 FPS frames add 16, 17, 17 ms (50 in all)", ones);
    }
    // Uneven frames: every part is kept.
    {
        P::Carry carry;
        double real = 0.0;
        std::uint64_t ours = 0;
        std::uint32_t seed = 12345;
        for (int i = 0; i < 200000; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const float step = 1.0f / 240.0f + float(seed >> 8) / float(1u << 24) * (1.0f / 30.0f - 1.0f / 240.0f);
            real += double(step) * 1000.0;
            ours += P::FrameMs(carry, step, GameMs(step));
        }
        Check(real - double(ours) >= 0.0 && real - double(ours) < 1.0, "uneven frames keep every part", real - double(ours));
    }
    // No frame time: the game's count as it is, the carry untouched.
    {
        P::Carry carry{0.25};
        Check(P::FrameMs(carry, 0.0f, 7) == 7, "a zero step keeps the game's count");
        Check(P::FrameMs(carry, -0.016f, 7) == 7, "a negative step keeps the game's count");
        Check(P::FrameMs(carry, std::numeric_limits<float>::quiet_NaN(), 7) == 7, "not a number keeps the game's count");
        Check(P::FrameMs(carry, std::numeric_limits<float>::infinity(), 7) == 7, "an endless step keeps the game's count");
        Check(P::FrameMs(carry, 0.6f, 600) == 600, "a step no frame takes keeps the game's count");
        Check(carry.part == 0.25, "and the carry", carry.part);
        P::Carry broken{std::numeric_limits<double>::quiet_NaN()};
        Check(P::FrameMs(broken, 0.0105f, 10) == 10 && broken.part > 0.49 && broken.part < 0.51, "a broken carry starts again");
        P::Carry large{5.0};
        Check(P::FrameMs(large, 0.0105f, 10) == 10, "a carry of a millisecond or more starts again");
    }
    // 30 FPS is the game's own: its count stays (33 of 33.33 ms, as on the console).
    Check(!P::Follows(false, 60, "30"), "the 30 FPS preset keeps the game's count");
    Check(P::Follows(false, 60, "60") && P::Follows(false, 60, "90") && P::Follows(false, 60, "120") &&
              P::Follows(false, 60, "144") && P::Follows(false, 60, "uncap"),
          "every preset above 30 carries");
    Check(!P::Follows(false, 60, nullptr) && !P::Follows(false, 60, ""), "no preset: the game's count");
    Check(!P::Follows(true, 30, "60"), "the Live clock at a target of 30 keeps the game's count");
    Check(P::Follows(true, 60, "30") && P::Follows(true, 0, "30") && P::Follows(true, 144, nullptr),
          "the Live clock above 30 (0: uncapped) carries whatever the preset");

    if (g_failed) {
        std::printf("%d play time checks failed\n", g_failed);
        return 1;
    }
    std::printf("play time: ok\n");
    return 0;
}
