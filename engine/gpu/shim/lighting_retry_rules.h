// SPDX-License-Identifier: GPL-2.0-or-later
// Retry rule for the lighting passes (point / lamp shadows, contact shadows): a transient failure (no video
// memory this frame, a proxy target that cannot be used yet) skips that frame and the pass tries again on the
// next one; it gives up for the session only after kLimit failures in a row. The pass is stateless here:
// the pass owns a State and asks Fail() / Ok(). Idea from Lantern a4b92fcc6 (volumetric and traced shadows
// skip the frame and stay on); the bounded give-up is ours.
#pragma once
#include <cstdint>

namespace BbLightingRetry {

inline constexpr std::uint32_t kLimit = 120;

struct State {
    std::uint32_t consecutive = 0;
    std::uint64_t skipped = 0;
};

enum class Verdict { Skip, SkipAndLog, GiveUp };

/// One transient failure. SkipAndLog on the first of a run (log once), GiveUp when kLimit in a row are reached.
constexpr Verdict Fail(State& s) {
    ++s.skipped;
    ++s.consecutive;
    if (s.consecutive >= kLimit) {
        return Verdict::GiveUp;
    }
    return s.consecutive == 1 ? Verdict::SkipAndLog : Verdict::Skip;
}

/// The frame went through: the run of failures ends.
constexpr void Ok(State& s) {
    s.consecutive = 0;
}

} // namespace BbLightingRetry
