// SPDX-License-Identifier: GPL-3.0-or-later
// Absolution (0.8.3, setting `absolution`, off by default): an NPC the player made hostile by hitting it goes back to
// the quest step it was at, when the player next wakes in the Hunter's Dream. The decisions, without the game
// (unit test: absolution-test). The game side is absolution.cpp; the design is docs/party/absolution.md.
//
// How the game stores it (docs/party/absolution.md has the scripts' shapes): a talking NPC's quest step is one flag
// of a one-hot range of global flags (1000-1999). The map script's "hostile" event waits for hits (three hits by the
// player, or the NPC's HP under a part of its maximum, or the talk script's "attacked by the player" branch), then
// switches the character's team, clears the whole range and sets the range's hostile flag. The earlier step is gone
// from the flags at that moment, so we keep it ourselves:
//
//   Record: while a range has no hostile flag on, the one step flag that is on is remembered; when a hostile flag
//   comes on, that step is written as a "record" flag of our own (kRecordBase + step - 1000: a type-6 global group
//   no script of the game writes; saved with the character, never synced). One record per range at most.
//
//   Absolution: for every range with a hostile flag on and exactly one record: hostile flag off, the recorded step
//   on, the script's trigger flags and side range off, the record off. No record (the NPC turned hostile before
//   this version, or in another player's world): nothing is written, the NPC stays as it is.
//
// What it can never do: the table (party tables section `absolve`, derived from the player's own scripts) holds only
// hostile states whose event waits for hits; a killed NPC's step is its dead step, not a hostile one; a story turn
// is another step (or another script shape) and is not in the table; the step put back is the one the NPC was at,
// so no quest step is gained or lost.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace coop::absolution {

using u32 = std::uint32_t;

constexpr u32 kStateLo = 1000, kStateHi = 1999;
/// Our own record flags: one per NPC step flag, in the type-6 global group of zone 8 (60008000-60008999; the game's
/// data has no writer of 6000xxxx groups, zone 9 is the item ledger's).
constexpr u32 kRecordBase = 60008000;
constexpr u32 RecordFlag(u32 step) { return kRecordBase + (step - kStateLo); }

/// A row of the `absolve` table (party_gamedata.h AbsolveRow, without the game-data header).
struct Row {
    u32 hostile = 0, first = 0, last = 0, entity = 0, trigger = 0, side_first = 0, side_last = 0;
    bool talk = false;
};

/// One hostile state of a range and what its scripts leave behind.
struct Hostile {
    u32 flag = 0;
    std::vector<u32> triggers;                    ///< the flags the hostile events wait on
    std::vector<std::pair<u32, u32>> sides;       ///< ranges the events note the earlier group of steps in
    std::vector<u32> entities;                    ///< the characters (logs, tests)
};
/// One NPC's one-hot step range.
struct Group {
    u32 first = 0, last = 0;
    std::vector<Hostile> hostile;  ///< sorted by flag
    bool IsHostile(u32 flag) const {
        for (const Hostile& h : hostile) {
            if (h.flag == flag) return true;
        }
        return false;
    }
    u32 Bits() const { return last - first + 1; }
};

inline bool RowUsable(const Row& r) {
    return r.first >= kStateLo && r.last <= kStateHi && r.first <= r.hostile && r.hostile <= r.last && r.last - r.first < 32 &&
           (r.side_first == 0 ? r.side_last == 0
                              : (r.side_first >= kStateLo && r.side_last <= kStateHi && r.side_first <= r.side_last &&
                                 r.side_last - r.side_first < 32 && (r.side_last < r.first || r.side_first > r.last)));
}

/// The table's rows merged per range. Rows that do not fit the store (outside 1000-1999, wider than 32 flags, a
/// hostile flag in two different ranges, ranges that overlap) are dropped: nothing is ever decided for them.
inline std::vector<Group> Groups(const std::vector<Row>& rows) {
    std::map<std::pair<u32, u32>, Group> by_range;
    std::map<u32, std::pair<u32, u32>> range_of;
    std::vector<u32> bad;
    for (const Row& r : rows) {
        if (!RowUsable(r)) continue;
        const auto key = std::make_pair(r.first, r.last);
        const auto it = range_of.emplace(r.hostile, key).first;
        if (it->second != key) {
            bad.push_back(r.hostile);
            continue;
        }
        Group& g = by_range[key];
        g.first = r.first;
        g.last = r.last;
        Hostile* h = nullptr;
        for (Hostile& x : g.hostile) {
            if (x.flag == r.hostile) h = &x;
        }
        if (!h) {
            g.hostile.push_back({});
            h = &g.hostile.back();
            h->flag = r.hostile;
        }
        auto add = [](std::vector<u32>* v, u32 x) {
            if (x && std::find(v->begin(), v->end(), x) == v->end()) v->push_back(x);
        };
        add(&h->triggers, r.trigger);
        add(&h->entities, r.entity);
        if (r.side_first) {
            const auto side = std::make_pair(r.side_first, r.side_last);
            if (std::find(h->sides.begin(), h->sides.end(), side) == h->sides.end()) h->sides.push_back(side);
        }
    }
    std::vector<Group> out;
    for (auto& [key, g] : by_range) {
        bool ok = true;
        for (const Hostile& h : g.hostile) ok = ok && std::find(bad.begin(), bad.end(), h.flag) == bad.end();
        for (const Group& o : out) ok = ok && (g.last < o.first || g.first > o.last);  // sorted by first: overlap check
        if (!ok) continue;
        std::sort(g.hostile.begin(), g.hostile.end(), [](const Hostile& a, const Hostile& b) { return a.flag < b.flag; });
        out.push_back(std::move(g));
    }
    return out;
}

struct Write {
    u32 id = 0;
    bool on = false;
    bool operator==(const Write& o) const { return id == o.id && on == o.on; }
};

/// What is known of one range between two looks.
struct Memory {
    u32 last_step = 0;  ///< the step flag that was on the last time no hostile flag was (0: none seen)
};

/// Masks: bit i = flag `first + i` of the range (`steps`), resp. its record flag (`records`).
inline u32 MaskBit(const Group& g, u32 flag) { return flag >= g.first && flag <= g.last ? 1u << (flag - g.first) : 0u; }
inline u32 HostileMask(const Group& g) {
    u32 m = 0;
    for (const Hostile& h : g.hostile) m |= MaskBit(g, h.flag);
    return m;
}
inline int Popcount(u32 v) {
    int n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}
inline u32 LowestFlag(const Group& g, u32 mask) {
    for (u32 i = 0; i < g.Bits(); ++i) {
        if (mask & (1u << i)) return g.first + i;
    }
    return 0;
}

/// The recorder, one look at a range. Returns the record flags to write (the caller writes them into the own save).
///  * no hostile flag on: the one step that is on is remembered (none or several: the memory is dropped, a script is
///    mid-change); records left over in the range (the NPC died hostile, or the step was set by something else) go.
///  * a hostile flag on, no record yet, a remembered step: the record is written. A record already there is kept
///    (it was made when the NPC turned; later looks must not replace it).
inline std::vector<Write> Observe(const Group& g, u32 steps, u32 records, Memory* mem) {
    std::vector<Write> out;
    const u32 hostile = HostileMask(g);
    if (!(steps & hostile)) {
        const u32 others = steps & ~hostile;
        mem->last_step = Popcount(others) == 1 ? LowestFlag(g, others) : 0;
        for (u32 i = 0; i < g.Bits(); ++i) {
            if (records & (1u << i)) out.push_back({RecordFlag(g.first + i), false});
        }
        return out;
    }
    if (!records && mem->last_step && !g.IsHostile(mem->last_step)) {
        out.push_back({RecordFlag(mem->last_step), true});
    }
    return out;
}

enum class Verdict : std::uint8_t {
    NotHostile,   ///< no hostile flag on: nothing to do
    Absolve,      ///< the writes put the recorded step back
    NoRecord,     ///< hostile, but we never saw the step before it (older save, another player's world)
    Unclear,      ///< several hostile / step flags or several records at once: left alone
};

struct Decision {
    Verdict verdict = Verdict::NotHostile;
    u32 hostile = 0, step = 0;   ///< the hostile flag found on / the step put back
    std::vector<Write> writes;   ///< in order; the caller skips the ones already true
};

/// What Absolution does with one range now.
inline Decision Decide(const Group& g, u32 steps, u32 records) {
    Decision d;
    const u32 hostile = HostileMask(g);
    const u32 on = steps & hostile;
    if (!on) return d;
    d.hostile = LowestFlag(g, on);
    if (Popcount(on) != 1 || (steps & ~hostile) || Popcount(records) > 1 || (records & hostile)) {
        d.verdict = Verdict::Unclear;
        return d;
    }
    if (!records) {
        d.verdict = Verdict::NoRecord;
        return d;
    }
    d.step = LowestFlag(g, records);
    d.verdict = Verdict::Absolve;
    d.writes.push_back({d.hostile, false});
    d.writes.push_back({d.step, true});
    for (const Hostile& h : g.hostile) {
        if (h.flag != d.hostile) continue;
        for (const u32 t : h.triggers) d.writes.push_back({t, false});
        for (const auto& [a, b] : h.sides) {
            for (u32 f = a; f <= b; ++f) d.writes.push_back({f, false});
        }
    }
    d.writes.push_back({RecordFlag(d.step), false});
    return d;
}

/// When Absolution runs: the setting is on, the player's own world is up (a summoned guest's flags are the host's
/// world: its own NPCs are forgiven when it is next in its own world), and this is the first steady frame after
/// waking in the Hunter's Dream.
struct TriggerView {
    bool enabled = false, world_up = false, loading = false, in_dream = false, own_world = false, tables = false;
};
struct TriggerState {
    bool was_in_dream = false;  ///< the last steady frame was in the Dream
    bool armed = false;         ///< this waking has not been handled yet
};
/// Once per frame. True on the frame Absolution should run: at most once per waking in the Dream (every loading
/// screen that ends there is a waking); a stay that began with the setting off, the tables not ready or in another
/// player's world runs it as soon as all three hold.
inline bool TriggerNow(const TriggerView& v, TriggerState* st) {
    if (v.loading) st->was_in_dream = false;  // the next steady frame in the Dream is a new waking
    if (!v.world_up || v.loading) return false;
    if (!v.in_dream) {
        st->was_in_dream = false;
        st->armed = false;
        return false;
    }
    if (!st->was_in_dream) {
        st->was_in_dream = true;
        st->armed = true;
    }
    if (!st->armed || !v.enabled || !v.own_world || !v.tables) return false;
    st->armed = false;
    return true;
}

}  // namespace coop::absolution
