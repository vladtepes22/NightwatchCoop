// SPDX-License-Identifier: GPL-3.0-or-later
// The crash guards' pure rules (gpu/shim/bbport_scaleform_logic.h, bbport_fmod_logic.h): visy's
// test_stability_guards.cpp, run here (his runs it from test_stability_logic.cpp, which our tree does not have).
// ninja -C out/gpu crash-guards-test && out/gpu/crash-guards-test.exe
#include "bbport_facegen_logic.h"

#include <cstdio>

int RunGuardTests(); // tests/test_stability_guards.cpp

// BB_FACEGEN_LOCK (visy 0.8.3 85df63489, his test_stability_logic.cpp): the face job removal's try-lock call becomes
// the waiting lock's call.
static int FaceGenLockTests() {
    using namespace BbStability;
    int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
    const unsigned char stock[5] = {0xe8, 0x5a, 0x36, 0x83, 0x00}; // call +0x207ef80 from +0x184b921
    const unsigned char other[5] = {0xe8, 0x5a, 0x36, 0x83, 0x01}, not_call[5] = {0xe9, 0x5a, 0x36, 0x83, 0x00};
    unsigned char ours[5] = {};
    FaceGenLockCall(ours);
    CHECK(CallTarget(stock, kFaceGenTryCall) == kFaceGenTryLock);
    CHECK(FaceGenLockBytes(stock) == FaceGenLockState::Unpatched);
    CHECK(FaceGenLockBytes(ours) == FaceGenLockState::Patched);
    CHECK(FaceGenLockBytes(other) == FaceGenLockState::Mismatch);
    CHECK(FaceGenLockBytes(not_call) == FaceGenLockState::Mismatch && CallTarget(not_call, kFaceGenTryCall) == 0);
    CHECK(ours[0] == 0xe8 && ours[1] == 0x6a && ours[2] == 0x35 && ours[3] == 0x83 && ours[4] == 0x00);
    CHECK(CallTarget(ours, kFaceGenTryCall) == kFaceGenLock);
    // The other job kind's removal already waits: its call (at +0x184b4e8) has the same target.
    const unsigned char sibling[5] = {0xe8, 0xa3, 0x39, 0x83, 0x00};
    CHECK(CallTarget(sibling, 0x184b4e8) == kFaceGenLock);
#undef CHECK
    return failures;
}

int main() {
    const int failures = RunGuardTests() + FaceGenLockTests();
    std::printf("crash-guards-test: %s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
