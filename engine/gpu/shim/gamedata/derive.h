// SPDX-License-Identifier: GPL-3.0-or-later
// The party game-data tables derived from the player's own game files (docs/party/gamedata.md). The same
// derivation the Python tools of scripts/partydata did (kept there as the test oracle), in C++.
#pragma once

#include "events.h"
#include "param.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace coop::gamedata {

using Row = std::vector<std::string>;
using Sections = std::map<std::string, std::vector<Row>>;  // section name -> rows of fields (as the cache text)

struct FileEvents {
    std::string stem;  // file name up to the first '.'
    std::vector<bbdata::EventRec> recs;
};

struct ParamSet {
    bbdata::ParamTable item_lot, goods, weapon, protector, return_point, shop;
};

enum class Cat : std::uint8_t {
    none, boss_defeated, boss_area, lamp_unlocked, shortcut_door, npc_quest, item_lot_picked, key_event,
    cutscene_seen, world_state, session_runtime, never_sync, time_of_day, covenant_outcome
};

/// One row of the category table: {first, last, category, note}.
struct FlagCatRow {
    std::int64_t lo, hi;
    Cat cat;
    std::string note;
};
const char* CatName(Cat c);

/// The event flag category table of the game (first match wins: covenant rows, overrides, the rows the scripts
/// and params give, the global and per-map defaults).
class FlagCategories {
public:
    FlagCategories(const std::vector<FileEvents>& events, const ParamSet& params);
    /// Cat::none when no row covers the flag.
    Cat Lookup(std::int64_t flag) const;
    /// The flags the scripts and params file under `cat` that the table also files there (nothing before them).
    std::vector<std::int64_t> FlagsOf(Cat cat) const;
    /// The whole ordered table (the flagRows section).
    std::vector<FlagCatRow> Rows() const;

private:
    struct Spec {
        Cat cat;
        std::string note;
        int prio;
    };
    std::map<std::int64_t, Spec> spec_;
};

/// itemLotFlag, itemLedger, itemAwardSpot, itemUnshared, itemSharedTreasure, itemBossDrop, itemRequireShared,
/// itemPerPlayer, itemKillAward.
Sections DeriveItems(const ParamSet& params, const std::vector<FileEvents>& events, const FlagCategories& cats);
/// lamps: every world lamp (lit flag 7AAB02nn of the lamp_unlocked rows, areas below 40, not the chalice area 29)
/// as {AAB, n, headstone group, order}, in the order the Hunter's Dream headstones list them.
Sections DeriveLamps(const FlagCategories& cats);
/// hostOnlyEvents: the id of every event whose name (EMELD) is a boss's HP-driven phase change ("ヒートアップ").
Sections DeriveHostOnlyEvents(const std::vector<FileEvents>& events);
/// bossGates {guest-entry event, host-entered flag, guest-entered flag, boss flag, intro flag, fog entity, landing
/// event or 0} and gateRules {boss-defeat event, area gate flag, second boss event or 0} (derive_worldact.cpp).
Sections DeriveWorldAct(const std::vector<FileEvents>& events);
/// bossEntities {entity, 1 for a chalice dungeon boss}: every entity an event gives the boss-doping SpEffect 7500 or
/// 7501 (2004[8]). `chalice`: the area 29 events expanded with the calls the dungeon maps make into them.
Sections DeriveBossEntities(const std::vector<FileEvents>& events, const std::vector<bbdata::EventRec>& chalice);
/// shopGates {gate flag, weapon id}: the Messenger shop's per-player weapon gates (derive_shop.cpp).
Sections DeriveShopGates(const ParamSet& params, const std::vector<FileEvents>& events);
/// startWeapons {stock flag, weapon id}: the weapons the Dream messengers' rows sell behind the starting-weapon stock
/// flags 72101000 / 72101011 (derive_shop.cpp); a row that is not there is not in the section.
Sections DeriveStartWeapons(const ParamSet& params);
/// bossArenas {boss character entity, x, y, z} and firstFightSpots {intro event, x, y, z, chained, scene}
/// (derive_spots.cpp): places in the boss arenas read from the MSBs for the gates of `worldact` (bossGates).
Sections DeriveSpots(const std::vector<FileEvents>& events, const Sections& worldact, const std::string& msb_dir, unsigned threads);
Sections DeriveProgressIds(const FlagCategories& cats, const std::vector<FileEvents>& events);
/// flagRows.
Sections DeriveFlagRows(const FlagCategories& cats);
/// warperRight, warperLeft, warperArmor.
Sections DeriveWarper(const ParamSet& params);

/// absolve {hostile state flag, state range first, last, character entity, trigger flag or 0, side range first, last
/// (0 0: none), kind hp / talk}: the NPC quest states that mean "hostile because the player hit it"
/// (derive_absolve.cpp). `attacked(map script stem, flag)`: the map's talk script sets `flag` when the player
/// attacks the speaker (TalkFileSetsOnAttack); without it no talk row is made.
using TalkAttackFn = std::function<bool(const std::string& stem, std::int64_t flag)>;
Sections DeriveAbsolve(const std::vector<FileEvents>& events, const TalkAttackFn& attacked);
/// One talk script (ESD): a state whose entry commands carry `flag` is entered on the talk test "attacked by the
/// player". False for any layout that is not Bloodborne's.
bool TalkSetsOnAttack(bbdata::Span esd, std::int64_t flag);
/// The same over every script of `<talk_dir>/<stem>.talkesdbnd.dcx`; false when the file is absent or unreadable.
bool TalkFileSetsOnAttack(const std::string& talk_dir, const std::string& stem, std::int64_t flag);

/// Text of a float with `digits` decimals, correctly rounded (what Python's "%.Nf" prints).
std::string FixedText(double v, int digits);

}  // namespace coop::gamedata
