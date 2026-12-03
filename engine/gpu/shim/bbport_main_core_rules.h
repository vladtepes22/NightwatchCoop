// SPDX-License-Identifier: GPL-3.0-or-later
// bbport: BB_MAIN_CORE. The game's main thread is the one thread near a full core in the
// CPU-bound places (lumenwood-garden, 2026-12-03: main 86-89%, game code 69% of its samples). On
// CPUs with two core types (Ryzen AI 300: Zen 5 and Zen 5c, interleaved) Windows may run it on a
// slow core or beside a spinning helper on the same core. This picks one fast core for it and the
// rest for the helpers (GPU command thread, stage B, lookahead, presenter). Pure logic, no Windows
// types: bbport_platform.cpp fills the table from GetSystemCpuSetInformation.
#pragma once

#include <cstdint>
#include <vector>

namespace BbMainCore {

struct CpuSet {
    std::uint32_t id = 0;         ///< CPU set id (SetThreadSelectedCpuSets)
    std::uint16_t group = 0;      ///< processor group
    std::uint8_t logical = 0;     ///< logical processor index within the group
    std::uint8_t core = 0;        ///< core index (SMT siblings share it)
    std::uint8_t efficiency = 0;  ///< higher = faster core
    std::uint8_t scheduling = 0;  ///< scheduling class (higher = preferred)
    bool allowed = true;          ///< in the process affinity mask
};

struct Pick {
    bool ok = false;
    const char* reason = "";            ///< why nothing was picked (ok == false)
    std::uint16_t group = 0;
    std::uint8_t core = 0;
    std::uint8_t efficiency = 0;
    std::uint32_t fast_cores = 0;        ///< cores of the fastest class
    std::uint32_t classes = 0;           ///< efficiency classes seen
    std::vector<std::uint32_t> main_ids;   ///< the chosen core's logical processors
    std::vector<std::uint32_t> other_ids;  ///< every other allowed logical processor
};

/// One fast core for the main thread: of the allowed CPU sets, the highest efficiency class, then
/// the highest scheduling class, not the core of logical processor 0 of group 0 when another
/// qualifies (interrupts and DPCs land there), then the lowest core index. Nothing when the CPU
/// has one efficiency class (no slow cores to avoid), when the sets span processor groups (more
/// than 64 logical processors: a thread's selected sets stay in one group), or when the other
/// cores would be left with fewer than 2 logical processors.
inline Pick Choose(const std::vector<CpuSet>& sets) {
    Pick pick;
    std::vector<const CpuSet*> usable;
    for (const auto& s : sets) {
        if (s.allowed) {
            usable.push_back(&s);
        }
    }
    if (usable.empty()) {
        pick.reason = "no CPU sets";
        return pick;
    }
    std::uint32_t seen = 0; // efficiency classes as bits (0..31)
    bool groups = false;
    for (const auto* s : usable) {
        seen |= 1u << (s->efficiency & 31);
        groups |= s->group != usable.front()->group;
    }
    pick.classes = static_cast<std::uint32_t>(__builtin_popcount(seen));
    if (groups) {
        pick.reason = "more than one processor group";
        return pick;
    }
    if (pick.classes < 2) {
        pick.reason = "one core type";
        return pick;
    }
    const std::uint8_t top = static_cast<std::uint8_t>(31 - __builtin_clz(seen));
    std::uint8_t best_sched = 0;
    for (const auto* s : usable) {
        if (s->efficiency == top && s->scheduling > best_sched) {
            best_sched = s->scheduling;
        }
    }
    const auto boot_core = [&](std::uint8_t core) {
        for (const auto* s : usable) {
            if (s->core == core && s->group == 0 && s->logical == 0) {
                return true;
            }
        }
        return false;
    };
    std::vector<std::uint8_t> candidates;
    for (const auto* s : usable) {
        if (s->efficiency != top || s->scheduling != best_sched) {
            continue;
        }
        bool known = false;
        for (const auto c : candidates) {
            known |= c == s->core;
        }
        if (!known) {
            candidates.push_back(s->core);
        }
    }
    for (const auto* s : usable) {
        if (s->efficiency == top) {
            bool counted = false;
            for (const auto* t : usable) {
                if (t == s) {
                    break;
                }
                counted |= t->efficiency == top && t->core == s->core;
            }
            pick.fast_cores += counted ? 0 : 1;
        }
    }
    int chosen = -1;
    for (const bool skip_boot : {true, false}) {
        for (const auto c : candidates) {
            if (skip_boot && boot_core(c)) {
                continue;
            }
            if (chosen < 0 || c < chosen) {
                chosen = c;
            }
        }
        if (chosen >= 0) {
            break;
        }
    }
    pick.group = usable.front()->group;
    pick.core = static_cast<std::uint8_t>(chosen);
    pick.efficiency = top;
    for (const auto* s : usable) {
        (s->core == pick.core ? pick.main_ids : pick.other_ids).push_back(s->id);
    }
    if (pick.other_ids.size() < 2) {
        pick.main_ids.clear();
        pick.other_ids.clear();
        pick.reason = "too few logical processors";
        return pick;
    }
    pick.ok = true;
    return pick;
}

} // namespace BbMainCore
