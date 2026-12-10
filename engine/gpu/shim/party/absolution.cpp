// SPDX-License-Identifier: GPL-3.0-or-later
// Absolution, the game side: see absolution.h and absolution_rules.h.
//
// Flags are read and written through the game's own flag store. In the player's own world (solo, a host, a guest at
// home: load mode 0) the visible flags are the save's, and a write goes through SetEventFlag, so a host's forgiving
// is a normal flag change for the party's progress sync (the guests whose saves follow the host get both the
// cleared hostile state and the step put back). In another player's world (a summoned guest, load mode 1) only the
// recorder runs, on the guest's own save pool: the visible flags there are the host's world.
#include "absolution.h"

#include "absolution_rules.h"
#include "game_state.h"
#include "lamp_travel_rules.h"
#include "party_async_io.h"
#include "party_director.h"
#include "party_gamedata.h"
#include "party_progress.h"
#include "party_status.h"
#include "../bbport_settings.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace coop::absolution {

namespace {

void Log(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Party: absolution: ") + buf + "\n");
}

struct State {
    bool ready = false;
    std::vector<Group> groups;
    std::vector<Memory> memory;
    TriggerState trigger;
    std::uint64_t frame = 0;
    bool told_mode = false;
};
State& S() {
    static State s;
    return s;
}

std::vector<Row> TableRows() {
    std::vector<Row> rows;
    for (const coop::gamedata::AbsolveRow& r : coop::gamedata::Get().absolve) {
        rows.push_back({r.hostile, r.first, r.last, r.entity, r.trigger, r.side_first, r.side_last, r.talk});
    }
    return rows;
}

// bit i = flag first + i (GetEventFlagValue has the last flag as bit 0)
bool ValueMask(u32 first, u32 bits, u32* mask) {
    std::uint32_t v = 0;
    if (!ReadEventFlagValue(first, bits, &v)) return false;
    u32 m = 0;
    for (u32 i = 0; i < bits; ++i) {
        if (v & (1u << (bits - 1 - i))) m |= 1u << i;
    }
    *mask = m;
    return true;
}

bool OwnSaveMask(u32 first, u32 bits, u32* mask) {
    u32 m = 0;
    for (u32 i = 0; i < bits; ++i) {
        bool on = false;
        if (!progress::ReadFlagOwnSave(first + i, &on)) return false;
        if (on) m |= 1u << i;
    }
    *mask = m;
    return true;
}

bool Masks(const Group& g, int mode, u32* steps, u32* records) {
    return mode == 0 ? ValueMask(g.first, g.Bits(), steps) && ValueMask(RecordFlag(g.first), g.Bits(), records)
                     : OwnSaveMask(g.first, g.Bits(), steps) && OwnSaveMask(RecordFlag(g.first), g.Bits(), records);
}

bool WriteOwn(u32 id, bool on, int mode) {
    return mode == 0 ? WriteEventFlag(id, on) : progress::WriteFlagOwnSave(id, on);
}

void Record(State& st, int mode) {
    for (std::size_t i = 0; i < st.groups.size(); ++i) {
        const Group& g = st.groups[i];
        u32 steps = 0, records = 0;
        if (!Masks(g, mode, &steps, &records)) continue;
        const u32 before = st.memory[i].last_step;
        for (const Write& w : Observe(g, steps, records, &st.memory[i])) {
            if (!WriteOwn(w.id, w.on, mode)) continue;
            if (w.on) {
                Log("recorded step %u of range %u-%u before hostile state %u (load mode %d)", before, g.first, g.last,
                    LowestFlag(g, steps & HostileMask(g)), mode);
            } else {
                Log("dropped a stale record of range %u-%u (no hostile state on)", g.first, g.last);
            }
            RequestGameSave("absolution record");
        }
    }
}

void Forgive(State& st) {
    int forgiven = 0, left = 0;
    for (const Group& g : st.groups) {
        u32 steps = 0, records = 0;
        if (!Masks(g, 0, &steps, &records)) continue;
        const Decision d = Decide(g, steps, records);
        switch (d.verdict) {
        case Verdict::NotHostile:
            break;
        case Verdict::Absolve: {
            int written = 0;
            for (const Write& w : d.writes) {
                bool cur = false;
                if (ReadEventFlag(w.id, &cur) && cur == w.on) continue;
                if (WriteEventFlag(w.id, w.on)) ++written;
            }
            ++forgiven;
            Log("forgiven: hostile state %u off, step %u back on (range %u-%u), %d flag(s) written", d.hostile, d.step, g.first,
                g.last, written);
            break;
        }
        case Verdict::NoRecord:
            ++left;
            Log("hostile state %u (range %u-%u) has no record of the step before it (it turned hostile before this "
                "version, or in another player's world): left as it is",
                d.hostile, g.first, g.last);
            break;
        case Verdict::Unclear:
            ++left;
            Log("range %u-%u is unclear (steps 0x%x, records 0x%x): left as it is", g.first, g.last, steps, records);
            break;
        }
    }
    Log("woke in the Hunter's Dream: %d forgiven, %d left as they are", forgiven, left);
    if (forgiven) {
        RequestGameSave("absolution");
        party::status::SetLastEvent(forgiven == 1 ? "Absolution: one you struck has forgiven you"
                                                  : "Absolution: those you struck have forgiven you");
    }
}

}  // namespace

void Tick() {
    State& st = S();
    if (!st.ready) {
        if (coop::gamedata::Preparing()) return;
        st.groups = Groups(TableRows());
        st.memory.assign(st.groups.size(), Memory{});
        st.ready = true;
        std::size_t hostile = 0;
        for (const Group& g : st.groups) hostile += g.hostile.size();
        Log("%zu NPC range(s), %zu hit-hostile state(s) in this game's scripts; setting %s", st.groups.size(), hostile,
            BbSettings::Get().absolution.load() ? "on" : "off");
    }
    const bool party = PartyRequested();
    if (!party) GameSaveTick();  // no CoopTick without a party: our save requests run here
    if (st.groups.empty()) return;
    ++st.frame;
    const GameSnapshot s = ReadGameState(false);
    if (!s.world_up && !s.loading) {
        for (Memory& m : st.memory) m = Memory{};  // the title: another character may load next
        st.trigger = TriggerState{};
        return;
    }
    const int mode = party ? progress::FlagLoadMode() : 0;
    if (s.world_up && !s.loading && (mode == 0 || (mode == 1 && st.frame % 30 == 0))) Record(st, mode);
    TriggerView v;
    v.enabled = BbSettings::Get().absolution.load();
    v.world_up = s.world_up;
    v.loading = s.loading;
    v.in_dream = s.map_id != 0xffffffffu && (s.map_id >> 24) == 21;
    v.own_world = mode == 0;
    v.tables = true;
    if (TriggerNow(v, &st.trigger)) Forgive(st);
}

std::string TestExpand(const std::string& text) {
    if (text.find("{ab.") == std::string::npos) return text;
    const char* pick = std::getenv("BB_ABSOLUTION_TEST_ROW");
    std::string kind = "hp";
    int index = 0;
    if (pick && pick[0]) {
        const char* colon = std::strchr(pick, ':');
        kind.assign(pick, colon ? static_cast<std::size_t>(colon - pick) : std::strlen(pick));
        index = colon ? std::atoi(colon + 1) : 0;
    }
    coop::gamedata::AbsolveRow row{};
    int seen = 0;
    for (const coop::gamedata::AbsolveRow& r : coop::gamedata::Get().absolve) {
        if ((kind == "talk") != r.talk) continue;
        if (seen++ == index) row = r;
    }
    const u32 aab = row.entity / 10000;
    u32 lamp = 0;
    for (const lamptravel::Lamp& l : lamptravel::Lamps()) {
        if (l.aab == aab && (!lamp || lamptravel::ReturnPoint(l) < lamp)) lamp = lamptravel::ReturnPoint(l);
    }
    char map[16];
    std::snprintf(map, sizeof map, "m%02u_%02u", aab / 10, aab % 10);
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t open = text.find("{ab.", at);
        const std::size_t close = open == std::string::npos ? std::string::npos : text.find('}', open);
        if (close == std::string::npos) {
            out += text.substr(at);
            break;
        }
        out += text.substr(at, open - at);
        const std::string name = text.substr(open + 4, close - open - 4);
        if (name == "map") out += row.entity ? map : "m00_00";
        else out += std::to_string(name == "entity" ? row.entity : name == "hostile" ? row.hostile : name == "first" ? row.first
                                   : name == "last" ? row.last : name == "trigger" ? row.trigger : name == "lamp" ? lamp
                                   : name == "dream" ? lamptravel::kDreamReturnPoint : 0u);
        at = close + 1;
    }
    Log("test: row %s:%d -> character %u, hostile state %u, lamp %u", kind.c_str(), index, row.entity, row.hostile, lamp);
    return out;
}

}  // namespace coop::absolution
