// visy 0.8.1 loading speed-up rules (gpu/shim/bbport_load_policy.h; his tests/test_fast_loading.cpp without the
// unpaced loading screen, which we do not take). ninja -C out/gpu load-policy-test
#include "bbport_load_policy.h"

#include <cassert>
#include <cstdio>

int main() {
    using namespace bbport::loadpolicy;
    // Load threads: min(4, max(3, CPUs - 2)), never below the game's 3, 0 when switched off.
    assert(DefaultWorkers(16, true) == 4 && DefaultWorkers(8, true) == 4 && DefaultWorkers(6, true) == 4);
    assert(DefaultWorkers(5, true) == 3 && DefaultWorkers(4, true) == 3 && DefaultWorkers(2, true) == 3);
    assert(DefaultWorkers(1, true) == 3 && DefaultWorkers(0, true) == 3);
    assert(DefaultWorkers(16, false) == 0);
    assert(ParseWorkers(nullptr, 4) == 4 && ParseWorkers("", 4) == 4);
    assert(ParseWorkers("0", 4) == 0 && ParseWorkers("off", 4) == 0 && ParseWorkers("false", 4) == 0);
    assert(ParseWorkers("6", 4) == 6 && ParseWorkers("99", 4) == 8 && ParseWorkers("-2", 4) == 0);

    // Fades twice as fast: the extra countdown after the game's own step, never to 0, never from a jump.
    assert(FadeExtra(0.5f, 0.4f, 2.0f, 0.25f) > 0.099f && FadeExtra(0.5f, 0.4f, 2.0f, 0.25f) < 0.101f);
    assert(FadeExtra(0.5f, 0.5f, 2.0f, 0.25f) == 0.0f);      // not moving
    assert(FadeExtra(0.0f, 0.5f, 2.0f, 0.25f) == 0.0f);      // a new fade started (prev 0)
    assert(FadeExtra(0.2f, 0.5f, 2.0f, 0.25f) == 0.0f);      // counting up
    assert(FadeExtra(0.9f, 0.3f, 2.0f, 0.25f) == 0.0f);      // a jump, not the game's step
    assert(FadeExtra(0.05f, 0.04f, 2.0f, 0.25f) <= 0.04f * 0.9f + 1e-6f && FadeExtra(0.05f, 0.04f, 2.0f, 0.25f) > 0.0f);
    assert(FadeExtra(0.5f, 0.4f, 1.0f, 0.25f) == 0.0f);      // factor 1 = off
    assert(FadeExtra(0.5f, 0.4f, 3.0f, 0.25f) > 0.19f);      // other factors work the same way
    // visy 0.8.3 (his test_fast_loading.cpp): the loading screen watchdog's schedule: 40 s, then +120 s, then +240 s
    // more; nothing after the third.
    namespace lp = bbport::loadpolicy;
    assert(lp::WatchDumpAt(40.0, 1) == 40.0 && lp::WatchDumpAt(40.0, 2) == 160.0 && lp::WatchDumpAt(40.0, 3) == 400.0);
    assert(lp::WatchDumpAt(40.0, 0) == 0.0 && lp::WatchDumpAt(40.0, 4) == 0.0);
    assert(lp::ParseWatchLimit(nullptr) == 40.0 && lp::ParseWatchLimit("") == 40.0 && lp::ParseWatchLimit("12") == 12.0);
    assert(lp::ParseWatchLimit("0") == 40.0 && lp::ParseWatchLimit("x") == 40.0 && lp::ParseWatchLimit("99999") == 40.0);
    // a loading screen that stands still: files read, a step, a shader or a cutscene are progress; a damaged file opened
    // again and again (a few bytes each time) is not
    {
        lp::StandStill s;
        s.Begin(100.0);
        assert(s.Look(100.0, 5'000'000, 7, 900, false) == 0.0);
        for (int i = 1; i <= 400; ++i) assert(s.Look(100.0 + i, 5'000'000 + 2'000'000ull * i, 7, 900, false) == 0.0);  // a slow disk
        assert(s.Look(530.0, 805'000'000, 7, 900, false) == 30.0);
        assert(s.Look(540.0, 805'040'000, 7, 900, false) == 40.0);
        assert(s.Look(541.0, 805'040'000, 8, 900, false) == 0.0);
        assert(s.Look(551.0, 805'040'000, 8, 901, false) == 0.0);
        assert(s.Look(651.0, 805'040'000, 8, 901, true) == 0.0 && s.Look(661.0, 805'040'000, 8, 901, false) == 10.0);
        s.Begin(700.0);  // the next screen starts from nothing
        assert(s.Look(700.2, 805'040'000, 8, 901, false) == 0.0);
    }
    assert(lp::WatchOn(nullptr));
    // the watchdog alone (BB_LOAD_WATCH): off unless asked for, or the default says so
    assert(!lp::WatchOn(nullptr, false) && lp::WatchOn(nullptr, true) && lp::WatchOn("1", false) && !lp::WatchOn("0", true));
    assert(!lp::WatchOn("off", true) && !lp::WatchOn("false", true) && lp::WatchOn("", true));
    // the file manager's ring queues
    assert(lp::RingCount(3, 3, 128) == 0 && lp::RingCount(3, 10, 128) == 7 && lp::RingCount(120, 5, 128) == 13);
    assert(lp::RingCount(0, 0, 0) == 0 && lp::RingCount(-1, 2, 8) == 0 && lp::RingCount(1, 9, 8) == 0);
    // a file's result code
    using R = lp::FileResult;
    assert(lp::ClassifyFileResult(1) == R::kRead && lp::ClassifyFileResult(5) == R::kRead);
    assert(lp::ClassifyFileResult(-0x100) == R::kWithout && lp::ClassifyFileResult(-0xfe) == R::kWithout);
    assert(lp::ClassifyFileResult(-0xfd) == R::kAgain && lp::ClassifyFileResult(-0xfc) == R::kAgain);
    assert(lp::ClassifyFileResult(2) == R::kStep && lp::ClassifyFileResult(-0xf7) == R::kStep);
    assert(lp::ClassifyFileResult(-0xf6) == R::kUnknown && lp::ClassifyFileResult(-0x101) == R::kUnknown);
    assert(lp::ClassifyFileResult(0) == R::kUnknown);
    {  // the last result per file, the wait for memory (-0xF7) included
        static lp::LastResults last;
        assert(last.Of(0x1000) == 0 && last.Of(0) == 0);
        last.Note(0x1000, 2);
        last.Note(0x1000, -0xf7);
        last.Note(0x2000, -0xf6);
        last.Note(0, 5);
        assert(last.Of(0x1000) == -0xf7 && last.Of(0x2000) == -0xf6 && last.Of(0x3000) == 0 && last.Of(0) == 0);
        for (std::uint64_t cap = 0x10000; cap < 0x10000 + 20000 * 0xa0; cap += 0xa0) {
            last.Note(cap, 1);
            assert(last.Of(cap) == 1);
        }
        assert(std::strstr(lp::LastResultText(-0xf7), "memory") && std::strstr(lp::LastResultText(-0xf6), "ignores"));
    }
    std::puts("load-policy-test: ok");
    return 0;
}
