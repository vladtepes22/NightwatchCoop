// SPDX-License-Identifier: GPL-3.0-or-later
// The play time above 30 FPS (play_time.h). The idea is droogie/bbhost's 714631a2b (GPL-3.0-or-later); the code is
// ours.
//
// The in-game update of the map step adds the frame's step to the play time (the game data's +0x94, milliseconds,
// capped at 999:59:59.999):
//   19419d6  vmulss     xmm0, xmm1, [1000.0]     xmm1: the frame's step in seconds
//   19419de  vcvttss2si rcx, xmm0                truncated: the part of a millisecond is lost
//   19419e3  lea rax, [the game data's pointer]; mov rax, [rax]
//   19419ed  add ecx, [rax + 0x94]               <- hooked: these three instructions (17 bytes, no rip-relative
//   19419f3  cmp ecx, 0xd693a018                    operand, nothing jumps into them) run after OnAdd
//   19419f9  mov edx, 0xd693a018
//   19419fe  cmovbe edx, ecx; mov [rax + 0x94], edx
// OnAdd replaces the count in rcx by the frame's milliseconds with the part carried from the frames before
// (play_time_rules.h). Only this player's own counter is touched: the play time is a field of the local game data,
// written to the save; nothing in the party code reads or sends it.
#include "play_time.h"
#include "play_time_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "live_clock.h"
#include "bbport_settings.h"
#include <cstdlib>
#include <cstring>
#include <span>

namespace BbEngine::PlayTime {
namespace {
#define GUEST_ABI __attribute__((sysv_abi))

constexpr std::size_t kMultiply = 0x19419d6, kAdd = 0x19419ed, kThousand = 0x49280f0;
const std::uint8_t kMultiplyCode[] = {0xc5, 0xf2, 0x59, 0x05, 0x12, 0x67, 0xfe, 0x02,  // vmulss xmm0, xmm1, [rip + ...]
                                      0xc4, 0xe1, 0xfa, 0x2c, 0xc8,                    // vcvttss2si rcx, xmm0
                                      0x48, 0x8d, 0x05, 0x46, 0x97, 0xbf, 0x03,        // lea rax, [rip + ...]
                                      0x48, 0x8b, 0x00};                               // mov rax, [rax]
const std::uint8_t kAddCode[] = {0x03, 0x88, 0x94, 0x00, 0x00, 0x00,   // add ecx, [rax + 0x94]
                                 0x81, 0xf9, 0x18, 0xa0, 0x93, 0xd6,   // cmp ecx, 0xd693a018
                                 0xba, 0x18, 0xa0, 0x93, 0xd6};        // mov edx, 0xd693a018
const std::uint8_t kAfterCode[] = {0x0f, 0x46, 0xd1,                       // cmovbe edx, ecx
                                   0x89, 0x90, 0x94, 0x00, 0x00, 0x00};   // mov [rax + 0x94], edx
static_assert(kMultiply + sizeof kMultiplyCode == kAdd, "the add follows the multiply");
constexpr unsigned kSavedRcx = 2;  // engine_hooks.cpp pushes rdi rsi rdx rcx r8 r9: saved[0] is r9

Carry g_carry;        // the game's step thread only
const char* g_preset = nullptr;

/// rcx: the game's truncated count; xmm1: the step. The stub reloads rcx from the saved frame.
GUEST_ABI std::int64_t Count(std::uint64_t, const std::uint64_t* saved) {
    if (!Follows(LiveClock::Active(), BbSettings::Get().target_fps.load(std::memory_order_relaxed), g_preset)) {
        g_carry.part = 0.0;
        return 0;
    }
    float seconds = 0.0f;
    std::memcpy(&seconds, SavedXmm(saved, 1), sizeof seconds);
    auto* rcx = const_cast<std::uint64_t*>(saved) + kSavedRcx;
    *rcx = FrameMs(g_carry, seconds, std::uint32_t(*rcx));
    return 0;
}

/// The stub (engine_hooks.cpp) keeps rax, the six argument registers and xmm0-7 around its callback; in the middle
/// of a function r10, r11 and xmm8-15 may be live as well, and a host function may change them (as camera_timing.cpp).
__attribute__((naked)) GUEST_ABI std::int64_t OnAdd(std::uint64_t, const std::uint64_t*) {
    asm("pushq %%rbp\n\tmovq %%rsp, %%rbp\n\tpushq %%r10\n\tpushq %%r11\n\tandq $-16, %%rsp\n\tsubq $128, %%rsp\n\t"
        "movups %%xmm8, 0(%%rsp)\n\tmovups %%xmm9, 16(%%rsp)\n\tmovups %%xmm10, 32(%%rsp)\n\tmovups %%xmm11, 48(%%rsp)\n\t"
        "movups %%xmm12, 64(%%rsp)\n\tmovups %%xmm13, 80(%%rsp)\n\tmovups %%xmm14, 96(%%rsp)\n\tmovups %%xmm15, 112(%%rsp)\n\t"
        "leaq %c0(%%rip), %%rax\n\tcallq *%%rax\n\t"
        "movups 0(%%rsp), %%xmm8\n\tmovups 16(%%rsp), %%xmm9\n\tmovups 32(%%rsp), %%xmm10\n\tmovups 48(%%rsp), %%xmm11\n\t"
        "movups 64(%%rsp), %%xmm12\n\tmovups 80(%%rsp), %%xmm13\n\tmovups 96(%%rsp), %%xmm14\n\tmovups 112(%%rsp), %%xmm15\n\t"
        "leaq -16(%%rbp), %%rsp\n\tpopq %%r11\n\tpopq %%r10\n\tpopq %%rbp\n\tretq" : : "i"(&Count));
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    const char* off = std::getenv("BB_PLAY_TIME");
    if (off && off[0] == '0') {
        host_log("Play time: the game's own count, whole milliseconds a frame (BB_PLAY_TIME=0)");
        return false;
    }
    if (!image || size < kThousand + 4) return false;
    float thousand = 0.0f;
    std::memcpy(&thousand, image + kThousand, sizeof thousand);
    if (std::memcmp(image + kMultiply, kMultiplyCode, sizeof kMultiplyCode) != 0 ||
        std::memcmp(image + kAdd + sizeof kAddCode, kAfterCode, sizeof kAfterCode) != 0 || thousand != 1000.0f) {
        host_log("Play time: the play time's add differs from 1.09: the game's own count stays");
        return false;
    }
    Hook hook;
    if (!Prepare(hook, image, size, kAdd, kAddCode, OnAdd)) {
        host_log("Play time: the play time's add could not be hooked: the game's own count stays");
        return false;
    }
    g_preset = std::getenv("BB_FPS");
    Commit(std::span{&hook, 1});
    host_log("Play time: the parts of a millisecond the game drops each frame are carried above 30 FPS, so the "
             "clock runs at real speed (at 30 the game's own count; BB_PLAY_TIME=0 off)");
    return true;
}
}
