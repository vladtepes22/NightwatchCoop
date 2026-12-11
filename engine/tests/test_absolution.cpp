// SPDX-License-Identifier: GPL-3.0-or-later
// Absolution: the record of the step before a hostile state, the forgiving, the Dream trigger
// (gpu/shim/party/absolution_rules.h). Made-up flag ids only.
// Build and run: cmake --build out/gpu --target absolution-test && out/gpu/absolution-test.exe
#include "party/absolution_rules.h"

#include <cstdio>
#include <map>

using namespace coop::absolution;

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

// A made-up save: flag id -> on.
struct Flags {
    std::map<u32, bool> f;
    u32 Mask(u32 first, u32 bits) const {
        u32 m = 0;
        for (u32 i = 0; i < bits; ++i) {
            const auto it = f.find(first + i);
            if (it != f.end() && it->second) m |= 1u << i;
        }
        return m;
    }
    u32 Steps(const Group& g) const { return Mask(g.first, g.Bits()); }
    u32 Records(const Group& g) const { return Mask(RecordFlag(g.first), g.Bits()); }
    void Apply(const std::vector<Write>& w) {
        for (const Write& x : w) f[x.id] = x.on;
    }
    bool On(u32 id) const {
        const auto it = f.find(id);
        return it != f.end() && it->second;
    }
    int CountOn() const {
        int n = 0;
        for (const auto& [id, on] : f) n += on;
        return n;
    }
};

// Two NPCs: A (range 1100-1119) has two hostile states (two places it can stand at), each with a trigger; B (range
// 1200-1219) has one, reached from a talk script, with a side range and a trigger per map.
static std::vector<Row> Table() {
    return {{1101, 1100, 1119, 5001, 71000001, 0, 0, false},
            {1105, 1100, 1119, 5002, 71000002, 0, 0, false},
            {1209, 1200, 1219, 6001, 72000001, 1300, 1305, true},
            {1209, 1200, 1219, 6002, 72000002, 1300, 1305, true}};
}

static void GroupsFromRows() {
    const std::vector<Group> g = Groups(Table());
    CHECK(g.size() == 2);
    CHECK(g[0].first == 1100 && g[0].last == 1119 && g[0].hostile.size() == 2 && g[0].hostile[0].flag == 1101 &&
          g[0].hostile[1].flag == 1105);
    CHECK(g[0].hostile[0].triggers == std::vector<u32>{71000001} && g[0].hostile[0].sides.empty());
    CHECK(g[1].hostile.size() == 1 && g[1].hostile[0].triggers.size() == 2 && g[1].hostile[0].entities.size() == 2);
    CHECK(g[1].hostile[0].sides.size() == 1 && g[1].hostile[0].sides[0] == std::make_pair(u32(1300), u32(1305)));
    CHECK(RecordFlag(1000) == kRecordBase && RecordFlag(1999) == kRecordBase + 999);
    // rows the store cannot hold are dropped, the others stay
    std::vector<Row> bad = Table();
    bad.push_back({2101, 2100, 2119, 1, 0, 0, 0, false});     // outside 1000-1999
    bad.push_back({1450, 1400, 1440, 1, 0, 0, 0, false});     // hostile flag outside its range
    bad.push_back({1500, 1500, 1540, 1, 0, 0, 0, false});     // wider than 32 flags
    bad.push_back({1601, 1600, 1619, 1, 0, 1610, 1612, false});  // side range inside the step range
    bad.push_back({1101, 1100, 1110, 7, 0, 0, 0, false});     // a known hostile flag in another range: that flag is out
    const std::vector<Group> g2 = Groups(bad);
    CHECK(g2.size() == 1 && g2[0].first == 1200);  // range 1100-1119 lost its clashing flag's group, B stays
    CHECK(Groups({}).empty());
}

static void RecordAndForgive() {
    const std::vector<Group> groups = Groups(Table());
    const Group& a = groups[0];
    Flags s;
    s.f[1104] = true;  // A at step 1104
    Memory mem;
    // friendly: remembered, nothing written
    CHECK(Observe(a, s.Steps(a), s.Records(a), &mem).empty() && mem.last_step == 1104);
    // nothing to forgive
    CHECK(Decide(a, s.Steps(a), s.Records(a)).verdict == Verdict::NotHostile);
    // the script turns it hostile: range cleared, hostile state on, trigger on
    s.f[1104] = false;
    s.f[1105] = true;
    s.f[71000002] = true;
    const std::vector<Write> rec = Observe(a, s.Steps(a), s.Records(a), &mem);
    CHECK(rec.size() == 1 && rec[0] == (Write{RecordFlag(1104), true}));
    s.Apply(rec);
    // later looks keep the record (and never write a second one)
    CHECK(Observe(a, s.Steps(a), s.Records(a), &mem).empty());
    Memory fresh;  // a new session: nothing remembered, the record is in the save
    CHECK(Observe(a, s.Steps(a), s.Records(a), &fresh).empty() && fresh.last_step == 0);
    // forgiving: exactly the step back, hostile + trigger + record off
    const Decision d = Decide(a, s.Steps(a), s.Records(a));
    CHECK(d.verdict == Verdict::Absolve && d.hostile == 1105 && d.step == 1104);
    s.Apply(d.writes);
    CHECK(s.On(1104) && !s.On(1105) && !s.On(71000002) && !s.On(RecordFlag(1104)) && s.CountOn() == 1);
    // the other hostile state's trigger is not this one's business
    for (const Write& w : d.writes) CHECK(w.id != 71000001 && w.id != 1101);
    // after it: friendly again, the recorder remembers the step again
    CHECK(Observe(a, s.Steps(a), s.Records(a), &mem).empty() && mem.last_step == 1104);
    CHECK(Decide(a, s.Steps(a), s.Records(a)).verdict == Verdict::NotHostile);
}

static void TalkRowSideRange() {
    const std::vector<Group> groups = Groups(Table());
    const Group& b = groups[1];
    Flags s;
    s.f[1202] = true;
    Memory mem;
    Observe(b, s.Steps(b), s.Records(b), &mem);
    s.f[1202] = false;
    s.f[1209] = true;
    s.f[1301] = true;       // the script's note of the group of steps it was at
    s.f[72000001] = true;   // the talk script's flag
    s.Apply(Observe(b, s.Steps(b), s.Records(b), &mem));
    const Decision d = Decide(b, s.Steps(b), s.Records(b));
    CHECK(d.verdict == Verdict::Absolve && d.step == 1202);
    s.Apply(d.writes);
    CHECK(s.On(1202) && s.CountOn() == 1);  // side range, both maps' triggers, hostile, record: all off
}

static void NeverWithoutRecord() {
    const std::vector<Group> groups = Groups(Table());
    const Group& a = groups[0];
    // hostile from the start of the session (an older save): no record can be made, nothing is forgiven
    Flags s;
    s.f[1101] = true;
    Memory mem;
    CHECK(Observe(a, s.Steps(a), s.Records(a), &mem).empty());
    const Decision d = Decide(a, s.Steps(a), s.Records(a));
    CHECK(d.verdict == Verdict::NoRecord && d.writes.empty() && d.hostile == 1101);
    // a script mid-change (two steps on) is never remembered
    Flags two;
    two.f[1102] = two.f[1103] = true;
    Memory m2;
    Observe(a, two.Steps(a), two.Records(a), &m2);
    CHECK(m2.last_step == 0);
    two.f[1102] = two.f[1103] = false;
    two.f[1101] = true;
    CHECK(Observe(a, two.Steps(a), two.Records(a), &m2).empty());
    // unclear states are left alone: two records, a record of a hostile flag, a step next to the hostile state
    Flags u;
    u.f[1101] = true;
    u.f[RecordFlag(1102)] = u.f[RecordFlag(1103)] = true;
    CHECK(Decide(a, u.Steps(a), u.Records(a)).verdict == Verdict::Unclear);
    Flags h;
    h.f[1101] = true;
    h.f[RecordFlag(1105)] = true;
    CHECK(Decide(a, h.Steps(a), h.Records(a)).verdict == Verdict::Unclear);
    Flags x;
    x.f[1101] = x.f[1104] = true;
    x.f[RecordFlag(1104)] = true;
    CHECK(Decide(a, x.Steps(a), x.Records(a)).verdict == Verdict::Unclear);
}

static void DeadAndStoryStatesUntouched() {
    const std::vector<Group> groups = Groups(Table());
    const Group& a = groups[0];
    // the NPC turned hostile, a record was made, then the player killed it: the script's death event moved it to
    // its dead step (here 1102). Nothing is forgiven and the stale record goes.
    Flags s;
    s.f[1104] = true;
    Memory mem;
    Observe(a, s.Steps(a), s.Records(a), &mem);
    s.f[1104] = false;
    s.f[1105] = true;
    s.Apply(Observe(a, s.Steps(a), s.Records(a), &mem));
    CHECK(s.On(RecordFlag(1104)));
    s.f[1105] = false;
    s.f[1102] = true;  // dead
    CHECK(Decide(a, s.Steps(a), s.Records(a)).verdict == Verdict::NotHostile);
    const std::vector<Write> w = Observe(a, s.Steps(a), s.Records(a), &mem);
    CHECK(w.size() == 1 && w[0] == (Write{RecordFlag(1104), false}));
    s.Apply(w);
    CHECK(s.On(1102) && s.CountOn() == 1);
    // a story turn is a step that is not in the table (here 1110): never a hostile state for us
    Flags story;
    story.f[1110] = true;
    Memory m2;
    CHECK(Observe(a, story.Steps(a), story.Records(a), &m2).empty());
    CHECK(Decide(a, story.Steps(a), story.Records(a)).verdict == Verdict::NotHostile);
    // hit while in the story step: the step put back is the story step itself (still hostile by the story)
    story.f[1110] = false;
    story.f[1101] = true;
    story.Apply(Observe(a, story.Steps(a), story.Records(a), &m2));
    const Decision d = Decide(a, story.Steps(a), story.Records(a));
    CHECK(d.verdict == Verdict::Absolve && d.step == 1110);
}

static void Trigger() {
    TriggerState st;
    TriggerView v;
    v.enabled = v.world_up = v.own_world = v.tables = true;
    // in the world: never
    CHECK(!TriggerNow(v, &st));
    // the loading screen to the Dream, then the first steady frame there: once
    v.loading = true;
    v.in_dream = true;
    CHECK(!TriggerNow(v, &st));
    v.loading = false;
    CHECK(TriggerNow(v, &st));
    CHECK(!TriggerNow(v, &st) && !TriggerNow(v, &st));
    // a reload inside the Dream (quit to the title and continue) is a new waking
    v.loading = true;
    CHECK(!TriggerNow(v, &st));
    v.loading = false;
    CHECK(TriggerNow(v, &st) && !TriggerNow(v, &st));
    // off: nothing, however long the stay; turned on during the stay: then
    TriggerState off;
    v.enabled = false;
    for (int i = 0; i < 100; ++i) CHECK(!TriggerNow(v, &off));
    v.enabled = true;
    CHECK(TriggerNow(v, &off) && !TriggerNow(v, &off));
    // another player's world (a summoned guest in the host's Dream): not there; at home later: yes
    TriggerState guest;
    v.own_world = false;
    CHECK(!TriggerNow(v, &guest));
    v.own_world = true;
    CHECK(TriggerNow(v, &guest));
    // a death in the world (a loading screen that ends in the world) is no waking
    TriggerState death;
    v.in_dream = false;
    v.loading = true;
    CHECK(!TriggerNow(v, &death));
    v.loading = false;
    for (int i = 0; i < 10; ++i) CHECK(!TriggerNow(v, &death));
    // no world (the title): nothing
    v.world_up = false;
    v.in_dream = true;
    CHECK(!TriggerNow(v, &death));
}

int main() {
    GroupsFromRows();
    RecordAndForgive();
    TalkRowSideRange();
    NeverWithoutRecord();
    DeadAndStoryStatesUntouched();
    Trigger();
    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("absolution-test: ok\n");
    return 0;
}
