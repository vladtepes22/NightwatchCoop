// SPDX-License-Identifier: GPL-2.0-or-later
// PipelineCache::FillPermutations decisions (permutation_fill_rules.h).
#include <cassert>
#include <cstdio>
#include <vector>
#include "gpu/shadps4/video_core/renderer_vulkan/permutation_fill_rules.h"

using namespace Vulkan::PermutationFill;

// The scan of one program: `slots` = loaded flags of its permutation slots, `records` = which
// indices have a cache record. Returns the indices it takes in.
static std::vector<std::size_t> Scan(const std::vector<bool>& slots, const std::vector<bool>& records) {
    std::vector<std::size_t> taken;
    for (std::size_t idx = 0;; ++idx) {
        const bool loaded = idx < slots.size() && slots[idx];
        const Step step = Next(idx, slots.size(), loaded);
        if (step == Step::Stop) {
            break;
        }
        if (step == Step::Skip) {
            continue;
        }
        if (idx >= records.size() || !records[idx]) {
            if (StopOnMissing(idx, slots.size())) {
                break;
            }
            continue;
        }
        taken.push_back(idx);
    }
    return taken;
}

int main() {
    // Switch.
    assert(Enabled(nullptr));
    assert(Enabled(""));
    assert(Enabled("1"));
    assert(!Enabled("0"));

    // Steps.
    assert(Next(0, 2, true) == Step::Skip);
    assert(Next(1, 2, false) == Step::Look);
    assert(Next(2, 2, false) == Step::Look);
    assert(Next(MaxIndex, MaxIndex + 1, false) == Step::Stop);
    assert(!StopOnMissing(1, 2));
    assert(StopOnMissing(2, 2));

    // Holes inside the slots are filled, records past the last slot taken in, the scan ends at
    // the first missing record past the slots.
    assert((Scan({true, false, true}, {true, true, true, true, true, false, true}) ==
            std::vector<std::size_t>{1, 3, 4}));
    // A hole without a record does not end the scan.
    assert((Scan({true, false, false, true}, {true, false, true, true, true}) ==
            std::vector<std::size_t>{2, 4}));
    // Nothing more cached: nothing taken.
    assert(Scan({true}, {true}).empty());
    // Program with no slots (never happens for a loaded one) still ends.
    assert(Scan({}, {}).empty());

    // Kept permutations.
    assert(Keep(false, false, false, false));
    assert(!Keep(true, false, false, true));
    assert(Keep(true, false, true, false));
    assert(!Keep(true, true, true, false));
    assert(Keep(true, true, true, true));

    std::puts("permutation-fill-test: ok");
    return 0;
}
