// SPDX-License-Identifier: GPL-3.0-or-later
// BB_CSM_RATE: the far cascades' decision and the loop stub (shim/engine/csm_cadence_rules.h), and the
// quadrant clear's packet (shim/bbport_csm_clear.h).
#include "bbport_csm_clear.h"
#include "csm_cadence_rules.h"
#include "engine_hooks.h"
#include <cassert>
#include <cstdio>
#include <limits>

using namespace BbEngine;
using namespace BbEngine::CsmCadence;

namespace {
Frame Still(double now) {
    Frame f;
    f.now = now;
    f.camera = {{1, 0, 0}, {0, 0, 1}, {10, 2, -5}};
    f.light = {0.3f, -0.9f, 0.1f};
    f.splits = {0.1f, 5, 30, 2, 8, 16};
    f.atlas_w = f.atlas_h = 2048;
    f.texture = 0x1000;
    return f;
}
Vec3 Turned(double degrees) {
    const double r = degrees * 3.14159265358979 / 180;
    return {float(std::sin(r)), 0, float(std::cos(r))};
}

struct Run {
    int drawn[2] = {}, both = 0;
    double oldest = 0;
};
Run Steady(double fps, double rate, double seconds = 10) {
    Cadence c(rate);
    Run r;
    double last[2] = {100, 100};
    const int n = int(fps * seconds);
    for (int k = 0; k < n; ++k) {
        const double now = 100 + k / fps;
        const auto why = c.Decide(Still(now));
        for (int i = 0; i < 2; ++i) {
            if (Draws(why[i])) {
                ++r.drawn[i];
                last[i] = now;
            }
            r.oldest = std::max(r.oldest, now - last[i]);
        }
        r.both += k > 0 && Draws(why[0]) && Draws(why[1]);
    }
    return r;
}

void Rates() {
    assert(ParseRate(nullptr) == 0 && ParseRate("") == 0 && ParseRate("0") == 0 && ParseRate("-5") == 0);
    assert(ParseRate("off") == 0 && ParseRate("60x") == 0 && ParseRate("60") == 60 && ParseRate("99999") == 1000);
    // At or below the rate every cascade is drawn every frame, as the game does.
    for (const double fps : {20.0, 30.0, 45.0, 60.0}) {
        const Run r = Steady(fps, 60);
        assert(r.drawn[0] == int(fps * 10) && r.drawn[1] == int(fps * 10));
    }
    // Above it: the rate on average and no more, never old, and from twice the rate on never both in one frame.
    for (const double fps : {75.0, 90.0, 100.0, 120.0, 144.0, 165.0, 240.0, 480.0}) {
        const Run r = Steady(fps, 60);
        for (const int drawn : r.drawn) assert(drawn <= 602 && drawn >= 590);
        assert(fps < 120 || r.both == 0);
        assert(r.oldest <= 2.0 / 60 + 1e-6);
    }
    // 60 FPS whose frames jitter by 2 ms still draws every frame.
    Cadence jitter(60);
    for (int k = 0; k < 600; ++k) {
        const auto why = jitter.Decide(Still(100 + k / 60.0 + (k * 7 % 5 - 2) * 0.001));
        assert(Draws(why[0]) && Draws(why[1]));
    }
    assert(Steady(120, 60).drawn[0] <= 602 && Steady(120, 60).drawn[0] >= 598);
    assert(Steady(120, 30).drawn[1] <= 302);
}

/// Two frames at 240 a second, then `change` applied to a third in which nothing is due.
template <typename F> std::array<Why, 2> After(F&& change, int warm = 2) {
    Cadence c(60);
    double now = 50;
    for (int k = 0; k < warm; ++k, now += 1.0 / 240) c.Decide(Still(now));
    Frame f = Still(now);
    change(f);
    return c.Decide(f);
}
bool Both(const std::array<Why, 2>& w, Why why) { return w[0] == why && w[1] == why; }

void Changes() {
    assert(Both(After([](Frame&) {}, 0), Changed)); // the first frame
    assert(Both(After([](Frame&) {}), Fresh));
    assert(Both(After([](Frame& f) { f.camera.forward = Turned(1.5); }), Fresh));
    assert(Both(After([](Frame& f) { f.camera.forward = Turned(2.5); }), Moved));
    assert(Both(After([](Frame& f) { f.camera.right = {0.99f, 0.14f, 0}; }), Moved)); // a roll
    assert(Both(After([](Frame& f) { f.camera.position.x += 0.4f; }), Fresh));
    assert(Both(After([](Frame& f) { f.camera.position.y += 0.6f; }), Moved));
    assert(Both(After([](Frame& f) { f.camera.position.z = std::numeric_limits<float>::quiet_NaN(); }), Moved));
    assert(Both(After([](Frame& f) { f.camera.forward = {}; }), Moved));
    assert(Both(After([](Frame& f) { f.light.x += 0.05f; }), Changed));
    assert(Both(After([](Frame& f) { f.splits[4] += 0.04f; }), Fresh));
    assert(Both(After([](Frame& f) { f.splits[4] += 0.2f; }), Changed));
    assert(Both(After([](Frame& f) { f.splits[0] = std::numeric_limits<float>::quiet_NaN(); }), Changed));
    assert(Both(After([](Frame& f) { f.atlas_w = 4096; }), Changed));
    assert(Both(After([](Frame& f) { f.texture = 0x2000; }), Changed));
    assert(Both(After([](Frame& f) { f.lost = 1; }), Changed));
    assert(Both(After([](Frame& f) { f.now += 0.2; }), Changed));  // a gap
    assert(Both(After([](Frame& f) { f.now -= 0.05; }), Changed)); // time going back

    // Slow drifts are measured from what each cascade was drawn with, not from the frame before.
    Cadence c(1); // so age never asks
    double now = 10;
    int moved = 0, changed = 0;
    for (int k = 0; k < 100; ++k, now += 0.005) {
        Frame f = Still(now);
        f.camera.position.x += 0.02f * float(k); // 2 m in all: every 26th frame
        const auto why = c.Decide(f);
        moved += why[0] == Moved;
        changed += why[0] == Changed;
    }
    assert(changed == 1 && moved == 3);
    Cadence d(1);
    changed = 0;
    for (int k = 0; k < 40; ++k, now += 0.005) {
        Frame f = Still(now);
        f.splits[3] += 0.01f * float(k);
        changed += d.Decide(f)[1] == Changed;
    }
    assert(changed >= 6 && changed <= 8);
}

void Quadrants() {
    int cover[8][8] = {};
    for (unsigned c = 0; c < 4; ++c) {
        const Quadrant q = QuadrantOf(c, 8, 8);
        for (int y = q.y; y < q.y + q.h; ++y)
            for (int x = q.x; x < q.x + q.w; ++x) ++cover[y][x];
    }
    for (const auto& row : cover)
        for (const int n : row) assert(n == 1);
    const Quadrant q1 = QuadrantOf(1, 4096, 2048), q2 = QuadrantOf(2, 4096, 2048);
    assert(q1.x == 2048 && q1.y == 0 && q1.w == 2048 && q1.h == 1024);
    assert(q2.x == 0 && q2.y == 1024);
}

void Packet() {
    const BbCsm::ClearRect r{0x12'3456'7800, 0x9'8765'4300, 8192, 8192, 4096, 4096, 4096, 4096, 1.0f};
    const auto p = BbCsm::Encode(r);
    assert(p[0] >> 30 == 3 && (p[0] >> 8 & 0xff) == 0x10);  // type 3, NOP
    assert((p[0] >> 16 & 0x3fff) + 1 == BbCsm::kPayloadWords); // the parser's payload length
    BbCsm::ClearRect back;
    assert(BbCsm::Decode(p.data() + 1, BbCsm::kPayloadWords, &back) && back == r);
    assert(!BbCsm::Decode(p.data() + 1, BbCsm::kPayloadWords - 1, &back));
    for (std::size_t i = 1; i < p.size(); ++i) {
        auto bad = p;
        bad[i] ^= 0x10;
        assert(!BbCsm::Decode(bad.data() + 1, BbCsm::kPayloadWords, &back));
    }
    for (const auto change : {+[](BbCsm::ClearRect& x) { x.x = 4097; }, +[](BbCsm::ClearRect& x) { x.h = 0; },
                              +[](BbCsm::ClearRect& x) { x.depth = 0; }, +[](BbCsm::ClearRect& x) { x.htile |= 0x10; },
                              +[](BbCsm::ClearRect& x) { x.value = 2; }}) {
        auto x = r;
        change(x);
        const auto q = BbCsm::Encode(x);
        assert(!BbCsm::Valid(x));
        if (x.htile == r.htile) assert(!BbCsm::Decode(q.data() + 1, BbCsm::kPayloadWords, &back));
    }
}

/// Runs the stub as the loop reaches it: r15 the manager, r14 the cascade. Each way out returns
/// `where << 8 | r14d`.
std::uint32_t Enter(std::uint8_t* stub, std::uint64_t manager, std::uint64_t cascade) {
    std::uint32_t out = 0;
    asm volatile("movq %[m], %%r15\n movq %[c], %%r14\n callq *%[f]\n"
                 : "=a"(out)
                 : [f] "r"(stub), [m] "r"(manager), [c] "r"(cascade)
                 : "r14", "r15", "rdx", "memory", "cc");
    return out;
}
std::uint64_t WayOut(std::uint8_t where) {
    const std::uint8_t code[] = {0x44, 0x89, 0xf0, 0x0d, 0x00, where, 0x00, 0x00, 0xc3}; // mov eax,r14d; or eax,where<<8; ret
    auto* page = CodeStub(code);
    assert(page);
    return reinterpret_cast<std::uint64_t>(page);
}
void Stub() {
    static SkipData data;
    data.manager = 0x1234567890;
    const std::uint8_t moved[] = {0xba, 0x07, 0x00, 0x00, 0x00}; // mov edx, 7
    auto* stub = CodeStub(LoopStub(&data, moved, sizeof moved, WayOut(1), WayOut(2), WayOut(3)));
    assert(stub);
    for (std::uint32_t c = 0; c < 4; ++c) assert(Enter(stub, data.manager, c) == (0x100 | c)); // nothing left out
    data.skip[2] = 1;
    assert(Enter(stub, data.manager, 1) == 0x101);
    assert(Enter(stub, data.manager, 2) == 0x203); // on to cascade 3 from the top
    assert(Enter(stub, data.manager, 3) == 0x103);
    data.skip[3] = 1;
    assert(Enter(stub, data.manager, 3) == 0x304); // the last one: out of the loop
    assert(Enter(stub, data.manager + 8, 2) == 0x102 && Enter(stub, 0, 3) == 0x103); // another view's manager
}
}

int main() {
    Rates();
    Changes();
    Quadrants();
    Packet();
    Stub();
    std::puts("csm cadence: ok");
    return 0;
}
