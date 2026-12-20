// SPDX-License-Identifier: GPL-3.0-or-later
#include "ngplus_script.h"

#include "emevd_edit.h"
#include "esd.h"
#include "sha256.h"
#include "talk_menu.h"

#include <algorithm>
#include <array>

using emevd_edit::Instr;

namespace {
bool Fail(std::string* why, const std::string& reason) {
    if (why) *why = reason;
    return false;
}

// ---- Event instructions (EMEDF layouts; each value at its own alignment, packed into 32-bit words) ----
std::int32_t Bytes4(int a, int b = 0, int c = 0, int d = 0) {
    return std::int32_t(std::uint32_t(a & 0xff) | std::uint32_t(b & 0xff) << 8 | std::uint32_t(c & 0xff) << 16 |
                        std::uint32_t(d & 0xff) << 24);
}
constexpr std::int32_t kPlayer = 10000;
Instr SkipIfFlag(int lines, bool state, std::uint32_t flag) { return {1003, 1, {Bytes4(lines, state), std::int32_t(flag)}}; }
Instr EndIfFlag(bool state, std::uint32_t flag) { return {1003, 2, {Bytes4(0, state), std::int32_t(flag)}}; }
Instr GotoIfFlag(int label, bool state, std::uint32_t flag) { return {1003, 101, {Bytes4(label, state), std::int32_t(flag)}}; }
Instr IfFlag(int group, bool state, std::uint32_t flag) { return {3, 0, {Bytes4(group, state), std::int32_t(flag)}}; }
Instr IfHost(int group) { return {4, 3, {Bytes4(group), kPlayer, 0}}; }  // the player is the world's own (type 0)
Instr IfGroup(int result, int group) { return {0, 0, {Bytes4(result, 1, group)}}; }
Instr SetFlag(std::uint32_t flag, bool on) { return {2003, 2, {std::int32_t(flag), on}}; }
Instr Init(std::int64_t event) { return {2000, 0, {0, std::int32_t(event), 0}}; }
Instr SyncOff() { return {2000, 2, {0}}; }
Instr EndIfClient() { return {1003, 6, {Bytes4(0, 1)}}; }
Instr WaitFrames(int n) { return {1001, 1, {n}}; }
Instr NextCycle() { return {2003, 21, {1}}; }
Instr Save() { return {2000, 5, {0}}; }
Instr Label(int k) { return {1014, k, {}}; }
Instr End() { return {1000, 4, {0}}; }
Instr Enable(std::int32_t entity, bool on) { return {2004, 5, {entity, on}}; }

bool Is(const Instr& i, int bank, int id) { return i.bank == bank && i.id == id; }

// The Dream (DATA, m21 1.09 and Nocturne v7): Gehrman 2100600, the Moon Presence 2100800 / 2100810, the light wall before
// the last fight (object 2101800, map SFX 2103800), the two fights' started flags, Gehrman's "submit" answer, the
// player's warp point at the start of Gehrman's fight; the helper events the game runs before the cycle step.
constexpr std::int32_t kGehrman = 2100600, kMoon[] = {2100800, 2100810}, kWallObject = 2101800, kWallSfx = 2103800,
                       kWarpPoint = 2102808;
constexpr std::uint32_t kFightsStarted[] = {12104800, 12104850}, kSubmitted = 72100130;
constexpr std::int64_t kGehrmanSetup = 12100160, kRecords[] = {12100450, 12100451, 12100452};
// Events that would start a last fight again on a later load (each restarts at every load until its boss is dead):
// Gehrman's fight after his offer is refused, the Moon Presence's entrance once the third cord is eaten.
constexpr std::int64_t kFightStarts[] = {12101802, 12101852};
// Ending flags: 21 / 22 / 23 per ending (they start the game's ending step: staff roll, then the next cycle),
// 6600 / 6601 / 6602 per ending, 6603 any ending, 6604 an ending was reached.
constexpr std::uint32_t kEndingFlag[] = {21, 22, 23}, kEndingUnlock[] = {6600, 6601, 6602}, kAnyEnding = 6603,
                        kReached = 6604;
constexpr std::uint32_t kWhich[] = {ngplus::kSunrise, ngplus::kHonoring, ngplus::kChildhood};

// The arena as it stands after the ending's scene, with no next cycle to reset it: no Gehrman, no Moon Presence, no
// wall, no fight half started, the camera free.
std::vector<Instr> ClearArena() {
    std::vector<Instr> out{SetFlag(kSubmitted, false), {2005, 3, {kWallObject, 0}}, {2006, 1, {kWallSfx, 1}},
                           Enable(kGehrman, false)};
    for (const std::int32_t m : kMoon) out.push_back(Enable(m, false));
    for (const std::uint32_t f : kFightsStarted) out.push_back(SetFlag(f, false));
    out.push_back({2008, 3, {Bytes4(21, 0)}});  // lock-cam slot 0 of m21_00
    return out;
}

// What an ending does for the next cycle: the cycle step, the helper events before it, the ending flags.
bool ForNextCycle(const Instr& i) {
    if (Is(i, 2003, 21)) return true;
    if (Is(i, 2000, 0) && i.words.size() >= 2)
        return std::find(std::begin(kRecords), std::end(kRecords), i.words[1]) != std::end(kRecords);
    if (Is(i, 2003, 2) && i.words.size() == 2 && i.words[1] == 1) {
        const auto f = std::uint32_t(i.words[0]);
        return f == kAnyEnding || f == kReached || std::find(std::begin(kEndingFlag), std::end(kEndingFlag), f) != std::end(kEndingFlag) ||
               std::find(std::begin(kEndingUnlock), std::end(kEndingUnlock), f) != std::end(kEndingUnlock);
    }
    return false;
}

// One ending event, rewritten. While an ending waits it ends at once; with kOn on its scene warps the player to the
// start of Gehrman's fight, the next-cycle lines are skipped, and at its end it marks the ending (`which`) as waiting,
// clears the arena and saves. With kOn off it runs as before and never reaches the new tail.
std::vector<Instr> Ending(const std::vector<Instr>& body, int which) {
    std::vector<Instr> out{EndIfFlag(true, ngplus::kWaiting)};
    for (const Instr& i : body) {
        if (ForNextCycle(i)) {
            out.push_back(SkipIfFlag(1, true, ngplus::kOn));
        } else if (Is(i, 2002, 3)) {  // play the scene [id, method, player]: with kOn, the one that warps
            out.push_back(SkipIfFlag(1, false, ngplus::kOn));
            out.push_back({2002, 4, {i.words[0], i.words[1], kWarpPoint, Bytes4(21, 0), i.words[2]}});
            out.push_back(SkipIfFlag(1, true, ngplus::kOn));
        }
        out.push_back(i);
    }
    out.push_back(EndIfFlag(false, ngplus::kOn));
    for (int k = 0; k < 3; ++k) out.push_back(SetFlag(kWhich[k], k == which));
    out.push_back(SetFlag(ngplus::kWaiting, true));
    for (Instr& i : ClearArena()) out.push_back(std::move(i));
    out.push_back(Save());
    return out;
}

// The next cycle, once an ending waits and the Doll was asked (the world's own player only): the game's own steps in
// the game's order, the ending flag last (it starts the game's ending step: staff roll, then the next cycle).
std::vector<Instr> NextCycleEvent() {
    std::vector<Instr> out{SyncOff(), EndIfClient(), IfFlag(1, true, ngplus::kWaiting), IfFlag(1, true, ngplus::kPicked),
                           IfHost(1), IfGroup(0, 1), SetFlag(ngplus::kPicked, false), SetFlag(ngplus::kWaiting, false)};
    for (const std::int64_t e : kRecords) out.push_back(Init(e));
    out.push_back(WaitFrames(1));
    for (int k = 0; k < 3; ++k) out.push_back(GotoIfFlag(k, true, kWhich[k]));
    out.push_back(End());
    for (int k = 0; k < 3; ++k) {
        out.push_back(Label(k));
        out.push_back(SetFlag(kWhich[k], false));
        out.push_back(NextCycle());
        for (const std::uint32_t f : {kReached, kEndingUnlock[k], kAnyEnding, kEndingFlag[k]}) out.push_back(SetFlag(f, true));
        out.push_back(End());
    }
    return out;
}

// On every load while an ending waits: the arena cleared again (the game's own events set it up for a fight).
std::vector<Instr> ClearArenaEvent() {
    std::vector<Instr> out{SyncOff(), EndIfClient(), IfFlag(0, true, ngplus::kWaiting)};
    for (Instr& i : ClearArena()) out.push_back(std::move(i));
    return out;
}

bool EditEvents(emevd_edit::File& f, std::string* why) {
    // The ending events: the ones with the cycle step. Each sets exactly one ending flag (21 / 22 / 23), plays its scene
    // to the player (2002[03]) and has no skips, no unconditional end and no parameters (the game's have none).
    std::array<std::int64_t, 3> endings{-1, -1, -1};
    for (const std::int64_t e : f.Events()) {
        const std::vector<Instr> body = f.Body(e);
        if (std::none_of(body.begin(), body.end(), [](const Instr& i) { return Is(i, 2003, 21); })) continue;
        int which = -1, scenes = 0;
        for (const Instr& i : body) {
            if (emevd_edit::IsSkip(i) || Is(i, 1000, 4)) return Fail(why, "an ending event is not shaped as the game's");
            if (Is(i, 2002, 3)) {
                if (i.words.size() != 3) return Fail(why, "an ending's scene is not shaped as the game's");
                ++scenes;
            }
            if (Is(i, 2003, 2) && i.words.size() == 2 && i.words[1] == 1)
                for (int k = 0; k < 3; ++k)
                    if (std::uint32_t(i.words[0]) == kEndingFlag[k]) {
                        if (which >= 0 && which != k) return Fail(why, "an ending event sets two ending flags");
                        which = k;
                    }
        }
        if (which < 0 || !scenes || f.Params(e)) return Fail(why, "an ending event is not shaped as the game's");
        if (endings[std::size_t(which)] >= 0) return Fail(why, "two ending events for one ending");
        endings[std::size_t(which)] = e;
    }
    if (std::count(endings.begin(), endings.end(), -1)) return Fail(why, "the Dream's events do not hold the three endings");

    // Gehrman's set-up: disables him while an ending waits (he would stand ready for the fight or the offer again).
    const std::vector<Instr> gehrman = f.Body(kGehrmanSetup);
    if (gehrman.empty() || std::any_of(gehrman.begin(), gehrman.end(), [](const Instr& i) { return emevd_edit::IsSkip(i); }))
        return Fail(why, "Gehrman's set-up is not the game's");
    std::vector<Instr> gated{SkipIfFlag(2, false, ngplus::kWaiting), Enable(kGehrman, false), End()};
    gated.insert(gated.end(), gehrman.begin(), gehrman.end());

    for (const std::int64_t e : kFightStarts)
        if (!f.Has(e) || f.Params(e)) return Fail(why, "a last fight's start is not the game's");
    if (f.Has(ngplus::kClearArena) || f.Has(ngplus::kNextCycle)) return Fail(why, "the new events' ids are taken");
    const std::vector<Instr> start = f.Body(0);
    if (start.empty() || f.Params(0)) return Fail(why, "the Dream's start event is missing");

    for (int k = 0; k < 3; ++k)
        if (!f.SetBody(endings[std::size_t(k)], Ending(f.Body(endings[std::size_t(k)]), k), why)) return false;
    if (!f.SetBody(kGehrmanSetup, gated, why)) return false;
    for (const std::int64_t e : kFightStarts) {  // a line at the top: skips below it count from their own line
        std::vector<Instr> body{EndIfFlag(true, ngplus::kWaiting)};
        for (Instr& i : f.Body(e)) body.push_back(std::move(i));
        if (!f.SetBody(e, body, why)) return false;
    }
    if (!f.AddEvent(ngplus::kClearArena, 0, ClearArenaEvent(), why) || !f.AddEvent(ngplus::kNextCycle, 0, NextCycleEvent(), why))
        return false;
    std::vector<Instr> started = start;
    started.push_back(Init(ngplus::kClearArena));
    started.push_back(Init(ngplus::kNextCycle));
    return f.SetBody(0, started, why);
}

// ---- The Doll ----
esd::Command Cmd(std::int32_t id, std::vector<std::int64_t> args = {}) {
    esd::Command c{1, id, {}};
    for (const std::int64_t a : args) c.args.push_back(esd::End(esd::Int(a)));
    return c;
}
esd::Command Wait() { return {1, 68, {esd::End(esd::Real(0.33))}}; }
esd::Command Row(std::int64_t slot, std::int64_t text) { return Cmd(19, {slot, text, -1}); }
esd::Bytes Flag(std::uint32_t flag, std::int64_t value) { return esd::Equals(esd::Call(15, {flag}), value); }

// The row's three states, new states `first`.. of the menu's group: Closed waits until the menu the row was picked
// in is gone (f53() == 0: a list shown while that one still closes is closed with it, and the script falls back to
// the menu: in a game, 20 Dec 2026), Ask lists "Begin" / "Not yet" (the menu's own way of showing a list), Begin
// sets kPicked (the next-cycle event takes it from there). Both lead back where the level-up leads. Returns Closed.
esd::Ref AddAsk(esd::Script& s, const talk_menu::Menu& m, std::int64_t first) {
    const esd::Ref closed = s.NewState(m.group, first), ask = s.NewState(m.group, first + 1),
                   begin = s.NewState(m.group, first + 2);
    s.SetStateList(closed, 3, s.NewCommands({Wait()}));
    s.SetStateList(closed, 0, s.NewConditions({s.NewCondition(ask, esd::Equals(esd::Call(53, {}), 0))}));
    s.SetStateList(ask, 1, s.NewCommands({Cmd(20), Row(1, ngplus::kTextBegin), Row(2, ngplus::kTextNotYet)}, {m.show}));
    s.SetStateList(ask, 3, s.NewCommands({Wait()}));
    s.SetStateList(ask, 0, s.NewConditions({s.NewCondition(begin, esd::Equals(esd::Call(23, {}, true), 1)),
                                            s.NewCondition(m.back, esd::Equals(esd::Register0(), 2)),
                                            s.NewCondition(m.back, esd::Equals(esd::Call(53, {}), 0))}));
    s.SetStateList(begin, 1, s.NewCommands({Cmd(11, {ngplus::kPicked, 1})}));
    s.SetStateList(begin, 0, s.NewConditions({s.NewCondition(m.back, esd::True())}));
    return closed;
}

bool EditDoll(esd::Script& s, std::string* why) {
    const std::vector<talk_menu::Menu> menus = talk_menu::LevelUpMenus(s);
    if (menus.empty()) return Fail(why, "the Doll's script has no menu with a level-up");
    for (const talk_menu::Menu& m : menus) {
        const std::int64_t slot = talk_menu::FreeSlot(s, m), first = talk_menu::NextStateId(s, m.group);
        talk_menu::AddRow(s, m, first, slot, ngplus::kTextRow, Flag(ngplus::kWaiting, 1));
        talk_menu::Choose(s, m, slot, AddAsk(s, m, first + 3));
    }
    return true;
}

bool Known(const std::vector<std::uint8_t>& in, const std::vector<std::uint8_t>& out, const char* game, const char* ours,
           const char* what, std::string* why) {
    if (sha256_hex(in.data(), in.size()) != game) return true;
    const std::string got = sha256_hex(out.data(), out.size());
    return got == ours || Fail(why, std::string("the edited ") + what + " are not the known result (" + got + ")");
}
}

bool ngplus_events(std::vector<std::uint8_t>& emevd, std::string* why) {
    constexpr const char* kGame = "5b809fa46c1bb419f5b69e3613051deee4b5eca034bd92f699d60d79193863cc";
    constexpr const char* kOurs = "a0eb2e80bae344f45a95dd0610f2490290e70eac12ea68f97c32abc69f9a0d38";
    auto file = emevd_edit::File::Read(emevd, why);
    if (!file || !EditEvents(*file, why)) return false;
    std::vector<std::uint8_t> out = file->Data();
    if (!emevd_edit::File::Read(out, why)) return false;
    if (!Known(emevd, out, kGame, kOurs, "Dream events", why)) return false;
    emevd = std::move(out);
    return true;
}

bool ngplus_doll_script(std::vector<std::uint8_t>& esd, std::string* why) {
    // 1.09's Doll after Rebirth's edit (rebirth_script.cpp) -> with NG+.
    constexpr const char* kGame = "0bde07e249d86cdd8110edff9b8409d5b9ec03c0f11ad3afa671286599af1a09";
    constexpr const char* kOurs = "1a42eae982f33cf798b298ac3d7185016b5bad4cd0d1f2483fd109376ee0bef1";
    std::vector<std::uint8_t> out = esd;
    if (!talk_menu::Edit(out, why, EditDoll)) return false;
    if (!Known(esd, out, kGame, kOurs, "Doll talk scripts", why)) return false;
    esd = std::move(out);
    return true;
}
