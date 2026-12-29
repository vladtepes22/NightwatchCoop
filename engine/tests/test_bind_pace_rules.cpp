// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of when an arena block may change its backing (buffer_cache/bind_pace_rules.h):
// the rule itself, then a random schedule against a model of the GPU that knows what each submission reads.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
#include "gpu/shadps4/video_core/buffer_cache/bind_pace_rules.h"

using namespace VideoCore::BindPace;

static void Rule() {
    const Gpu gpu{.recording = 10, .done = 7};
    // Never used, or its last user is done: at once, and the wait is met.
    assert(Decide(gpu, 0, 0, false) == Move::Free);
    assert(Decide(gpu, 7, 5, false) == Move::Free);
    assert(WaitTick(gpu, Move::Free, 7) == 7);
    // Its last user still runs: only with a shared wait, which covers everything sent.
    assert(Decide(gpu, 8, 0, false) == Move::Later);
    assert(Decide(gpu, 8, 0, true) == Move::Drain);
    assert(WaitTick(gpu, Move::Drain, 8) == 9);
    // Used by the submission being recorded: the bind goes ahead of it, so only the older ones count.
    assert(Decide(gpu, 10, 0, false) == Move::Later);
    assert(Decide(gpu, 10, 0, true) == Move::Drain);
    // Copied into by the submission being recorded: never.
    assert(Decide(gpu, 10, 10, true) == Move::Later);
    assert(Decide(gpu, 3, 10, false) == Move::Later);
    // An idle GPU: everything sent is done.
    assert(Decide({10, 9}, 9, 9, false) == Move::Free);
    // The neighbours count, and shaders reading through the page table count for every block.
    // and each use may have gone out one submission after it was noted.
    assert(LastUse(0, 0, 0) == 0);
    assert(LastUse(3, 0, 0) == 4 && LastUse(3, 8, 0) == 9 && LastUse(3, 8, 9) == 10);

    // The bind queue only with everything done; without one the graphics queue.
    assert(OnBindQueue(true, 7, 0, 7) && OnBindQueue(true, 0, 7, 7) && OnBindQueue(true, 0, 0, 0));
    assert(!OnBindQueue(true, 8, 0, 7) && !OnBindQueue(true, 0, 8, 7) && !OnBindQueue(false, 0, 0, 7));

    Window window{.window_ms = 100};
    assert(window.Open(0));
    window.Drained(5);
    assert(!window.Open(5) && !window.Open(104) && window.Open(105));
}

// Submissions finish in order, some time after they are sent. Every bind must find the readers of the old
// backing covered by its wait, and must not wait for the submission that waits for it.
static void Schedule(std::uint32_t seed) {
    constexpr int Groups = 12;
    std::mt19937 rng{seed};
    const auto chance = [&](int percent) { return int(rng() % 100) < percent; };
    std::uint64_t recording = 1, done = 0, now = 0, page_table = 0;
    std::vector<std::uint64_t> use(Groups), upload(Groups), reader(Groups);
    std::vector<bool> queued(Groups);
    Window window{.window_ms = 100};
    std::uint64_t free_moves = 0, drains = 0, last_drain = 0;
    for (int step = 0; step < 20000; ++step) {
        now += rng() % 3;
        for (int g = 0; g < Groups; ++g) {
            // Groups 0-3 are used all the time, the others now and then.
            if (chance(g < 4 ? 80 : 1)) {
                // Sometimes noted just before a submission went out, and read by the next one.
                use[g] = std::max(use[g], chance(10) ? recording - 1 : recording);
                reader[g] = recording;
                if (g + 1 < Groups && chance(20)) {
                    reader[g + 1] = recording; // reads on past its range
                }
                if (chance(10)) {
                    upload[g] = recording;
                }
            }
            if (chance(3)) {
                queued[g] = true;
            }
        }
        if (chance(1)) {
            page_table = recording;
            for (auto& tick : reader) {
                tick = recording;
            }
        }
        const Gpu gpu{recording, done};
        const bool open = window.Open(now);
        bool drained = false;
        for (int g = 0; g < Groups; ++g) {
            if (!queued[g]) {
                continue;
            }
            const std::uint64_t last = LastUse(use[g], g ? use[g - 1] : 0, page_table);
            const Move move = Decide(gpu, last, upload[g], open);
            if (move == Move::Later) {
                continue;
            }
            const std::uint64_t wait = WaitTick(gpu, move, last);
            assert(wait < recording);
            assert(move == Move::Drain || use[g] < recording);
            assert(upload[g] < recording);
            assert(reader[g] == recording || reader[g] <= wait);
            if (move == Move::Free) {
                assert(wait <= done && reader[g] <= done);
                ++free_moves;
            } else {
                drained = true;
            }
            queued[g] = false;
        }
        if (drained) {
            assert(drains == 0 || now - last_drain >= 100);
            last_drain = now;
            window.Drained(now);
            ++drains;
        }
        if (chance(60)) {
            ++recording;
        }
        while (done + 1 < recording && (recording - done > 4 || chance(30))) {
            ++done;
        }
    }
    assert(free_moves > 0 && drains > 0);
}

int main() {
    Rule();
    for (std::uint32_t seed = 0; seed < 50; ++seed) {
        Schedule(seed);
    }
    std::puts("bind-pace-rules-test: ok");
    return 0;
}
