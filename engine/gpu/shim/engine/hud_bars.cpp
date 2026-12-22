// SPDX-License-Identifier: GPL-3.0-or-later
// HUD bars, the game side: see hud_bars.h, rules in hud_bars_rules.h.
//   0x1b58510 (bar, input, dt) updates and draws one bar. Its callers: the player's HP and stamina (0x1bf7c8b,
//   0x1bf7ca3), the 18 enemy and co-op name plates (0x1b59e20) and the 5 boss bars, three layers each (0x1bf1220),
//   all from the HUD's update 0x1bf7c20. The time is the frame's step (0x535a908), which both frame rate
//   modes keep. Only this PC's picture: the values come in as they are and none goes back to the game.
#include "hud_bars.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "hud_bars_rules.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <unordered_map>

#define GUEST_ABI __attribute__((sysv_abi))

namespace BbEngine::HudBars {
namespace {
constexpr std::size_t kUpdate = 0x1b58510, kDrainAt = 0x1b58662, kFrameTime = 0x535a908;
constexpr std::size_t kDrawnMax = 0x110, kState = 0x120; // in the bar; kDrawnMax < 0: not drawn yet
constexpr std::uint8_t kEntry[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xb8, 0x02,
    0x00, 0x00};
constexpr std::uint8_t kDrain[] = {
    0x8b, 0x46, 0x04, 0x85, 0xc0, 0x79, 0x70, 0x8b, 0x83, 0x28, 0x01, 0x00, 0x00, 0x41, 0x39, 0xc4, 0x7e, 0x0a,
    0x44, 0x89, 0xa3, 0x28, 0x01, 0x00, 0x00, 0x44, 0x89, 0xe0, 0xc5, 0xfa, 0x10, 0x8b, 0x2c, 0x01, 0x00, 0x00,
    0xc5, 0xe8, 0x57, 0xd2, 0xc5, 0xf8, 0x2e, 0xca, 0x76, 0x0c, 0xc5, 0xf2, 0x5c, 0xc8, 0xc5, 0xfa, 0x11, 0x8b,
    0x2c, 0x01, 0x00, 0x00, 0xc5, 0xf8, 0x2e, 0xd1, 0x73, 0x05, 0x41, 0x89, 0xc5, 0xeb, 0x44, 0x89, 0xc1, 0x44,
    0x29, 0xe9, 0x7e, 0x36, 0x49, 0x63, 0xd7, 0x48, 0x69, 0xfa, 0xb7, 0x60, 0x0b, 0xb6, 0x48, 0xc1, 0xef, 0x20,
    0x44, 0x01, 0xff, 0x89, 0xfa, 0xc1, 0xea, 0x1f, 0xc1, 0xff, 0x05, 0x01, 0xd7, 0x85, 0xff, 0xba, 0x01, 0x00,
    0x00, 0x00, 0x0f, 0x4f, 0xd7, 0x39, 0xd1, 0x7e, 0x0d, 0x29, 0xd0, 0x89, 0x83, 0x28, 0x01, 0x00, 0x00, 0x41,
    0x89, 0xc5, 0xeb, 0x07, 0x44, 0x89, 0xab, 0x28, 0x01, 0x00, 0x00};

std::uint8_t* g_image = nullptr;
bool g_log = false;

struct Report {
    std::mutex mutex;
    std::unordered_map<std::uint64_t, std::uint64_t> calls; // a bar's updates; emptied with every report
    std::uint64_t given = 0, draining = 0;
    double frame_seconds = 0, passed_seconds = 0;
    std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
};
Report g_report;

void Count(std::uint64_t bar, const Input& in, bool drains, float frame, float passed) {
    std::scoped_lock lock{g_report.mutex};
    auto& r = g_report;
    ++r.calls[bar];
    r.given += in.second >= 0;
    r.draining += drains;
    r.frame_seconds += frame;
    r.passed_seconds += passed;
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - r.since).count();
    if (elapsed < 10.0) return;
    std::uint64_t all = 0, most = 0;
    for (const auto& [at, n] : r.calls) { all += n; most = std::max(most, n); }
    host_log("HUD bars: %zu bars, at most %.1f updates a second each; a step %.5f s (passed in: %.5f s); "
             "%llu of %llu updates draining, %llu with the yellow part given",
             r.calls.size(), double(most) / elapsed, r.frame_seconds / double(all), r.passed_seconds / double(all),
             static_cast<unsigned long long>(r.draining), static_cast<unsigned long long>(all),
             static_cast<unsigned long long>(r.given));
    r.calls.clear();
    r.given = r.draining = 0;
    r.frame_seconds = r.passed_seconds = 0;
    r.since = now;
}

GUEST_ABI std::int64_t OnUpdate(std::uint64_t, const std::uint64_t* saved) {
    const std::uint64_t bar = saved[5];
    Input in;
    std::memcpy(&in, reinterpret_cast<const void*>(saved[4]), sizeof in);
    std::int32_t drawn_max;
    std::memcpy(&drawn_max, reinterpret_cast<const void*>(bar + kDrawnMax), sizeof drawn_max);
    State state;
    std::memcpy(&state, reinterpret_cast<const void*>(bar + kState), sizeof state);
    float frame;
    std::memcpy(&frame, g_image + kFrameTime, sizeof frame);
    const bool drains = BeforeUpdate(state, in, drawn_max >= 0, Frames30(frame));
    if (drawn_max >= 0) std::memcpy(reinterpret_cast<void*>(bar + kState), &state, sizeof state);
    if (g_log) {
        float passed;
        std::memcpy(&passed, SavedXmm(saved, 0), sizeof passed);
        Count(bar, in, drains, frame, passed);
    }
    return 0;
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    const char* set = std::getenv("BB_HUD_BARS");
    if (set && set[0] == '0') return false;
    Hook hook;
    if (!image || size < kFrameTime + 4 || std::memcmp(image + kDrainAt, kDrain, sizeof kDrain) != 0 ||
        !Prepare(hook, image, size, kUpdate, kEntry, OnUpdate)) {
        host_log("HUD bars off: the bar update differs from 1.09");
        return false;
    }
    g_image = image;
    g_log = set && !std::strcmp(set, "log");
    Commit(std::span{&hook, 1});
    host_log("HUD bars: the yellow part drains by the frame time");
    return true;
}
}
