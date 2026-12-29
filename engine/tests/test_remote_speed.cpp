// SPDX-License-Identifier: GPL-3.0-or-later
// The remote characters' speed classes (gpu/shim/engine/remote_speed.cpp): the rules, and the two rate patches run on a
// made-up image. ninja -C out/gpu remote-speed-test
#include "gpu/shim/engine/remote_speed.cpp"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace BbEngine {
void host_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::putchar('\n');
}
bool host_read_safe(const void*, void*, std::size_t) { return false; }  // BB_REMOTE_SPEED_LOG=2 only
}
using namespace BbEngine::RemoteSpeed;

#ifdef _WIN32
static std::uint8_t* g_near = nullptr;
extern "C" void* runtime_low_map(std::size_t, int) { return g_near; }

static void Put(std::uint8_t* image, std::size_t at, std::initializer_list<std::uint8_t> code) {
    std::memcpy(image + at, code.begin(), code.size());
}

/// A caller at `entry` as the updates are: float f(float move, float step). It keeps the step at [rbp - frame] and
/// calls the rate's site so that the call returns to `back`.
static float Judge(std::uint8_t* image, std::size_t back, std::size_t site, bool hunter, float move, float step) {
    std::uint8_t code[64];
    std::size_t n = 0;
    auto add = [&](std::initializer_list<std::uint8_t> b) { for (auto x : b) code[n++] = x; };
    add({0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xec, 0x60, 0x01, 0x00, 0x00});                            // frame of 0x160
    if (hunter) add({0xc5, 0xfa, 0x11, 0x8d, 0xe0, 0xfe, 0xff, 0xff, 0xc5, 0xf8, 0x28, 0xd8});          // step; xmm3 = xmm0
    else add({0xc5, 0xfa, 0x11, 0x8d, 0x50, 0xff, 0xff, 0xff});
    const std::int32_t rel = std::int32_t(std::int64_t(site) - std::int64_t(back));
    add({0xe8});
    std::memcpy(code + n, &rel, 4);
    n += 4;
    const std::size_t start = back - n;
    std::uint8_t saved[128];
    std::memcpy(saved, image + start, sizeof saved);
    if (hunter) add({0xc5, 0xf8, 0x28, 0xc3});  // xmm0 = xmm3
    add({0xc9, 0xc3});
    std::memcpy(image + start, code, n);
    const float r = reinterpret_cast<float (*)(float, float)>(image + start)(move, step);
    std::memcpy(image + start, saved, sizeof saved);
    return r;
}

static void TestPatches() {
    constexpr std::size_t size = 0x5400000;
    auto* image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size + 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    assert(image);
    g_near = image + size;
    assert(!InstallRate(image, size, false) && !InstallRate(image, size, true));  // 30 FPS; other code
    Put(image, 0x1525982, {0xc5, 0xe2, 0x59, 0x1d, 0xee, 0x0a, 0x40, 0x03, 0xc3});
    Put(image, 0x1523a12, {0xc5, 0xfa, 0x59, 0x05, 0x26, 0x2a, 0x40, 0x03, 0xc3});
    Put(image, 0x4926478, {0x00, 0x00, 0xf0, 0x41});
    Put(image, 0x4926440, {0x00, 0x00, 0xf0, 0x41});
    Put(image, 0x1524807, {0xc5, 0xf8, 0x29, 0x85, 0xe0, 0xfe, 0xff, 0xff});
    Put(image, 0x15229d7, {0xc5, 0xf8, 0x29, 0x85, 0x50, 0xff, 0xff, 0xff});
    Put(image, 0x15254b5, {0xff, 0xd0});
    Put(image, 0x15233d3, {0xff, 0xd0});
    Put(image, 0x1523399, {0xff, 0x90, 0x30, 0x01, 0x00, 0x00});
    struct Case { std::size_t back, site; bool hunter, stepped; };
    const Case cases[] = {{0x15254b7, 0x1525982, true, true},  {0x1525320, 0x1525982, true, false},
                          {0x15233d5, 0x1523a12, false, true}, {0x152339f, 0x1523a12, false, true},
                          {0x1523245, 0x1523a12, false, false}};
    for (int patched = 0; patched < 2; ++patched) {
        if (patched) assert(InstallRate(image, size, true));
        for (const Case& c : cases)
            for (const float step : {0.0f, 1.0f / 240, 1.0f / 105, 1.0f / 60, 1.0f / 30, 1.0f / 15}) {
                const float move = 3.3f * step;
                const float want = move * (patched && c.stepped ? Rate(step) : 30.0f);
                assert(std::fabs(Judge(image, c.back, c.site, c.hunter, move, step) - want) < 1e-4f);
            }
    }
    assert(!InstallRate(image, size, true));  // already there
    VirtualFree(image, 0, MEM_RELEASE);
}
#else
extern "C" void* runtime_low_map(std::size_t, int) { return nullptr; }
static void TestPatches() {}
#endif

int main() {
    assert(HunterClass(0.0f) == Still && HunterClass(0.0099f) == Still && HunterClass(0.02f) == Walk);
    assert(HunterClass(1.99f) == Walk && HunterClass(2.0f) == Run && HunterClass(5.99f) == Run && HunterClass(6.0f) == Sprint);
    assert(EnemyClass(0.0f) == Walk && EnemyClass(2.49f) == Walk && EnemyClass(2.5f) == Run);
    // The rate: the game's 30 at 30 FPS and for longer steps, 1 / the step above, never past 1000.
    assert(Rate(1.0f / 30) == 30.0f && Rate(0.05f) == 30.0f && Rate(0.0f) == 1.0f / kLeastStep && Rate(NAN) == 1.0f / kLeastStep);
    // At 30 the game's x 30 and the step agree; a 7 m/s sprint at 120 is a walk by x 30, a sprint by the rate.
    for (const int fps : {30, 60, 120, 240}) {
        const float dt = 1.0f / float(fps);
        Window w;
        for (int i = 0; i < fps; ++i) w.Add(true, 7.0f * dt, dt, 1);
        assert(w.frames == fps && w.held[Walk] == fps && w.real[Sprint] == fps);
        assert(std::fabs(w.moved / w.seconds - 7.0) < 1e-3);
        assert(w.game[fps == 30 ? Sprint : fps == 60 ? Run : Walk] == fps);
        assert(HunterClass(7.0f * dt * Rate(dt)) == Sprint && EnemyClass(3.0f * dt * Rate(dt)) == Run);
    }
    Window bad;
    bad.Add(true, NAN, 0.01f, 0);
    bad.Add(true, 1.0f, 0.0f, 0);
    assert(bad.frames == 0);
    TestPatches();
    std::puts("remote speed: ok");
}
