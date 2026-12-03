// SPDX-License-Identifier: GPL-3.0-or-later
#include "talk_menu.h"

#include <algorithm>
#include <optional>

namespace talk_menu {
namespace {

bool Has(const esd::Bytes& code, const esd::Bytes& part) {
    return !part.empty() && std::search(code.begin(), code.end(), part.begin(), part.end()) != code.end();
}

// An argument that is one integer literal (as the game writes them: 0x40 + n, or 0x82 and 4 bytes; then 0xa1).
std::optional<std::int64_t> IntOf(const esd::Bytes& arg) {
    if (arg.size() == 2 && arg[0] < 0x80 && arg[1] == 0xa1) return std::int64_t(arg[0]) - 0x40;
    if (arg.size() == 6 && arg[0] == 0x82 && arg[5] == 0xa1)
        return std::int32_t(std::uint32_t(arg[1]) | std::uint32_t(arg[2]) << 8 | std::uint32_t(arg[3]) << 16 |
                            std::uint32_t(arg[4]) << 24);
    return std::nullopt;
}

bool Is(const esd::Command& c, std::int32_t id) { return c.bank == 1 && c.id == id; }

std::vector<esd::Ref> Entry(const esd::Script& s, esd::Ref state) { return s.Commands(s.StateList(state, 1)); }

esd::Ref Find(const esd::Script& s, esd::Ref state, std::int32_t id) {
    for (const esd::Ref c : Entry(s, state))
        if (Is(s.CommandAt(c), id)) return c;
    return esd::kNone;
}

// The slot a row command lists (c1_19's first argument).
std::optional<std::int64_t> SlotOf(const esd::Command& c) {
    return Is(c, 19) && !c.args.empty() ? IntOf(c.args[0]) : std::nullopt;
}

esd::Bytes PickIs(std::int64_t slot) {  // "r0 == slot" as the game writes it
    esd::Bytes code{0xaf};
    const esd::Bytes v = esd::Int(slot);
    code.insert(code.end(), v.begin(), v.end());
    code.push_back(0x95);
    return code;
}
}

// A level-up state shows the level-up and nothing else (an added entry's own level-up does more); a menu's choice
// shows a list, reads the pick in its first condition and is reached from exactly one state that lists rows and goes
// on to it at once (an added entry's own Accept / Undo list is reached on a flag).
std::vector<Menu> LevelUpMenus(const esd::Script& s) {
    const esd::Bytes reads_pick{0x40 + 23, 0x84, 0xa7};  // [r0 = f23()]: the pick, kept in register 0
    const esd::Bytes always = esd::True();
    std::vector<Menu> out;
    for (const std::int64_t group : s.Groups()) {
        const std::vector<esd::Ref> states = s.States(group);
        const auto going_on = [&](esd::Ref st, esd::Ref to) {
            const std::vector<esd::Ref> conds = s.Conditions(s.StateList(st, 0));
            return st != to && conds.size() == 1 && s.Target(conds[0]) == to && s.Expression(conds[0]) == always;
        };
        std::vector<Menu> found;
        esd::Ref back = esd::kNone;
        int levelups = 0;
        for (const esd::Ref st : states) {
            const std::vector<esd::Ref> entry = Entry(s, st), conds = s.Conditions(s.StateList(st, 0));
            if (entry.size() == 1 && Is(s.CommandAt(entry[0]), 31) && !conds.empty()) {
                back = s.Target(conds.front());
                ++levelups;
            }
            esd::Ref show = Find(s, st, 10);
            if (show == esd::kNone) show = Find(s, st, 76);
            if (show == esd::kNone || conds.empty() || !Has(s.Expression(conds.front()), reads_pick)) continue;
            Menu m;
            m.group = group;
            m.choice = st;
            m.show = show;
            int rows = 0;
            for (const esd::Ref from : states)
                if (going_on(from, st)) {
                    m.rows = from;
                    ++rows;
                }
            if (rows == 1) found.push_back(m);
        }
        if (levelups != 1 || found.size() != 1) continue;
        Menu m = found.front();
        m.back = back;
        for (const esd::Ref c : Entry(s, m.rows))
            if (SlotOf(s.CommandAt(c)) == 50) m.leave = c;
        out.push_back(m);
    }
    return out;
}

std::int64_t FreeSlot(const esd::Script& s, const Menu& m) {
    // Every slot any state of the group lists (the menu's rows sit in a chain of states once an entry was added).
    std::vector<std::int64_t> used{50};
    for (const esd::Ref st : s.States(m.group))
        for (const esd::Ref c : Entry(s, st))
            if (const auto slot = SlotOf(s.CommandAt(c))) used.push_back(*slot);
    const std::vector<esd::Ref> picks = s.Conditions(s.StateList(m.choice, 0));
    for (std::int64_t slot = 1;; ++slot) {
        if (std::find(used.begin(), used.end(), slot) != used.end()) continue;
        if (std::none_of(picks.begin(), picks.end(), [&](esd::Ref c) { return Has(s.Expression(c), PickIs(slot)); }))
            return slot;
    }
}

std::int64_t NextStateId(const esd::Script& s, std::int64_t group) {
    std::int64_t most = -1;
    for (const esd::Ref st : s.States(group)) most = std::max(most, s.StateId(st));
    return most + 1;
}

// The rows state lists its rows but Leave and goes to a gate; on `shown` the gate goes through the added row, either way
// to a state that lists Leave (when there is one) and goes to the choice. The next edit finds that state as the rows.
void AddRow(esd::Script& s, const Menu& m, std::int64_t first, std::int64_t slot, std::int32_t text, const esd::Bytes& shown) {
    const esd::Ref gate = s.NewState(m.group, first), add = s.NewState(m.group, first + 1),
                   leave = s.NewState(m.group, first + 2);
    std::vector<esd::Ref> keep;
    for (const esd::Ref c : Entry(s, m.rows))
        if (c != m.leave) keep.push_back(c);
    s.SetStateList(m.rows, 1, s.NewCommands({}, keep));
    s.SetStateList(m.rows, 0, s.NewConditions({s.NewCondition(gate, esd::True())}));
    s.SetStateList(gate, 0, s.NewConditions({s.NewCondition(add, shown), s.NewCondition(leave, esd::True())}));
    esd::Command row{1, 19, {esd::End(esd::Int(slot)), esd::End(esd::Int(text)), esd::End(esd::Int(-1))}};
    s.SetStateList(add, 1, s.NewCommands({row}));
    s.SetStateList(add, 0, s.NewConditions({s.NewCondition(leave, esd::True())}));
    if (m.leave != esd::kNone) s.SetStateList(leave, 1, s.NewCommands({}, {m.leave}));
    s.SetStateList(leave, 0, s.NewConditions({s.NewCondition(m.choice, esd::True())}));
}

void Choose(esd::Script& s, const Menu& m, std::int64_t slot, esd::Ref to) {
    std::vector<esd::Ref> picks = s.Conditions(s.StateList(m.choice, 0));
    picks.insert(picks.begin() + 1, s.NewCondition(to, esd::Equals(esd::Register0(), slot)));
    s.SetStateList(m.choice, 0, s.NewConditions(picks));
}

bool Edit(std::vector<std::uint8_t>& bytes, std::string* why, bool (*edit)(esd::Script&, std::string*)) {
    auto script = esd::Script::Read(bytes, why);
    if (!script || !edit(*script, why)) return false;
    std::vector<std::uint8_t> out = script->Write();
    if (!esd::Script::Read(out, why)) return false;
    bytes = std::move(out);
    return true;
}

}
