// SPDX-License-Identifier: GPL-3.0-or-later
// The arena guard's pure rule (visy 231a0965f, his bbport_stability_logic.h; our tree has no bbport_stability, the
// sites are in bbport_crash_guards.cpp). Unit test: tests/test_crash_guards.cpp.
#pragma once

#include <cstdint>

namespace BbStability {

/// BB_ARENA_FAIL_TEST=N: the n-th pass (0-based) through the guarded allocation is made to fail
/// when it is the N-th of its group.
inline bool FailTestHit(std::uint64_t n, std::uint64_t every) {
    return every != 0 && n % every == every - 1;
}

} // namespace BbStability
