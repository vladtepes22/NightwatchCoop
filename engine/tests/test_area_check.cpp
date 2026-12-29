// SPDX-License-Identifier: GPL-3.0-or-later
// Area check rules (gpu/shim/area_check_rules.h): options, views, the stay checks, the window summary.
// Build and run: ninja -C out/gpu area-check-test && out/gpu/area-check-test.exe
#include "area_check_rules.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

using namespace coop::areacheck;

static bool Near(double a, double b, double eps = 1e-3) {
    return std::fabs(a - b) <= eps;
}

int main() {
    constexpr std::size_t n = sizeof kPlaces / sizeof kPlaces[0];

    // Place ids are unique; a fog wall or standpoint has a view, a travel-spot place has none.
    std::set<std::string> ids;
    for (const Place& p : kPlaces) {
        assert(ids.insert(p.id).second);
        float v[4];
        assert(View(p, v) == p.has_view);
        assert(p.return_point == 0 || (p.return_point >= 2000000 && p.return_point < 4000000));
    }

    // Options.
    assert(!ParseOptions(nullptr).on);
    assert(!ParseOptions("").on);
    assert(!ParseOptions("0").on);
    Options all = ParseOptions("all");
    assert(all.on && all.places.size() == n && all.settle == 15.0 && all.window == 20.0 && all.passes == 1);
    Options some = ParseOptions("cleric-beast+hunters-dream,settle=10,window=30,passes=3");
    assert(some.on && some.places.size() == 2);
    assert(std::string(kPlaces[some.places[0]].id) == "cleric-beast");
    assert(std::string(kPlaces[some.places[1]].id) == "hunters-dream");
    assert(some.settle == 10.0 && some.window == 30.0 && some.passes == 3);
    Options floor = ParseOptions("hunters-dream,settle=1,window=1,passes=0");
    assert(floor.settle == 3.0 && floor.window == 5.0 && floor.passes == 1);
    Options bad = ParseOptions("hunters-dream+nowhere");
    assert(!bad.on && bad.error.find("nowhere") != std::string::npos);
    Options badopt = ParseOptions("all,fast");
    assert(!badopt.on && badopt.error.find("fast") != std::string::npos);

    assert(all.quiet == 3.0 && ParseOptions("all,quiet=0").quiet == 0.0 && ParseOptions("all,quiet=5").quiet == 5.0);

    // The settle: `feed` makes the sample at a time since its start; the result is when and why it was over.
    struct Over {
        double at;
        std::string why;
    };
    const auto settle = [](double cap, double quiet, auto feed) {
        SettleRule rule;
        rule.Start(100.0, cap, quiet);
        for (double t = 0.01; t < cap + 1; t += 0.01) {
            SettleSample x{100.0 + t, 10.0, 50, 0, 7000000, 900};
            feed(t, x);
            if (const char* why = rule.Step(x)) return Over{t, why};
        }
        return Over{-1, "never"};
    };
    Over over = settle(15, 3, [](double, SettleSample&) {});
    assert(over.why == "quiet" && Near(over.at, SettleRule::kMinimum, 0.05));  // the shortest settle
    // Pipelines compiled until 5 s, one more at 7: quiet 3 s after the last.
    over = settle(15, 3, [](double t, SettleSample& x) { x.compiles = t < 5 ? 50 + int(t * 10) : t < 7 ? 100 : 101; });
    assert(over.why == "quiet" && Near(over.at, 10.0, 0.05));
    // One still compiling to the end, files streaming to the end, a frame time that never evens out: the whole settle.
    over = settle(15, 3, [](double, SettleSample& x) { x.compiling = 1; });
    assert(over.why == "cap: shaders or pipelines still compiled" && Near(over.at, 15.0, 0.02));
    over = settle(15, 3, [](double t, SettleSample& x) { x.read = std::uint64_t(t * 8e6); });
    assert(over.why == "cap: files or textures still streamed in" && Near(over.at, 15.0, 0.02));
    over = settle(15, 3, [](double t, SettleSample& x) { x.frame_ms = 10.0 + t; });
    assert(over.why == "cap: the frame time was not even" && Near(over.at, 15.0, 0.02));
    // Music alone (1 MB/s) is not streaming; a burst is, for a second.
    over = settle(15, 3, [](double t, SettleSample& x) { x.read = std::uint64_t(t * 1e6); });
    assert(over.why == "quiet" && Near(over.at, 4.0, 0.05));
    over = settle(15, 3, [](double t, SettleSample& x) { x.read = t > 2 ? 50000000 : 0; });
    assert(over.why == "quiet" && Near(over.at, 6.0, 0.05));
    over = settle(15, 3, [](double t, SettleSample& x) { x.images = t < 6 ? 900 + std::uint64_t(t * 100) : 1500; });
    assert(over.why == "quiet" && over.at > 9.0 && over.at < 10.0);
    over = settle(15, 3, [](double t, SettleSample& x) { x.images = 900 + std::uint64_t(t * 10); });  // a few come and go
    assert(over.why == "quiet" && Near(over.at, 4.0, 0.05));
    // A hitch counts as long as it is in the quiet time.
    over = settle(15, 3, [](double t, SettleSample& x) { if (t > 3 && t < 3.015) x.frame_ms = 60; });
    assert(over.why == "quiet" && over.at > 6.0 && over.at < 6.1);
    // quiet=0: always the whole settle; a settle shorter than the quiet time is the limit too.
    over = settle(6, 0, [](double, SettleSample&) {});
    assert(over.why == "fixed" && Near(over.at, 6.0, 0.02));
    over = settle(3, 5, [](double, SettleSample&) {});
    assert(over.why == "cap: the frame time was not even" || over.why == "cap: no quiet time");
    assert(Near(over.at, 3.0, 0.02));

    // A fog wall's view: 1 m behind the wall, 5 cm up, facing as the wall does (bbhost's Area.view()).
    const Place& cleric = kPlaces[PlaceIndex("cleric-beast")];
    float v[4];
    assert(View(cleric, v));
    const double t = -135.0 * 3.14159265358979 / 180.0;
    assert(Near(v[0], -154.14 + std::sin(t)) && Near(v[1], -27.02 + 0.05) && Near(v[2], 35.16 + std::cos(t)));
    assert(Near(v[3], t));
    // A standpoint is the view as it is.
    const Place& mensis = kPlaces[PlaceIndex("nightmare-of-mensis")];
    assert(View(mensis, v) && Near(v[0], 15.0) && Near(v[1], 1020.2) && Near(v[2], 95.0));

    // Stay checks: 3 m across, 5 m up or down; the view within 3 m.
    const float o[3] = {0, 0, 0};
    const float across[3] = {2.9f, 0, 0}, far[3] = {2.2f, 0, 2.2f}, up[3] = {0, 4.9f, 0}, high[3] = {0, 5.1f, 0};
    assert(Stayed(o, across) && !Stayed(o, far) && Stayed(o, up) && !Stayed(o, high));
    assert(AtView(o, across) && !AtView(o, up));

    // Window summary: 99 frames at 10 ms and one at 50 ms.
    std::vector<double> ms(99, 10.0);
    ms.push_back(50.0);
    const Summary s = Summarize(ms);
    assert(s.frames == 100 && Near(s.seconds, 1.04) && Near(s.fps, 100 / 1.04));
    assert(Near(s.p50_ms, 10.0) && Near(s.p99_ms, 10.0) && Near(s.max_ms, 50.0));
    assert(Near(s.low1_fps, 20.0) && Near(s.low01_fps, 20.0));
    assert(Summarize({}).frames == 0);

    std::printf("area check rules: all checks passed\n");
    return 0;
}
