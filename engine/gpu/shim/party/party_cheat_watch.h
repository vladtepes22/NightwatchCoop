// SPDX-License-Identifier: GPL-3.0-or-later
// Cheat watch, report only: what the host can tell from a member's vitals that no unmodified game shows.
//
// The idea, the limits and the wording come from the Yharnam Together team's cheat watch (server/coop/cheat_watch.h,
// shadNet project, GPL-2.0-or-later), which looks at a whole character sheet through its server. A peer-to-peer host
// receives much less: the vitals (HP, stamina, level), so only what they can show is judged here. It never refuses,
// kicks or bans anybody: the host's log says what was seen, once per kind and member. It is off by default: bbport.ini
// party_cheat_watch (System menu / launcher), env BB_PARTY_CHEAT_WATCH=1/0 over it.
//
// Pure (no network, no game), unit-tested in tests/test_party_cheat_watch.cpp.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "party_link.h"

namespace party {

// The game's limits (1.09).
constexpr int kCheatLevelMax = 544;       // all six attributes at 99 (every origin's level is the attributes' sum less 50)
constexpr std::uint32_t kCheatHpMax = 5000;       // beyond any Vitality 99 character with every HP rune and gem
constexpr std::uint16_t kCheatStaminaMax = 2000;  // beyond any Endurance 99 character with every stamina rune

enum class Suspicion { Info, Likely, Certain };

struct CheatFinding {
    std::string kind;  // a short key: one finding of a kind per member
    Suspicion level = Suspicion::Likely;
    std::string text;  // what was seen, for the log
};

inline const char* SuspicionName(Suspicion s) {
    switch (s) {
    case Suspicion::Info: return "info";
    case Suspicion::Likely: return "likely";
    case Suspicion::Certain: return "suspected";  // a bad read of the vitals is possible too
    }
    return "?";
}

// The findings in one vitals entry of a member (its level / max HP / max stamina past what the game allows). `said`
// holds the kinds already reported for this member: a kind is returned once.
inline std::vector<CheatFinding> JudgeVitals(const MemberVitals& v, std::set<std::string>* said) {
    std::vector<CheatFinding> out;
    auto add = [&](const char* kind, Suspicion level, std::string text) {
        if (said && !said->insert(kind).second) return;
        out.push_back({kind, level, std::move(text)});
    };
    if (v.level > kCheatLevelMax)
        add("level", Suspicion::Certain,
            "Blood Echoes level " + std::to_string(v.level) + " is past the game's limit of " + std::to_string(kCheatLevelMax));
    if (v.max_hp > kCheatHpMax)
        add("max_hp", Suspicion::Certain,
            "max HP " + std::to_string(v.max_hp) + " is past anything the game gives (" + std::to_string(kCheatHpMax) + ")");
    if (v.max_stamina > kCheatStaminaMax)
        add("max_stamina", Suspicion::Likely,
            "max stamina " + std::to_string(v.max_stamina) + " is past anything the game gives (" +
                std::to_string(kCheatStaminaMax) + ")");
    return out;
}

}  // namespace party
