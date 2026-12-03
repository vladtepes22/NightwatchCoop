// SPDX-License-Identifier: GPL-3.0-or-later
// BB_MAIN_CORE: the fast core picked for the game's main thread (gpu/shim/bbport_main_core_rules.h).
#include <cstdio>
#include <cstring>

#include "bbport_main_core_rules.h"

namespace {
using BbMainCore::Choose;
using BbMainCore::CpuSet;

int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Ryzen AI 7 350 as Windows reports it (2026-12-03): 8 cores with 2 threads each, Zen 5 (class 1)
// and Zen 5c (class 0) interleaved, ids 256..271.
std::vector<CpuSet> Strix() {
    std::vector<CpuSet> sets;
    for (std::uint8_t lp = 0; lp < 16; ++lp) {
        const std::uint8_t core = lp & ~1u;
        sets.push_back({.id = 256u + lp, .group = 0, .logical = lp, .core = core,
                        .efficiency = static_cast<std::uint8_t>((core / 2) % 2 == 0 ? 1 : 0)});
    }
    return sets;
}
} // namespace

int main() {
    {
        const auto pick = Choose(Strix());
        Check(pick.ok, "two core types: picked");
        Check(pick.core == 4, "not the core of logical processor 0, the lowest fast one after it");
        Check(pick.efficiency == 1 && pick.classes == 2 && pick.fast_cores == 4, "classes counted");
        Check(pick.main_ids == std::vector<std::uint32_t>{260, 261}, "both SMT siblings for main");
        Check(pick.other_ids.size() == 14, "the rest for the others");
        for (const auto id : pick.other_ids) {
            Check(id != 260 && id != 261, "main's core not in the others");
        }
    }
    {
        auto sets = Strix();
        for (auto& s : sets) {
            s.efficiency = 0;
        }
        const auto pick = Choose(sets);
        Check(!pick.ok && std::strcmp(pick.reason, "one core type") == 0, "one core type: nothing");
        Check(pick.main_ids.empty() && pick.other_ids.empty(), "one core type: no sets");
    }
    {
        auto sets = Strix();
        sets[15].group = 1;
        const auto pick = Choose(sets);
        Check(!pick.ok && std::strcmp(pick.reason, "more than one processor group") == 0, "groups: nothing");
    }
    {
        auto sets = Strix();
        for (auto& s : sets) {
            s.allowed = s.core == 0 || s.core == 2; // affinity: one fast and one slow core
        }
        const auto pick = Choose(sets);
        Check(pick.ok && pick.core == 0, "only the boot core is fast: taken");
        Check(pick.other_ids == std::vector<std::uint32_t>{258, 259}, "affinity respected");
    }
    {
        auto sets = Strix();
        for (auto& s : sets) {
            s.allowed = s.core == 0 || s.logical == 2;
        }
        const auto pick = Choose(sets);
        Check(!pick.ok && std::strcmp(pick.reason, "too few logical processors") == 0, "too few: nothing");
    }
    {
        auto sets = Strix();
        sets[8].scheduling = sets[9].scheduling = 3; // core 8 preferred by the scheduling class
        const auto pick = Choose(sets);
        Check(pick.ok && pick.core == 8, "highest scheduling class first");
    }
    Check(!Choose({}).ok, "no sets: nothing");
    if (failures == 0) {
        std::printf("main-core-rules-test: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
