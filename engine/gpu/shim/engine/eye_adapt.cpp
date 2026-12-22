// SPDX-License-Identifier: GPL-3.0-or-later
// The eye adaptation above 30 FPS. The finding is droogie/bbhost's (fc0f72148, on by default since 57210c2ba;
// GPL-3.0-or-later); the code is ours.
//
// The post-process context holds 1/60 s (+4, written once at 0x21df516). Its pass hands that to YEBIS every frame
// (0x21d7e4d, the one caller of the setter at 0xbb2800), which keeps it at +0x6ac as the time since the last frame.
// Half of a 1/30 s frame on the console, it made the adaptation 2x as fast at 60 FPS and 4x at 120. What reads it:
//   0xbe52b7, 0xbe538b, 0xbe6a23  the exposure's approach to the scene's brightness: 1 - pow(1 - x, t / T) and t x speed
//   0xbe4bf4, 0xbe5c92            the delay before it reacts, seconds / t = frames, at most 16 brightness samples
//   0xbe4c67, 0xbe5ce3            the smoothing of those samples
//   0xbe9415                      the feedback (afterimage): pow(share kept, t / T), when the scene gives it a T
//   0xbe96ee                      0 or less: the picture stands still
//   0xbee30c                      handed on to the lens blur (0xc085e0, 0xc2e0c0), which does not read it
// All of them take it as elapsed time, so all are right with the frame's real share. The setter is replaced whole; the
// context, the record hook of graphics.cpp (0x21d4860) and the exposure our HDR output measures are not touched.
// Only this PC's picture.
#include "eye_adapt.h"
#include "eye_adapt_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "../bbport_env.h"
#include <chrono>
#include <cstring>
#include <span>

namespace BbEngine::EyeAdapt {
namespace {
#define GUEST_ABI __attribute__((sysv_abi))

constexpr std::size_t kSetter = 0xbb2800, kEffect = 0x5465ed0, kElapsed = 0x6ac;
// mov rax, [0x5465ed0]; vmovss [rax + 0x6ac], xmm0; xor eax, eax; ret. Never run from the stub: OnSet always answers.
constexpr std::uint8_t kSetterCode[] = {0x48, 0x8b, 0x05, 0xc9, 0x36, 0x8b, 0x04, 0xc5, 0xfa,
                                        0x11, 0x80, 0xac, 0x06, 0x00, 0x00, 0x31, 0xc0, 0xc3};
// The frame's measured step, stored each frame by the Live FPS clock or the FPS++ frame-time code at 0x2018e3d. The
// game itself has neither the store nor any use of the address: with its own code there it runs at 30 FPS.
constexpr std::size_t kFrameTime = 0x535a908, kFrameTimeCode = 0x2018e3d;
constexpr std::uint8_t kGameCode[] = {0x48, 0x8d, 0x05, 0xcc, 0x76, 0x52, 0x03}; // lea rax, [0x5540510]

std::uint8_t* g_image = nullptr;

/// One line after ten seconds of picture: the time handed over against the clock (half of it at the console's pace).
void Report(float handed, float game) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point start;
    static double sum = 0.0;
    static unsigned frames = 0;
    static bool said = false;
    if (said) return;
    if (!frames++) {
        start = Clock::now();
        return;
    }
    sum += handed;
    const double real = std::chrono::duration<double>(Clock::now() - start).count();
    if (real < 10.0) return;
    said = true;
    host_log("Eye adaptation: %.2f s handed over in %.2f s and %u frames (console: %.2f; without the fix: %.2f)", sum,
             real, frames - 1, real * double(game) / double(kFrame30), double(game) * (frames - 1));
}

GUEST_ABI std::int64_t OnSet(std::uint64_t, const std::uint64_t* saved) {
    float game = 0.0f, frame = 0.0f;
    std::uint64_t effect = 0;
    std::memcpy(&game, SavedXmm(saved, 0), sizeof game);
    const std::uint32_t bits = __atomic_load_n(reinterpret_cast<const std::uint32_t*>(g_image + kFrameTime), __ATOMIC_RELAXED);
    std::memcpy(&frame, &bits, sizeof frame);
    std::memcpy(&effect, g_image + kEffect, sizeof effect);
    const float step = Step(game, frame);
    std::memcpy(reinterpret_cast<void*>(effect + kElapsed), &step, sizeof step);
    Report(step, game);
    return 1; // done: back to the caller with the stub's 0, as the setter returns
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    if (!bbenv::EnvOn("BB_EYE_ADAPT", true)) {
        host_log("Eye adaptation: the game's fixed 1/60 s a frame, faster above 30 FPS (BB_EYE_ADAPT=0)");
        return false;
    }
    if (!image || size < kEffect + 8) return false;
    if (std::memcmp(image + kFrameTimeCode, kGameCode, sizeof kGameCode) == 0) return false; // 30 FPS: the game's own
    Hook hook;
    if (!Prepare(hook, image, size, kSetter, kSetterCode, OnSet)) {
        host_log("Eye adaptation: the code at 0x%zx is not 1.09's: left at the game's fixed 1/60 s a frame", kSetter);
        return false;
    }
    g_image = image;
    Commit(std::span{&hook, 1});
    host_log("Eye adaptation: follows each frame's length, the console's pace at any frame rate (BB_EYE_ADAPT=0 off)");
    return true;
}
}
