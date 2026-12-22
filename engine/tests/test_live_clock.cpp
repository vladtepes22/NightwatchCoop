// SPDX-License-Identifier: GPL-2.0-or-later
// Live FPS clock rules (gpu/shim/engine/live_clock_rules.h); cases from visy's tests/test_frame_rate.cpp
// (0.7.8). ninja -C out/gpu live-clock-test
#include "live_clock_rules.h"
#include "remo_preroll.h"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace BbEngine::LiveClock;

static bool Near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

int main() {
    // Whole 1/30 s steps (bbport_hifps): 30 a game second at 30, 60, 120 and 144 FPS; every frame at 30.
    for (const int fps : {30, 60, 120, 144}) {
        float banked = 0.0f, exact = 0.0f;
        int steps = 0, whole = 0;
        for (int i = 0; i < fps * 10; ++i) {
            steps += Step30Gate(banked, 1.0f / float(fps));
            whole += Step30Gate(exact, 1.0f / float(fps), 0.98f);
        }
        assert(steps >= 299 && steps <= 301 && whole >= 299 && whole <= 301);
        if (fps == 30) assert(steps == 300);
    }
    // The steep-ground slide: the game's values at 30; above it a game second gains and keeps as much as at 30.
    assert(SlopeGain(1.0f, Frame30, true, true) == 1.0f && Near(SlopeDecay(0.65f, Frame30), 0.65f));
    for (const int fps : {30, 45, 60, 90, 120, 144}) {
        const float dt = 1.0f / float(fps);
        float exact = 0.0f;
        double ticked = 0, spread = 0, kept = 1;
        for (int i = 0; i < fps * 10; ++i) {
            ticked += SlopeGain(1.0f, dt, Step30Gate(exact, dt, 0.98f), true);
            spread += SlopeGain(1.0f, dt, false, false);
            kept *= SlopeDecay(0.65f, dt);
        }
        assert(ticked >= 299 && ticked <= 301 && std::fabs(spread - 300.0) < 0.05);
        assert(std::fabs(std::log(kept) / std::log(0.65) - 300.0) < 0.05);
        // Ticked: at most the game's 1.0 on any frame, never more than one a frame.
        assert(SlopeGain(1.0f, dt, false, true) == 0.0f);
    }
    // A cutscene's hidden pre-roll (remo_preroll.h): 10 frames of it (-10 to 0) take 10 instant ticks at the game's
    // 1/30 s at any target, 80 by the measured time (1/240 s at least); a shown frame steps as without it.
    for (const int fps : {0, 30, 60, 120, 144}) {
        for (const bool on : {true, false}) {
            LiveClockState a;
            float frame = -10.0f, interval = 0.0f;
            int ticks = 0;
            for (; frame < -1e-3f; ++ticks) frame += 30.0f * PrerollStep(a, 0.001f, fps, 30, interval, on);
            assert(on ? ticks == 10 : ticks == 80);
            assert(Near(interval, fps ? 1.0f / float(fps) : 1.0f / 240, 1e-6f));
        }
        LiveClockState a, b;
        float ia = 0.0f, ib = 0.0f;
        const float t = fps ? 1.0f / float(fps) : 1.0f / 240;
        for (int i = 0; i < 100; ++i) { // the carry between shown frames is not touched by a pre-roll between them
            const float m = t * (1.0f + 0.01f * std::sin(float(i)));
            assert(PrerollStep(a, m, fps, 30, ia, false) == LiveClockStep(b, m, fps, 30, ib) && ia == ib);
            if (i % 10 == 0) assert(PrerollStep(a, 0.001f, fps, 30, ia, true) == Frame30);
        }
    }
    // The cloth's steps in a hidden tick add up to its 1/30 s: at 30 one, at 120 four, never more than eight.
    assert(ClothPasses(Frame30) == 1 && ClothPasses(1.0f / 60) == 2 && ClothPasses(1.0f / 120) == 4);
    assert(ClothPasses(1.0f / 240) == 8 && ClothPasses(0.0001f) == 8 && ClothPasses(0.5f) == 1);
    assert(ClothPasses(0.0f) == 1 && ClothPasses(NAN) == 1);
    {
        PrerollRun run;
        assert(!run.Tick(false, Frame30, 1.0));
        for (int i = 1; i <= 10; ++i) assert(!run.Tick(true, Frame30, 1.0 + 0.001 * i));
        assert(run.Tick(false, 0.008f, 1.012) && run.ticks == 10);
        assert(std::fabs(run.game - 10.0 / 30) < 1e-4 && std::fabs(run.real - 0.012) < 1e-9);
        assert(!run.Tick(false, 0.008f, 1.02) && !run.Tick(true, Frame30, 1.03) && run.Tick(false, 0.008f, 1.04));
        assert(run.ticks == 1);
    }
    assert(!LiveWanted("uncap", nullptr, false));
    assert(LiveWanted("uncap", nullptr, true));
    assert(LiveWanted("60", nullptr, true));
    assert(LiveWanted(nullptr, nullptr, true));
    assert(!LiveWanted("30", nullptr, true));  // the game's own rate
    assert(!LiveWanted("uncap", "0", true));   // FPS patch off
    assert(TargetRate("60", "60") == 60 && TargetRate("uncap", "144") == 144 && TargetRate("uncap", "0") == MaxRate);
    assert(LiveTargetFromRate(60) == 60 && LiveTargetFromRate(144) == 144);
    assert(LiveTargetFromRate(MaxRate) == 0 && LiveTargetFromRate(240) == 0 && LiveTargetFromRate(10) == 30);

    LiveClockState st;
    float interval = 0;
    const float t60 = 1.0f / 60;
    assert(Near(LiveClockStep(st, t60 * 1.01f, 60, 30, interval), t60, 1e-6f) && Near(interval, t60, 1e-6f));
    // A long frame is stepped as it is (up to 1/30 s), no lag: time is conserved.
    { LiveClockState a; assert(Near(LiveClockStep(a, 0.025f, 60, 30, interval), 0.025f, 1e-6f)); }
    { LiveClockState a; assert(Near(LiveClockStep(a, 0.5f, 60, 30, interval), Frame30, 1e-6f)); }
    { LiveClockState a; assert(Near(LiveClockStep(a, 0.005f, 60, 30, interval), 0.005f, 1e-6f)); }
    // Over a run of jittery frames the stepped time equals the real time (below the clamps).
    {
        LiveClockState sj;
        double real = 0, game = 0;
        for (int i = 0; i < 20000; ++i) {
            const float m = t60 * (1.0f + 0.4f * std::sin(float(i) * 0.7f)) * (1.0f + 0.01f * std::sin(float(i)));
            real += double(m);
            game += double(LiveClockStep(sj, m, 60, 30, interval));
        }
        assert(std::fabs(game / real - 1.0) < 0.002);
        LiveClockState sk; // a PC that holds 58 FPS: game time stays 1.0
        double r2 = 0, g2 = 0;
        for (int i = 0; i < 20000; ++i) {
            r2 += double(1.0f / 58);
            g2 += double(LiveClockStep(sk, 1.0f / 58, 60, 30, interval));
        }
        assert(std::fabs(g2 / r2 - 1.0) < 0.002);
    }
    // Invalid measurements count as the target; uncapped paces at the 240 FPS ceiling.
    { LiveClockState a; assert(Near(LiveClockStep(a, NAN, 120, 30, interval), 1.0f / 120, 1e-6f)); }
    {
        LiveClockState a;
        assert(Near(LiveClockStep(a, 0.0f, 0, 30, interval), 1.0f / 240, 1e-6f) && Near(interval, 1.0f / 240, 1e-6f));
    }
    { LiveClockState a; assert(Near(LiveClockStep(a, 0.2f, 30, 240, interval), Frame30, 1e-6f)); }
    // Switching the target resets the carry.
    {
        LiveClockState a;
        LiveClockStep(a, t60 * 1.01f, 60, 30, interval);
        assert(Near(LiveClockStep(a, 1.0f / 120, 120, 30, interval), 1.0f / 120, 1e-6f));
    }
    // Cloth: the game's stiffness up to 60 steps a second (its two a frame at 30 FPS), 60 dt above; bad input keeps
    // the game's.
    assert(ClothScale(Frame30) == 1.0f && ClothScale(0.05f) == 1.0f && Near(ClothScale(1.0f / 60), 1.0f, 1e-6f));
    assert(Near(ClothScale(1.0f / 120), 0.5f, 1e-5f) && Near(ClothScale(1.0f / 240), 0.25f, 1e-5f));
    assert(ClothScale(NAN) == 1.0f && ClothScale(0.0f) == 1.0f);
    // The cloth's own steady step, once set; a stutter (1/30 s) does not give the full stiffness then.
    assert(ClothStep(1.0f / 120, Frame30) == 1.0f / 120 && ClothStep(0.0f, 1.0f / 60) == 1.0f / 60);
    assert(ClothStep(NAN, 1.0f / 60) == 1.0f / 60);
    // The hitbox velocity (Lantern a4b92fcc6): movement x PerSecond is the same speed a second at every rate.
    for (const int fps : {30, 60, 90, 120, 144, 240}) {
        const float dt = 1.0f / float(fps);
        assert(Near(dt * PerSecond(dt), 1.0f, 1e-5f));
    }
    assert(PerSecond(Frame30) == 30.0f && PerSecond(0.05f) == 30.0f && PerSecond(0.0f) == 30.0f);
    assert(PerSecond(NAN) == 30.0f && PerSecond(-1.0f) == 30.0f && PerSecond(1e-6f) == 1000.0f);
    // The character preview's turn (bbhost f659d6b1d): a second of held stick turns as far as 30 of the game's steps.
    for (const float step : {0.04f, 0.03f}) {
        for (const int fps : {30, 60, 90, 120, 144, 240})
            assert(Near(PreviewTurn(step, 1.0f / float(fps)) * float(fps), step * 30.0f, 1e-4f));
        assert(PreviewTurn(step, Frame30) == step && PreviewTurn(step, 0.05f) == step);
        assert(PreviewTurn(step, 0.0f) == step && PreviewTurn(step, -1.0f) == step && PreviewTurn(step, NAN) == step);
    }
    // The effects' step in whole 1/60 s, the rest carried (visy 0.8.3 #39, bbhost 6f735f4; his test_frame_rate.cpp).
    {
        auto pattern = [](float dt, int frames, float* out) {
            double carry = 0;
            for (int i = 0; i < frames; ++i) out[i] = SfxStep(carry, dt);
        };
        float s[12];
        pattern(1.0f / 60.0f, 12, s); // 60 FPS: 1/60 every frame, for good
        for (float v : s) assert(Near(v, 1.0f / 60.0f));
        double carry = 0;
        for (int i = 0; i < 1000000; ++i) assert(Near(SfxStep(carry, 1.0f / 60.0f), 1.0f / 60.0f));
        pattern(1.0f / 90.0f, 3, s); // 90: 0, 1/60, 1/60
        assert(Near(s[0], 0) && Near(s[1], 1.0f / 60.0f) && Near(s[2], 1.0f / 60.0f));
        pattern(1.0f / 120.0f, 4, s); // 120: 0, 1/60, 0, 1/60
        assert(Near(s[0], 0) && Near(s[1], 1.0f / 60.0f) && Near(s[2], 0) && Near(s[3], 1.0f / 60.0f));
        pattern(Frame30, 2, s); // 30: two sixtieths
        assert(Near(s[0], Frame30) && Near(s[1], Frame30));
        carry = 0;
        assert(Near(SfxStep(carry, 1.0f), Frame30)); // a long frame: at most 1/30, as the game's step
        assert(Near(SfxStep(carry, NAN), Frame30));
        // Time kept over a varying frame rate: the sum of the steps is the sum of the frames.
        carry = 0;
        double sum = 0, real = 0;
        for (int i = 0; i < 10000; ++i) {
            const float dt = 1.0f / float(70 + (i * 37) % 200);
            real += dt;
            sum += SfxStep(carry, dt);
        }
        assert(std::fabs(sum - real) < 1.0 / 60.0 + 1e-3);
    }
    std::puts("live-clock-test: OK");
    return 0;
}
