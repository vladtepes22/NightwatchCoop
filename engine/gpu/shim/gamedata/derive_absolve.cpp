// SPDX-License-Identifier: GPL-3.0-or-later
// Absolution (party/absolution_rules.h): which NPC quest states mean "hostile because the player hit it", read
// from the event and talk scripts of the player's own game. Nothing here names an NPC: a row is what a script does.
//
// A talking NPC's quest step is one flag of a one-hot range of global flags (20 per NPC in 1000-1999). The map
// script turns the NPC against the player in an event of one of two shapes (the section's `kind`):
//
//  * hp: the event waits for `flag T on OR HP ratio of the character below a threshold under 1` (4[2], one OR
//    group with the 3[0] of T; T is the flag a counter event sets after three 3[23] hits by the player), then
//    switches the character's team (2004[2]), clears the whole state range (2003[22] ... 0) and sets one flag of
//    it (2003[2] ... 1): the hostile state. The step the NPC was at is lost at that moment.
//  * talk: the event waits for one talk flag T alone (7xxxxxxx), then does the same writes; before them it may note
//    in a second range which group of steps the NPC was at (the `side` range, cleared first). T counts only when
//    the map's talk script sets it in the state it enters on the talk test "attacked by the player" (test 9).
//
// Hostility of any other shape (a region entered, a quest flag, a boss killed, a scene) gives no row: story turns
// are never in the table.
#include "derive.h"

#include "container.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace coop::gamedata {
namespace {

constexpr std::int64_t kStateLo = 1000, kStateHi = 1999, kTalkFlagLo = 70000000;

float FloatOf(std::int64_t bits) {
    const std::uint32_t u = static_cast<std::uint32_t>(bits);
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

struct AbsolveRow {
    std::int64_t hostile = 0, first = 0, last = 0, entity = 0, trigger = 0, side_first = 0, side_last = 0;
    const char* kind = "hp";
};

// The writes: the last flag set to 1 is the hostile state, inside the last range cleared before it.
bool Writes(const bbdata::EventRec& r, AbsolveRow* out) {
    int h = -1;
    for (int i = static_cast<int>(r.ops.size()) - 1; i >= 0 && h < 0; --i) {
        const bbdata::Op& o = r.ops[static_cast<std::size_t>(i)];
        if (o.op == bbdata::FlagOp::Set && o.StateIs(1) && o.first == o.last) h = i;
    }
    if (h < 0) return false;
    const std::int64_t flag = r.ops[static_cast<std::size_t>(h)].first;
    int range = -1;
    for (int i = h - 1; i >= 0 && range < 0; --i) {
        const bbdata::Op& o = r.ops[static_cast<std::size_t>(i)];
        if (o.op == bbdata::FlagOp::Batch && o.StateIs(0) && o.first <= flag && flag <= o.last) range = i;
    }
    if (range < 0) return false;
    const bbdata::Op& st = r.ops[static_cast<std::size_t>(range)];
    if (st.first < kStateLo || st.last > kStateHi || st.last - st.first >= 32) return false;
    out->hostile = flag;
    out->first = st.first;
    out->last = st.last;
    // every other write must be a flag turned off, or a flag of one earlier cleared range (the side note)
    for (int i = 0; i < static_cast<int>(r.ops.size()); ++i) {
        if (i == h || i == range) continue;
        const bbdata::Op& o = r.ops[static_cast<std::size_t>(i)];
        if (o.op == bbdata::FlagOp::Set && o.StateIs(0)) continue;
        if (o.op == bbdata::FlagOp::Batch && o.StateIs(0) && i < range && o.first >= kStateLo && o.last <= kStateHi &&
            (o.last < st.first || o.first > st.last) && !out->side_first) {
            out->side_first = o.first;
            out->side_last = o.last;
            continue;
        }
        if (o.op == bbdata::FlagOp::Set && o.StateIs(1) && out->side_first && o.first >= out->side_first && o.last <= out->side_last) continue;
        return false;
    }
    return true;
}

bool Classify(const bbdata::EventRec& r, const std::string& stem, const TalkAttackFn& attacked, AbsolveRow* out) {
    AbsolveRow row;
    if (!Writes(r, &row)) return false;
    std::int64_t team_entity = 0;
    int teams = 0, hp = 0, flags = 0;
    std::int64_t hp_entity = 0, hp_group = 0, flag = 0, flag_group = 0;
    for (const bbdata::Cond& c : r.conds) {
        if (c.bank == 2004 && c.id == 2 && c.v.size() >= 2) {
            ++teams;
            team_entity = c.v[0];
        } else if (c.bank == 4 && c.id == 2 && c.v.size() >= 4) {
            const float ratio = FloatOf(c.v[3]);
            if ((c.v[2] == 3 || c.v[2] == 5) && ratio > 0.0f && ratio < 1.0f) {  // below / at most a part of its HP
                ++hp;
                hp_entity = c.v[1];
                hp_group = c.v[0];
            }
        } else if (c.bank == 3 && c.id == 0 && c.v.size() >= 4) {
            ++flags;
            flag = c.v[3];
            flag_group = c.v[0];
            if (c.v[1] != 1) return false;  // a wait for a flag being off: not this shape
        } else if (c.bank == 3 && c.id == 23) {
            return false;  // the hit itself is another event's (the counter); mixed events are story events
        }
    }
    if (teams != 1 || team_entity <= 0 || flags > 1) return false;
    row.entity = team_entity;
    if (hp == 1) {
        if (hp_entity != team_entity || hp_group >= 0) return false;  // the wait is an OR group
        if (flags == 1 && flag_group != hp_group) return false;
        row.trigger = flags == 1 ? flag : 0;
        row.kind = "hp";
        if (row.side_first) return false;
    } else if (hp == 0 && flags == 1 && flag >= kTalkFlagLo) {
        if (!attacked || !attacked(stem, flag)) return false;
        row.trigger = flag;
        row.kind = "talk";
    } else {
        return false;
    }
    *out = row;
    return true;
}

}  // namespace

bool TalkSetsOnAttack(bbdata::Span esd, std::int64_t flag) {
    // ESD ("fsSL", the 64-bit layout of Bloodborne's talk scripts): a header of 32-bit fields, then from 0x6c the
    // state machine table, the states (72 bytes), the conditions (56), the command calls (24), their arguments
    // (16) and the bytecode. Offsets are relative to 0x6c. Any other layout: no evidence.
    constexpr std::int64_t kBase = 0x6c;
    if (!esd.Has(0, kBase) || !esd.Tag(0, "fsSL")) return false;
    auto field = [&](int k) { return static_cast<std::int64_t>(esd.Le<std::int32_t>(4 + 4 * k)); };
    const std::int64_t sm_head = field(6), sm_size = field(8), sm_n = field(9), st_size = field(10), st_n = field(11),
                       cd_size = field(12), cd_n = field(13), cm_size = field(14), cm_n = field(15), ag_size = field(16);
    if (st_size != 72 || cd_size != 56 || cm_size != 24 || ag_size != 16 || sm_head < 0 || sm_size < 0 || sm_n < 0 ||
        st_n < 0 || cd_n < 0 || cm_n < 0 || st_n > 100000 || cd_n > 100000 || sm_n > 100000) {
        return false;
    }
    const std::int64_t st_at = kBase + sm_head + sm_size * sm_n, cd_at = st_at + st_size * st_n;
    std::uint8_t lit[5] = {0x82, 0, 0, 0, 0};
    const std::int32_t f32 = static_cast<std::int32_t>(flag);
    std::memcpy(lit + 1, &f32, 4);
    auto has_literal = [&](std::int64_t off, std::int64_t len) {
        if (off < 0 || len < 5 || !esd.Has(kBase + off, static_cast<std::uint64_t>(len))) return false;
        const std::uint8_t* p = esd.p + kBase + off;
        for (std::int64_t i = 0; i + 5 <= len; ++i) {
            if (std::memcmp(p + i, lit, 5) == 0) return true;
        }
        return false;
    };
    try {
        std::set<std::int64_t> setters;  // offsets of the states whose entry commands carry the flag
        for (std::int64_t i = 0; i < st_n; ++i) {
            const std::int64_t at = st_at + i * st_size;
            const std::int64_t cmd_off = esd.Le<std::int64_t>(at + 24), cmd_n = esd.Le<std::int64_t>(at + 32);
            if (cmd_off < 0 || cmd_n <= 0 || cmd_n > 4096) continue;
            bool found = false;
            for (std::int64_t c = 0; c < cmd_n && !found; ++c) {
                const std::int64_t cat = kBase + cmd_off + c * cm_size;
                const std::int64_t arg_off = esd.Le<std::int64_t>(cat + 8), arg_n = esd.Le<std::int64_t>(cat + 16);
                if (arg_off < 0 || arg_n <= 0 || arg_n > 64) continue;
                for (std::int64_t a = 0; a < arg_n && !found; ++a) {
                    const std::int64_t aat = kBase + arg_off + a * ag_size;
                    found = has_literal(esd.Le<std::int64_t>(aat), esd.Le<std::int64_t>(aat + 8));
                }
            }
            if (found) setters.insert(at - kBase);
        }
        if (setters.empty()) return false;
        // a condition "talk test 9 () == 1" (literal 9, call with no argument, literal 1, equal, end; 0xa6 marks a
        // continuation) that leads to one of those states
        static const std::uint8_t kAttacked[] = {0x49, 0x84, 0x41, 0x95, 0xa1};
        for (std::int64_t i = 0; i < cd_n; ++i) {
            const std::int64_t at = cd_at + i * cd_size;
            if (!setters.count(esd.Le<std::int64_t>(at))) continue;
            const std::int64_t ev_off = esd.Le<std::int64_t>(at + 40), ev_len = esd.Le<std::int64_t>(at + 48);
            if (ev_off < 0 || ev_len <= 0 || ev_len > 64 || !esd.Has(kBase + ev_off, static_cast<std::uint64_t>(ev_len))) continue;
            std::uint8_t code[64];
            std::size_t n = 0;
            for (std::int64_t k = 0; k < ev_len; ++k) {
                const std::uint8_t b = esd.p[kBase + ev_off + k];
                if (b != 0xa6) code[n++] = b;
            }
            if (n == sizeof kAttacked && std::memcmp(code, kAttacked, n) == 0) return true;
        }
    } catch (const bbdata::FormatError&) {
        return false;
    }
    return false;
}

bool TalkFileSetsOnAttack(const std::string& talk_dir, const std::string& stem, std::int64_t flag) {
    try {
        const bbdata::Bytes bnd = bbdata::ReadMaybeDcx(talk_dir + "/" + stem + ".talkesdbnd.dcx");
        const bbdata::Span all(bnd);
        for (const bbdata::BndEntry& e : bbdata::ParseBnd4(all)) {
            if (TalkSetsOnAttack(all.Sub(static_cast<std::int64_t>(e.offset), e.size), flag)) return true;
        }
    } catch (const std::exception&) {
        // no talk file, or one we cannot read: no evidence, no row
    }
    return false;
}

Sections DeriveAbsolve(const std::vector<FileEvents>& events, const TalkAttackFn& attacked) {
    // one row per (hostile state, character): the same NPC may stand in several maps, each with its own event,
    // character and trigger flag
    std::map<std::pair<std::int64_t, std::int64_t>, AbsolveRow> found;
    std::map<std::int64_t, std::pair<std::int64_t, std::int64_t>> range_of;
    std::set<std::int64_t> clash;
    for (const FileEvents& fe : events) {
        if (fe.stem == "common" || fe.stem.rfind("m29", 0) == 0) continue;  // map scripts own their NPCs; no dungeon NPCs
        for (const bbdata::EventRec& r : fe.recs) {
            AbsolveRow row;
            if (!Classify(r, fe.stem, attacked, &row)) continue;
            const auto rit = range_of.emplace(row.hostile, std::make_pair(row.first, row.last)).first;
            if (rit->second != std::make_pair(row.first, row.last)) clash.insert(row.hostile);  // scripts disagree: leave it alone
            found.emplace(std::make_pair(row.hostile, row.entity), row);
        }
    }
    Sections s;
    auto& rows = s["absolve"];
    for (const auto& [key, r] : found) {
        if (clash.count(r.hostile)) continue;
        rows.push_back({std::to_string(r.hostile), std::to_string(r.first), std::to_string(r.last), std::to_string(r.entity),
                        std::to_string(r.trigger), std::to_string(r.side_first), std::to_string(r.side_last), r.kind});
    }
    return s;
}

}  // namespace coop::gamedata
