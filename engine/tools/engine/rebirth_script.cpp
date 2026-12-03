// SPDX-License-Identifier: GPL-3.0-or-later
#include "rebirth_script.h"

#include "esd.h"
#include "sha256.h"
#include "talk_menu.h"

namespace {
constexpr std::int64_t kMenuRows = 2147483640, kTalk = 2147483641;

esd::Command Cmd(std::int32_t id, std::vector<std::int64_t> args = {}) {
    esd::Command c{1, id, {}};
    for (const std::int64_t a : args) c.args.push_back(esd::End(esd::Int(a)));
    return c;
}
esd::Command Wait() { return {1, 68, {esd::End(esd::Real(0.33))}}; }
esd::Command Message(std::int32_t text) { return Cmd(17, {7, text, 1, 0, 1}); }
esd::Command Row(std::int64_t slot, std::int64_t text, std::int64_t gate = -1) { return Cmd(19, {slot, text, gate}); }
esd::Bytes Flag(std::uint32_t flag, std::int64_t value) { return esd::Equals(esd::Call(15, {flag}), value); }

bool Fail(std::string* why, const char* reason) {
    if (why) *why = reason;
    return false;
}

// Rebirth's own states, new states `first`.. of `group`: Reset asks the engine for the rebirth (or shows why not),
// LevelUp opens the level-up screen through the engine, then Accept / Undo; every way out goes to `back`. `show` is
// the menu's own command that shows its list (copied for Accept / Undo). Returns the Reset state, which the menu's choice goes to.
esd::Ref AddRebirth(esd::Script& s, std::int64_t group, std::int64_t first, esd::Ref back, esd::Ref show) {
    using namespace rebirth;
    enum { kReset, kFailed, kLevelUp, kAcceptUndo, kUndo, kCount };
    esd::Ref st[kCount]{};
    for (int k = 0; k < kCount; ++k) st[k] = s.NewState(group, first + k);
    const auto conds = [&](esd::Ref state, std::vector<std::pair<esd::Ref, esd::Bytes>> to) {
        std::vector<esd::Ref> out;
        for (auto& [target, expression] : to) out.push_back(s.NewCondition(target, expression));
        s.SetStateList(state, 0, s.NewConditions(out));
    };
    const auto entry = [&](esd::Ref state, std::vector<esd::Command> c) { s.SetStateList(state, 1, s.NewCommands(c)); };
    const auto waits = [&](esd::Ref state) { s.SetStateList(state, 3, s.NewCommands({Wait()})); };
    const esd::Bytes box_closed = esd::Equals(esd::Call(58, {0}), 0);

    entry(st[kReset], {Cmd(11, {kFail, 0}), Cmd(11, {kReqReset, 1})});
    waits(st[kReset]);
    conds(st[kReset], {{st[kFailed], Flag(kFail, 1)}, {st[kLevelUp], Flag(kReqReset, 0)}});
    entry(st[kFailed], {Cmd(11, {kFail, 0}), Message(kTextFail)});
    conds(st[kFailed], {{back, box_closed}});
    entry(st[kLevelUp], {Cmd(11, {kMenu, 1}), Cmd(31)});
    conds(st[kLevelUp], {{st[kAcceptUndo], Flag(kMenu, 0)}});
    s.SetStateList(st[kAcceptUndo], 1, s.NewCommands({Cmd(20), Row(1, kTextAccept), Row(2, kTextUndo)}, {show}));
    waits(st[kAcceptUndo]);
    conds(st[kAcceptUndo], {{back, esd::Equals(esd::Call(23, {}, true), 1)},
                            {st[kUndo], esd::Equals(esd::Register0(), 2)},
                            {st[kLevelUp], esd::Equals(esd::Call(53, {}), 0)}});
    entry(st[kUndo], {Cmd(11, {kReqUndo, 1})});
    waits(st[kUndo]);
    conds(st[kUndo], {{back, Flag(kReqUndo, 0)}});
    return st[kReset];
}

// The menu's choice state: one more way out, to Rebirth on `slot`, right after the first condition (the one that reads
// the pick into register 0 and leaves on cancel).
bool ChooseRebirth(esd::Script& s, esd::Ref choice, std::int64_t slot, esd::Ref reset) {
    std::vector<esd::Ref> choices = s.Conditions(s.StateList(choice, 0));
    if (choices.empty()) return false;
    choices.insert(choices.begin() + 1, s.NewCondition(reset, esd::Equals(esd::Register0(), slot)));
    s.SetStateList(choice, 0, s.NewConditions(choices));
    return true;
}

bool Finish(esd::Script& s, std::vector<std::uint8_t>& bytes, const char* known, std::string* why) {
    std::vector<std::uint8_t> out = s.Write();
    if (!esd::Script::Read(out, why)) return false;
    if (const std::string got = sha256_hex(out.data(), out.size()); got != known) {
        if (why) *why = "the edited script is not the known result (" + got + ")";
        return false;
    }
    bytes = std::move(out);
    return true;
}
}

// The Doll (t210304): Rebirth in each of her menus that has a level-up (1.09: the full menu and the level-up-only one),
// found by their shape (talk_menu.h), so it lands on a mod's Doll script too. On 1.09's own script the result is known.
namespace {
bool EditDoll(esd::Script& s, std::string* why) {
    const std::vector<talk_menu::Menu> menus = talk_menu::LevelUpMenus(s);
    if (menus.empty()) return Fail(why, "the Doll's script has no menu with a level-up");
    for (const talk_menu::Menu& m : menus) {
        const std::int64_t slot = talk_menu::FreeSlot(s, m), first = talk_menu::NextStateId(s, m.group);
        talk_menu::AddRow(s, m, first, slot, rebirth::kTextOption, Flag(rebirth::kOffered, 1));
        talk_menu::Choose(s, m, slot, AddRebirth(s, m.group, first + 3, m.back, m.show));
    }
    return true;
}
}

bool rebirth_doll_script(std::vector<std::uint8_t>& bytes, std::string* why) {
    constexpr const char* kGame = "53c4a470529f1a6d6455e6a8ca0dcb53a8412afccfe154623f337226552cf458";
    constexpr const char* kOurs = "0bde07e249d86cdd8110edff9b8409d5b9ec03c0f11ad3afa671286599af1a09";
    const bool games = sha256_hex(bytes.data(), bytes.size()) == kGame;
    std::vector<std::uint8_t> out = bytes;
    if (!talk_menu::Edit(out, why, EditDoll)) return false;
    if (games && sha256_hex(out.data(), out.size()) != kOurs)
        return Fail(why, ("the edited Doll script is not the known result (" + sha256_hex(out.data(), out.size()) + ")").c_str());
    bytes = std::move(out);
    return true;
}

// The Altar of Despair (t242307): its list (group kMenuRows) picks 2 (two rows) or 3 (one row) by the game's own flags,
// 3 adds its row and goes to 5; the choice is kTalk 1, its way out 6. Rebirth's row (3) comes before 3's through a gate:
// on kOffered, 7 adds it; either way then 3.
bool rebirth_altar_script(std::vector<std::uint8_t>& bytes, std::string* why) {
    constexpr const char* kGame = "e56163a1bb8f46ae59368160e522e11f970e2268f6d356b823e4d72a7c969ff1";
    constexpr const char* kOurs = "7d1c04cb0ec9b7baece18b48bdc5d21af0c8cba0d4aa3780fd7b0a2ec0331bcb";
    if (sha256_hex(bytes.data(), bytes.size()) != kGame) return Fail(why, "not 1.09's t242307 (the Altar of Despair)");
    auto script = esd::Script::Read(bytes, why);
    if (!script) return false;
    esd::Script& s = *script;
    constexpr std::int64_t kListEnd = 3;
    const esd::Ref list_end = s.State(kMenuRows, kListEnd), choice = s.State(kTalk, 1), end = s.State(kTalk, 6);
    if (list_end == esd::kNone || choice == esd::kNone || end == esd::kNone) return Fail(why, "the altar's menu states are missing");
    using namespace rebirth;

    enum { kGate = 6, kAddOurs };
    const esd::Ref gate = s.NewState(kMenuRows, kGate), add = s.NewState(kMenuRows, kAddOurs);
    int into_list_end = 0;
    for (std::int64_t id = 0; id < kListEnd + 2; ++id) {
        const esd::Ref state = s.State(kMenuRows, id);
        if (state == esd::kNone || state == list_end) continue;
        for (const esd::Ref c : s.Conditions(s.StateList(state, 0)))
            if (s.Target(c) == list_end) {
                s.SetTarget(c, gate);
                ++into_list_end;
            }
    }
    if (into_list_end != 2) return Fail(why, "the altar's list does not reach its last row as 1.09's does");
    s.SetStateList(gate, 0, s.NewConditions({s.NewCondition(add, Flag(kOffered, 1)), s.NewCondition(list_end, esd::True())}));
    s.SetStateList(add, 1, s.NewCommands({Row(3, kTextOption)}));
    s.SetStateList(add, 0, s.NewConditions({s.NewCondition(list_end, esd::True())}));

    const std::vector<esd::Ref> shows = s.Commands(s.StateList(choice, 1));
    if (shows.size() != 1) return Fail(why, "the altar's choice does not show its list as 1.09's does");
    const esd::Ref reset = AddRebirth(s, kTalk, 7, end, shows.front());
    if (!ChooseRebirth(s, choice, 3, reset)) return Fail(why, "the altar's choice has no conditions");
    return Finish(s, bytes, kOurs, why);
}
