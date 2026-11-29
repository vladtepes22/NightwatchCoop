// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of the texture collector's rules (texture_cache/gc_policy.h).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "gpu/shadps4/video_core/texture_cache/gc_policy.h"

using namespace VideoCore::GcPolicy;

int main() {
    // The player's 8 GB card with 5835 MiB of budget: 0.7.2 started at 4668 (80 %) and freed
    // textures used a moment ago from 5251 (88 %). Now the hard mark is 5% (at most 384 MiB) under
    // the budget and the gradual band 10 % (at most 768 MiB) under that.
    {
        const Marks m = MarksFor(5835 * MiB);
        assert(m.budget == 5835 * MiB);
        assert(m.hard == 5835 * MiB - 5835 * MiB / 20);
        assert(m.soft == m.hard - 5835 * MiB / 10);
        assert(m.soft > 4668 * MiB && m.hard > 5251 * MiB);
        assert(m.trigger <= m.soft && m.soft < m.hard && m.hard < m.budget);
    }
    // A full 8 GB budget: the reserves are capped (384 + 768 MiB).
    {
        const Marks m = MarksFor(8000 * MiB);
        assert(m.hard == 8000 * MiB - 384 * MiB);
        assert(m.soft == m.hard - 768 * MiB);
    }
    // A 3 GB debug cap (BB_GC_BUDGET_MB=3000): the floors (160 + 300 MiB).
    {
        const Marks m = MarksFor(3000 * MiB);
        assert(m.hard == 3000 * MiB - 160 * MiB);
        assert(m.soft == m.hard - 300 * MiB);
    }
    // A tiny budget still orders the marks.
    {
        const Marks m = MarksFor(256 * MiB);
        assert(m.trigger <= m.soft && m.soft <= m.hard && m.hard < m.budget);
        assert(LevelFor(0, MarksFor(0)) == Level::None);
    }

    // The budget never exceeds the VRAM heaps; no driver budget: the heaps.
    assert(BudgetFor(9000 * MiB, 8192 * MiB) == 8192 * MiB);
    assert(BudgetFor(5835 * MiB, 8192 * MiB) == 5835 * MiB);
    assert(BudgetFor(0, 8192 * MiB) == 8192 * MiB);
    assert(BudgetFor(3000 * MiB, 0) == 3000 * MiB);

    // The GTX 1650 report: 4149 MiB heap, the driver's budget lower. The marks come from the
    // budget, and the game's data leaves VRAM only past the texture hard mark (textures go first
    // from the soft mark on), no new copies halfway from the hard mark to the budget.
    {
        const Marks m = MarksFor(BudgetFor(3500 * MiB, 4149 * MiB));
        assert(m.budget == 3500 * MiB && m.soft < 3200 * MiB);
        assert(GuestLevelFor(m.soft, m) == 0);
        assert(GuestLevelFor(m.hard - 1, m) == 0);
        assert(GuestLevelFor(m.hard, m) == 1);
        assert(GuestLevelFor(m.hard + (m.budget - m.hard) / 2 - 1, m) == 1);
        assert(GuestLevelFor(3771 * MiB, m) == 2);
        assert(GuestLevelFor(3771 * MiB, MarksFor(0)) == 0);
    }

    // Holes in shared blocks and images not destroyed yet count as free.
    assert(EffectiveUsage(5000 * MiB, 300 * MiB, 200 * MiB) == 4500 * MiB);
    assert(EffectiveUsage(100 * MiB, 300 * MiB, 0) == 0);

    // The game's data: the collector's usage less its own free VRAM slots, never above the
    // collector's, so it leaves VRAM only while textures are past their hard mark too.
    assert(GuestUsage(5000 * MiB, 300 * MiB, 200 * MiB, 500 * MiB) == 4000 * MiB);
    assert(GuestUsage(5000 * MiB, 300 * MiB, 200 * MiB, 9000 * MiB) == 0);
    {
        // The GTX 1650 log of 0.2.5 beta 2: budget 3391 MiB, ~3336 MiB raw, ~180 MiB of VMA block
        // slack, 624 MiB of free slots in the game's chunks. On the raw usage it stayed full for
        // good (1-3 FPS) while the collector saw 3156 MiB, under its hard mark, and freed nothing.
        const Marks m = MarksFor(3391 * MiB);
        const u64 raw = 3336 * MiB, slack = 180 * MiB, slots = 624 * MiB;
        assert(GuestLevelFor(raw, m) == 2);
        assert(LevelFor(EffectiveUsage(raw, slack, 0), m) < Level::Hard);
        assert(GuestLevelFor(GuestUsage(raw, slack, 0, slots), m) == 0);
        // Whenever the game's data is under pressure, the collector is at its hard mark or past.
        for (u64 used = 2000 * MiB; used <= 4000 * MiB; used += 16 * MiB) {
            for (u64 free_slots = 0; free_slots <= 800 * MiB; free_slots += 200 * MiB) {
                if (GuestLevelFor(GuestUsage(used, slack, 0, free_slots), m) >= 1) {
                    assert(LevelFor(EffectiveUsage(used, slack, 0), m) >= Level::Hard);
                }
            }
        }
        // That case stays at level 0 on the driver's count too: the raw usage is under the budget.
        assert(GuestLevelOnDriver(0, 0, raw, m) == 0);
        assert(GuestLevelOnDriver(0, 1, raw, m) == 1); // 3336 >= release 3306: stays tight
    }
    {
        // The GTX 1650 log of 0.2.5 beta 3: 3282 of 3151 MiB by the driver, 266 MiB of VMA block
        // slack, 190 MiB of free slots: level 0 by GuestUsage, the chunks grew, nothing left VRAM.
        const Marks m = MarksFor(3151 * MiB);
        const u64 raw = 3282 * MiB;
        const int discounted = GuestLevelFor(GuestUsage(raw, 266 * MiB, 0, 190 * MiB), m);
        assert(discounted == 0);
        assert(GuestLevelOnDriver(discounted, 0, raw, m) == 1);
        // Never lowers a level, and leaves the hard / full levels alone.
        assert(GuestLevelOnDriver(2, 0, raw, m) == 2);
        assert(GuestLevelOnDriver(2, 2, 2000 * MiB, m) == 2);
        // Hysteresis: tight until halfway between the hard mark and the budget.
        const u64 release = m.hard + (m.budget - m.hard) / 2;
        assert(GuestLevelOnDriver(0, 1, release, m) == 1);
        assert(GuestLevelOnDriver(0, 1, release - 1, m) == 0);
        assert(GuestLevelOnDriver(0, 0, m.budget - 1, m) == 0);
        assert(GuestLevelOnDriver(0, 1, raw, MarksFor(0)) == 0);
    }
    for (const u64 card : {2048 * MiB, 3072 * MiB, 4096 * MiB, 3400 * MiB, 1700 * MiB}) {
        // 2-4 GB budgets (0.2.8 beta 1 check of d7ab5889): the driver's count never makes the
        // game's data tight before the driver's own budget is reached (over it, the driver pages
        // our memory out itself), and it lets go 80-100 MiB under the budget. Tight in place
        // (the default) sends back only copies unused for 15 s.
        const Marks m = MarksFor(card);
        const u64 release = m.hard + (m.budget - m.hard) / 2;
        assert(m.budget - release >= 80 * MiB && m.budget - release <= 103 * MiB);
        for (u64 raw = card / 2; raw < card; raw += 8 * MiB) {
            assert(GuestLevelOnDriver(0, 0, raw, m) == 0);
        }
        assert(GuestLevelOnDriver(0, 0, card, m) == 1);
        assert(GuestLevelOnDriver(0, 1, release, m) == 1);
        assert(GuestLevelOnDriver(0, 1, release - 1, m) == 0);
        // The collector's marks sit under the budget: textures go before the game's data does.
        assert(m.soft < m.hard && m.hard < release && release < m.budget);
        assert(LevelFor(card, m) == Level::Over);
    }
    // The 2 GB numbers in full: hard mark 160 MiB under the budget, released 80 MiB under it.
    assert(MarksFor(2048 * MiB).hard == 1888 * MiB);
    assert(GuestLevelOnDriver(0, 1, 1968 * MiB, MarksFor(2048 * MiB)) == 1);
    assert(GuestLevelOnDriver(0, 1, 1967 * MiB, MarksFor(2048 * MiB)) == 0);

    {
        // The 8 GB laptop logs (25 Nov): driver 5438 of 4679 MiB, the discounted level fell to 1.
        const Marks m = MarksFor(4679 * MiB);
        assert(GuestLevelOverBudget(1, 1, 5438 * MiB, m) == 2);
        assert(GuestLevelOverBudget(0, 0, 5438 * MiB, m) == 2);
        // Just over the budget (a sixteenth, 292 MiB here) is still tight only.
        assert(GuestLevelOverBudget(1, 1, 4679 * MiB + 291 * MiB, m) == 1);
        assert(GuestLevelOverBudget(1, 1, 4679 * MiB + 293 * MiB, m) == 2);
        // Full holds until the driver's count is under the budget, then tight (GuestLevelOnDriver).
        assert(GuestLevelOverBudget(1, 2, 4679 * MiB, m) == 2);
        assert(GuestLevelOverBudget(1, 2, 4679 * MiB - 1, m) == 1);
        // Under the budget, or without one, nothing changes; a higher level is never lowered.
        assert(GuestLevelOverBudget(0, 0, 4000 * MiB, m) == 0);
        assert(GuestLevelOverBudget(1, 1, 9000 * MiB, MarksFor(0)) == 1);
        assert(GuestLevelOverBudget(2, 0, 100 * MiB, m) == 2);
    }

    // Levels.
    {
        const Marks m = MarksFor(5835 * MiB);
        assert(LevelFor(m.trigger - 1, m) == Level::None);
        assert(LevelFor(m.trigger, m) == Level::Idle);
        assert(LevelFor(m.soft, m) == Level::Soft);
        assert(LevelFor(m.hard - 1, m) == Level::Soft);
        assert(LevelFor(m.hard, m) == Level::Hard);
        assert(LevelFor(m.budget, m) == Level::Over);
        // The player's reports: 4628 MiB in use (0.7.2: past the pressure mark) is no pressure now.
        assert(LevelFor(4628 * MiB, m) == Level::Idle);
    }

    // Rules: the higher the level, the younger the images that may go and the bigger the quota;
    // images of the last 8 frames never; write-backs (a GPU wait) only past the budget.
    {
        const Rule idle = RuleFor(Level::Idle), soft = RuleFor(Level::Soft),
                   hard = RuleFor(Level::Hard), over = RuleFor(Level::Over);
        assert(idle.idle_seconds == 20 && soft.idle_seconds == 5 && hard.idle_seconds == 2);
        assert(over.idle_seconds == 0 && over.protect_frames >= 8);
        assert(idle.protect_frames > soft.protect_frames && soft.protect_frames > hard.protect_frames);
        assert(hard.protect_frames > over.protect_frames);
        assert(idle.images_per_frame < soft.images_per_frame &&
               soft.images_per_frame < hard.images_per_frame &&
               hard.images_per_frame < over.images_per_frame);
        assert(!idle.write_back && !soft.write_back && !hard.write_back && over.write_back);
        assert(!hard.drop_old_tiled && over.drop_old_tiled);
        assert(over.images_per_frame <= 128);
        assert(RuleFor(Level::None).images_per_frame == 0);
        assert(RuleFor(Level::Soft, 20, 3).idle_seconds == 3);
        assert(RuleFor(Level::Hard, 20, 1).idle_seconds == 1);
    }

    // The background rule (under the trigger mark, where nothing went before): images unused for
    // 120 s, a quarter of the idle level's quota, the most protected frames, never a write-back.
    {
        const Marks m = MarksFor(7131 * MiB); // the 8 GB laptop run: peak 5.1 GB, level None all along
        assert(LevelFor(m.trigger - 1, m) == Level::None);
        const Rule idle = RuleFor(Level::Idle);
        const Rule bg = RuleAt(LevelFor(m.trigger - 1, m));
        assert(BackgroundIdleSeconds == 120 && bg.idle_seconds == 120);
        assert(bg.idle_seconds > idle.idle_seconds && bg.protect_frames >= idle.protect_frames);
        assert(bg.images_per_frame == 2 && bg.images_per_frame < idle.images_per_frame);
        assert(bg.bytes_per_frame == 16 * MiB && bg.bytes_per_frame < idle.bytes_per_frame);
        assert(!bg.write_back && !bg.drop_old_tiled);
        // BB_GC_BACKGROUND_SECONDS: another age; 0: off (no quota, as before the rule).
        assert(RuleAt(Level::None, 20, 5, 300).idle_seconds == 300);
        assert(BackgroundSeconds(300) == BackgroundSecondsMax && BackgroundSeconds(45) == 45);
        assert(BackgroundSeconds(0) == 0 && BackgroundSeconds(~u64{0}) == BackgroundSecondsMax);
        const Rule off = RuleAt(Level::None, 20, 5, 0);
        assert(off.images_per_frame == 0 && off.bytes_per_frame == 0 && !off.write_back);
        FrameQuota q;
        q.Begin(1, 100);
        assert(!q.Left(off));
        // Within the quota: two images a frame, or one past 16 MiB.
        u32 taken = 0;
        while (q.Left(bg)) {
            q.Take(1 * MiB);
            ++taken;
        }
        assert(taken == 2);
        q.Begin(2, 200);
        q.Take(40 * MiB);
        assert(!q.Left(bg));
        // The pressured levels are what they were: RuleAt is RuleFor from the trigger mark on,
        // whatever the background seconds, and RuleFor(None) still frees nothing.
        for (const Level level : {Level::Idle, Level::Soft, Level::Hard, Level::Over}) {
            for (const u32 background : {0u, 120u, 255u}) {
                const Rule a = RuleAt(level, 20, 5, background), b = RuleFor(level, 20, 5);
                assert(a.idle_seconds == b.idle_seconds && a.protect_frames == b.protect_frames);
                assert(a.images_per_frame == b.images_per_frame);
                assert(a.bytes_per_frame == b.bytes_per_frame);
                assert(a.write_back == b.write_back && a.drop_old_tiled == b.drop_old_tiled);
            }
        }
        assert(RuleFor(Level::None).images_per_frame == 0);
        assert(RuleAt(Level::Idle, 30, 5, 120).idle_seconds == 30);
        // Only what the GPU never wrote: render / depth targets and compute outputs stay.
        assert(BackgroundMayFree(false) && !BackgroundMayFree(true));
    }

    // Ages in seconds (SecondTicks) and the tick a pass frees up to: 500 submissions a second, an
    // image last used in second 10. Not old enough before 120 s have passed, old enough from then
    // on; the protected frames can only make the pass free less.
    {
        SecondTicks<> s;
        assert(s.TickSecondsAgo(5, 120) == 0); // fewer seconds than asked: nothing that old
        const u64 start = 100000;              // the clock does not start at 0
        u64 noted = start;
        s.Note(start, 1);
        const u64 image_tick = 1 + 10 * 500 + 250; // halfway through second 10
        const u64 frames_tick = ~u64{0};           // no frame protection in the way
        // The collector at `second` (the seconds up to it noted, in order).
        const auto old_at = [&](u64 second, u32 seconds) {
            for (; noted < start + second; ++noted) {
                s.Note(noted + 1, 1 + (noted + 1 - start) * 500);
            }
            assert(noted == start + second);
            return OldEnough(image_tick,
                             BelowTick(s.TickSecondsAgo(start + second, seconds), frames_tick));
        };
        assert(!old_at(11, 120));
        assert(!old_at(30, 20));
        assert(old_at(31, 20)); // the idle level's 20 s, as before: second 11 started 20 s ago
        assert(!old_at(100, 120));
        assert(!old_at(130, 120));
        assert(old_at(131, 120)); // second 11 started 120 s ago
        assert(old_at(200, 120));
        assert(!old_at(400, 256)); // more than the ring holds: nothing
        assert(s.TickSecondsAgo(start + 400, 255) == 1 + (400 - 255) * 500);
        const u64 below = BelowTick(s.TickSecondsAgo(start + 400, 120), frames_tick);
        assert(below == 1 + 280 * 500 && OldEnough(image_tick, below));
        // Used again in second 300 (the LRU tick moves): young again.
        assert(!OldEnough(1 + 300 * 500, below));
        // Used in the rule's last frames: the frame tick is the older one and wins.
        assert(BelowTick(s.TickSecondsAgo(start + 400, 120), 4000) == 4000);
        assert(!OldEnough(image_tick, BelowTick(s.TickSecondsAgo(start + 400, 120), 4000)));
        // Nothing known yet (the game has not run that long): nothing goes.
        assert(!OldEnough(0, BelowTick(0, frames_tick)) && !OldEnough(image_tick, 0));
        // A second without a pass keeps an older tick: fewer images old, never more.
        SecondTicks<> gap;
        gap.Note(start, 7);
        gap.Note(start + 300, 9000);
        assert(gap.TickSecondsAgo(start + 300, 120) == 0);
        assert(gap.TickSecondsAgo(start + 300, 44) == 7); // slot of second start + 256
    }

    // The frame quota: shared by all submissions of a frame, new with the next frame or after 64
    // submissions without one.
    {
        const Rule soft = RuleFor(Level::Soft);
        FrameQuota q;
        q.Begin(10, 1000);
        u32 taken = 0;
        while (q.Left(soft)) {
            q.Take(1 * MiB);
            ++taken;
        }
        assert(taken == soft.images_per_frame);
        q.Begin(10, 1010); // the same frame, later submission: still used up
        assert(!q.Left(soft));
        q.Begin(11, 1020);
        assert(q.Left(soft) && q.images == 0);
        // Big images: the byte quota ends it first.
        taken = 0;
        while (q.Left(soft)) {
            q.Take(40 * MiB);
            ++taken;
        }
        assert(taken == 3);
        q.Begin(11, 1020 + 64); // no frame for 64 submissions (a loading screen)
        assert(q.Left(soft));
        q.write_backs = 1;
        q.Begin(12, 1100);
        assert(q.write_backs == 0);
    }

    // Frame ticks: the tick at the start of the frame N ago; frames without a submission take the
    // next tick seen; nothing that old yet: 0.
    {
        FrameTicks<16> f;
        assert(f.TickFramesAgo(0) == 0);
        f.Note(100, 5000);
        f.Note(100, 5007); // the same frame: its start stays
        assert(f.TickFramesAgo(0) == 5000);
        f.Note(101, 5020);
        f.Note(104, 5100); // 102, 103 without a submission
        assert(f.TickFramesAgo(0) == 5100);
        assert(f.TickFramesAgo(1) == 5100 && f.TickFramesAgo(2) == 5100);
        assert(f.TickFramesAgo(3) == 5020);
        assert(f.TickFramesAgo(4) == 5000);
        assert(f.TickFramesAgo(16) == 0);
        f.Note(200, 9000); // a long gap: the ring holds the new tick everywhere
        assert(f.TickFramesAgo(15) == 9000);
    }

    // The driver's count (DriverTight / LevelOnDriver): an 8 GB laptop card, budget 7046 MiB,
    // the driver at 7578 MiB with ~700 MiB of VMA block slack. The effective usage (6878) is
    // under the budget: by it alone the collector stays at its hard mark, the raw count at hard +
    // slack, over the budget for good. Tight, it stays at least hard until the raw count is under
    // the hard mark; the over level (write-backs) stays for the effective usage.
    {
        const Marks m = MarksFor(7046 * MiB);
        assert(m.hard == 7046 * MiB - 7046 * MiB / 20); // 6694 MiB
        const u64 start = m.hard + (m.budget - m.hard) / 2;
        const u64 effective = EffectiveUsage(7578 * MiB, 700 * MiB, 0);
        assert(LevelFor(effective, m) == Level::Hard);
        assert(DriverTight(false, 7578 * MiB, m));
        assert(DriverTight(false, start, m));
        assert(!DriverTight(false, start - 1, m)); // under the start mark: not yet
        assert(DriverTight(true, m.hard, m));      // tight stays down to the hard mark
        assert(!DriverTight(true, m.hard - 1, m));
        // Under the hard mark by the effective usage (evictions left holes), still tight.
        const Level soft = LevelFor(EffectiveUsage(7000 * MiB, 900 * MiB, 0), m);
        assert(soft == Level::Soft);
        assert(LevelOnDriver(soft, true) == Level::Hard);
        assert(LevelOnDriver(Level::None, true) == Level::Hard);
        assert(LevelOnDriver(soft, false) == Level::Soft);
        assert(LevelOnDriver(Level::Over, true) == Level::Over);
        // Its rule: images unused for 2 s and not in the last 120 frames, no write-backs.
        const Rule r = RuleFor(LevelOnDriver(Level::None, true));
        assert(r.idle_seconds == 2 && r.protect_frames == 120 && !r.write_back);
    }
    // A card with plenty of VRAM (24 GB, 22 GB budget) at 9 GB: never tight; no marks: never.
    {
        const Marks m = MarksFor(22000 * MiB);
        assert(!DriverTight(false, 9000 * MiB, m) && !DriverTight(true, 9000 * MiB, m));
        assert(!DriverTight(true, 9000 * MiB, MarksFor(0)));
    }

    std::printf("gc-policy-test: ok\n");
    return 0;
}
