// SPDX-License-Identifier: GPL-3.0-or-later
// The FaceGenMan lock's pure rule (visy 0.8.3 85df63489, his bbport_stability_logic.h; our tree has no
// bbport_stability, the site is in bbport_crash_guards.cpp). Unit test: tests/test_crash_guards.cpp.
#pragma once

#include <cstdint>

namespace BbStability {

// ---------------------------------------------------------------------------------------------
// BB_FACEGEN_LOCK: FaceGenMan's removal of a face job (0x184B740) only TRIES the worker's list lock
// (call 0x207EF80 at 0x184B921); the removal of the other job kind (0x184B3D0, call at 0x184B4E8)
// waits for it (0x207EE90). The fix makes the first wait too: the same call, the other target.
// ---------------------------------------------------------------------------------------------
constexpr std::uint64_t kFaceGenTryCall = 0x184B921, kFaceGenTryLock = 0x207EF80, kFaceGenLock = 0x207EE90;
enum class FaceGenLockState { Unpatched, Patched, Mismatch };

/// The target (guest offset) of the 5-byte `call rel32` whose bytes are `at`, placed at guest
/// offset `site`; 0 when it is not a call.
inline std::uint64_t CallTarget(const unsigned char* at, std::uint64_t site) {
    if (at[0] != 0xe8) {
        return 0;
    }
    const std::uint32_t rel = std::uint32_t(at[1]) | std::uint32_t(at[2]) << 8 | std::uint32_t(at[3]) << 16 |
                              std::uint32_t(at[4]) << 24;
    return site + 5 + std::uint64_t(std::int64_t(std::int32_t(rel)));
}

/// What the five bytes at kFaceGenTryCall are: the game's try, our wait, or something else.
inline FaceGenLockState FaceGenLockBytes(const unsigned char* at) {
    const std::uint64_t target = CallTarget(at, kFaceGenTryCall);
    return target == kFaceGenTryLock ? FaceGenLockState::Unpatched
           : target == kFaceGenLock  ? FaceGenLockState::Patched
                                     : FaceGenLockState::Mismatch;
}

/// Writes `call kFaceGenLock` for the site into `out` (5 bytes).
inline void FaceGenLockCall(unsigned char* out) {
    const std::uint32_t rel = std::uint32_t(kFaceGenLock - (kFaceGenTryCall + 5));
    out[0] = 0xe8;
    out[1] = static_cast<unsigned char>(rel);
    out[2] = static_cast<unsigned char>(rel >> 8);
    out[3] = static_cast<unsigned char>(rel >> 16);
    out[4] = static_cast<unsigned char>(rel >> 24);
}

} // namespace BbStability
