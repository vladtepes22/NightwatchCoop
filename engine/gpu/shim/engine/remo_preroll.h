// SPDX-License-Identifier: GPL-2.0-or-later
// A cutscene's hidden pre-roll under the Live FPS clock (live_clock.cpp): the rules, header only for live-clock-test.
//
// Before a cut's first picture the game runs it ahead unseen: the cut starts at frame -10 (or at 0 of a cut with its own
// pre-roll frames) and, while it is before its first shown frame, 0x1cf4f85 sets the pacer's +0x273 each tick. The
// pacer then neither waits (0x2034a56) nor lets the next tick draw (+0x270), and clears the flag (0x2034f4c). At the
// game's fixed 1/30 s that is about 10 instant ticks. The Live clock measured such a tick as next to nothing and
// stepped it 1/240 s: 80 ticks, a frozen picture at the cut. A hidden tick steps the game's 1/30 s instead, as the
// game does; the cloth takes it in several steps of its usual length (ClothPasses). The finding is BB Vulkan's
// (lapothecary ed582ba6b, bbport_remo_seam.h, GPL-2.0-or-later); own code. BB_REMO_PREROLL=0: the measured time.
#pragma once

#include "live_clock_rules.h"

namespace BbEngine::LiveClock {

/// LiveClockStep for a tick whose predecessor set the pre-roll flag (`hidden`): the game's 1/30 s, with the time
/// carried between shown frames left as it was. Any other tick: LiveClockStep's.
inline float PrerollStep(LiveClockState& st, float measured, int target_fps, int max_dt_hz, float& interval, bool hidden) {
    if (!hidden) return LiveClockStep(st, measured, target_fps, max_dt_hz, interval);
    LiveClockState unused = st;
    LiveClockStep(unused, measured, target_fps, max_dt_hz, interval);
    return Frame30;
}

/// How often the cloth steps in a hidden tick, so that it settles for the tick's whole 1/30 s in steps of the length it
/// has on shown frames (`held` s): one longer step kicks it (scripts/cloth_time.py), and one step of the usual length
/// left it a quarter of the time at 120 FPS. At most 8, the 1/240 s steps of before.
inline int ClothPasses(float held) {
    if (!(held > 0.0f) || !std::isfinite(held)) return 1;
    return int(std::clamp(std::round(Frame30 / held), 1.0f, 8.0f));
}

/// Counts the runs of hidden ticks for the log: Tick once a tick (`now` in s) is true when a run has just ended.
struct PrerollRun {
    int ticks = 0;          ///< hidden ticks of the run
    double game = 0.0;      ///< the game time they stepped, s
    double real = 0.0;      ///< from the last tick before the run to the first after it, s
    bool Tick(bool hidden, float dt, double now) {
        if (hidden) {
            if (!running) ticks = 0, game = 0.0, started = last;
            running = true;
            ++ticks;
            game += double(dt);
        }
        const bool ended = running && !hidden;
        if (ended) real = now - started, running = false;
        last = now;
        return ended;
    }

private:
    bool running = false;
    double started = 0.0, last = 0.0;
};

} // namespace BbEngine::LiveClock
