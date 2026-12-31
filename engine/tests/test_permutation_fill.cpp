// SPDX-License-Identifier: GPL-2.0-or-later
// PipelineCache::FillPermutations decisions (permutation_fill_rules.h) and the warm-up after a crash (warmup_guard_rules.h).
#include <cassert>
#include <cstdio>
#include <vector>
#include "gpu/shadps4/video_core/renderer_vulkan/permutation_fill_rules.h"
#include "gpu/shadps4/video_core/renderer_vulkan/warmup_guard_rules.h"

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

    // After a start that ended in the warm-up: one thread, then off; another driver or build starts over.
    using Vulkan::WarmupGuard::Next;
    using Vulkan::WarmupGuard::Text;
    const std::string id = "driver 1, engine built today", other = "driver 2, engine built today";
    assert(!Next("", id, false).OneThread() && !Next("", id, false).Off());
    const auto once = Next("", id, true);
    assert(once.OneThread() && !once.Off());
    assert(Next(Text(once, id), id, false).ended == 1); // the starts after it stay on one thread
    assert(Next(Text(once, id), id, true).Off());
    assert(Next(Text(Next(Text(once, id), id, true), id), id, false).Off());
    assert(!Next(Text(once, id), other, false).OneThread());
    assert(Next(Text(Next(Text(once, id), id, true), id), other, true).ended == 1);
    assert(Next(id + "\r\n1 \r\n", id, false).ended == 1);
    assert(Next(id + "\n", id, false).Off()); // no count

    std::puts("permutation-fill-test: ok");
    return 0;
}
