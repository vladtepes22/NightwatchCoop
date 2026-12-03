// SPDX-License-Identifier: GPL-3.0-or-later
// Manual NG+'s rewrites (tools/engine/ngplus_script.h): Dream events shaped as 1.09's in -> the expected events out;
// events of another shape refused, untouched. With a game folder as the argument, also the game's own files (their
// results are pinned by hash inside the rewrites).
#include "../tools/engine/emevd_edit.h"
#include "../tools/engine/menu_assets.h"
#include "../tools/engine/ngplus_script.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

using emevd_edit::Instr;
using Bytes = std::vector<std::uint8_t>;

namespace {
std::int32_t B4(int a, int b = 0, int c = 0) { return a | b << 8 | c << 16; }
Instr Flag(std::int32_t f, int on) { return {2003, 2, {f, on}}; }
Instr Init(std::int32_t e) { return {2000, 0, {0, e, 0}}; }

// An empty event script, then the events shaped as the game's Dream (only the lines the rewrite reads).
emevd_edit::File Dream(bool skip_in_ending = false, bool three_endings = true) {
    Bytes b(0x90, 0);
    std::memcpy(b.data(), "EVD\0", 4);
    b[5] = 0xff;
    b[8] = 0xcc;
    const std::uint32_t size = 0x90;
    std::memcpy(b.data() + 0xc, &size, 4);
    for (const std::size_t t : {0x18, 0x28, 0x38, 0x48, 0x58, 0x68, 0x78, 0x88}) {
        const std::uint64_t at = 0x90;
        std::memcpy(b.data() + t, &at, 8);
    }
    std::string why;
    auto f = emevd_edit::File::Read(b, &why);
    assert(f);
    assert(f->AddEvent(0, 0, {Init(12100330)}, &why));
    assert(f->AddEvent(12100160, 0, {Flag(72100133, 0), Flag(72100134, 0)}, &why));
    assert(f->AddEvent(12101802, 0, {{1003, 2, {B4(0, 1), 12101800}}}, &why));
    assert(f->AddEvent(12101852, 0, {{1003, 2, {B4(0, 1), 12101850}}}, &why));
    const std::int32_t ids[] = {12100180, 12100000, 12100002};
    for (int k = 0; k < (three_endings ? 3 : 2); ++k) {
        std::vector<Instr> body{{2000, 2, {0}}, {1003, 6, {B4(0, 1)}}, {2003, 21, {1}}, {2002, 3, {21000010 + k, 0, 10000}},
                                Flag(6604, 1),  Init(12100450),       Init(12100451),     Init(12100452),
                                {1001, 1, {1}}, Flag(21 + k, 1),      Flag(6600 + k, 1),  Flag(6603, 1)};
        if (skip_in_ending && k == 1) body.insert(body.begin(), {1003, 1, {B4(1, 1), 9180}});
        assert(f->AddEvent(ids[k], 0, body, &why));
    }
    return *f;
}

std::size_t Find(const std::vector<Instr>& body, const Instr& i) {
    return std::size_t(std::find(body.begin(), body.end(), i) - body.begin());
}

void Edits() {
    Bytes data = Dream().Data();
    std::string why;
    assert(ngplus_events(data, &why));
    const auto f = emevd_edit::File::Read(data, &why);
    assert(f && f->Has(ngplus::kClearArena) && f->Has(ngplus::kNextCycle));
    const Instr waiting_end{1003, 2, {B4(0, 1), std::int32_t(ngplus::kWaiting)}};
    const Instr skip_on{1003, 1, {B4(1, 1), std::int32_t(ngplus::kOn)}};
    const std::int32_t ids[] = {12100180, 12100000, 12100002};
    for (int k = 0; k < 3; ++k) {
        const std::vector<Instr> body = f->Body(ids[k]);
        assert(body.front() == waiting_end);
        // every next-cycle line behind "skip if kOn"
        for (const Instr& step : {Instr{2003, 21, {1}}, Flag(6604, 1), Init(12100450), Init(12100452), Flag(21 + k, 1),
                                  Flag(6600 + k, 1), Flag(6603, 1)}) {
            const std::size_t at = Find(body, step);
            assert(at < body.size() && at > 0 && body[at - 1] == skip_on);
        }
        // the scene: with kOn the one that warps to Gehrman's fight
        const std::size_t scene = Find(body, Instr{2002, 3, {21000010 + k, 0, 10000}});
        assert(body[scene - 1] == skip_on);
        assert((body[scene - 2] == Instr{2002, 4, {21000010 + k, 0, 2102808, 21, 10000}}));
        // the tail: only with kOn; this ending waits; the arena cleared; saved
        const std::size_t tail = Find(body, Instr{1003, 2, {B4(0, 0), std::int32_t(ngplus::kOn)}});
        assert(tail > scene && tail < body.size());
        const std::int32_t which[] = {std::int32_t(ngplus::kSunrise), std::int32_t(ngplus::kHonoring), std::int32_t(ngplus::kChildhood)};
        for (int j = 0; j < 3; ++j) assert(Find(body, Flag(which[j], j == k)) > tail);
        assert(Find(body, Flag(ngplus::kWaiting, 1)) > tail);
        assert((Find(body, Instr{2004, 5, {2100600, 0}}) > tail));
        assert((body.back() == Instr{2000, 5, {0}}));
    }
    for (const std::int64_t e : {12101802, 12101852}) assert(f->Body(e).front() == waiting_end && f->Body(e).size() == 2);
    const std::vector<Instr> gehrman = f->Body(12100160);
    assert(gehrman.size() == 5 && (gehrman[0] == Instr{1003, 1, {B4(2, 0), std::int32_t(ngplus::kWaiting)}}));
    const std::vector<Instr> start = f->Body(0);
    assert(start.size() == 3 && start[1] == Init(std::int32_t(ngplus::kClearArena)) && start[2] == Init(std::int32_t(ngplus::kNextCycle)));
    // the next cycle: host only, once the Doll was asked; the ending flag last in each branch
    const std::vector<Instr> next = f->Body(ngplus::kNextCycle);
    assert(Find(next, Instr{1003, 6, {B4(0, 1)}}) < Find(next, Flag(ngplus::kPicked, 0)));
    for (int k = 0; k < 3; ++k) {
        const std::size_t label = Find(next, Instr{1014, k, {}});
        assert(label < next.size() && next[label + 2] == (Instr{2003, 21, {1}}) && next[label + 6] == Flag(21 + k, 1));
    }

    // already edited: refused, untouched
    Bytes again = data;
    assert(!ngplus_events(again, &why) && again == data);
}

void Refusals() {
    std::string why;
    for (const auto& f : {Dream(true), Dream(false, false)}) {
        Bytes data = f.Data();
        const Bytes before = data;
        why.clear();
        assert(!ngplus_events(data, &why) && !why.empty() && data == before);
    }
    Bytes junk(0x200, 0);
    assert(!ngplus_events(junk, &why));
}

Bytes ReadFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

// The game's own files: the edits succeed (each checks its pinned result for 1.09's file).
void Game(const std::filesystem::path& game) {
    const Bytes events = ReadFile(game / "dvdroot_ps4/event/m21_00_00_00.emevd.dcx");
    assert(!events.empty());
    const menu_assets::Dcx out = menu_assets::DcxRead(menu_assets::DreamEvents(events));
    assert(emevd_edit::File::Read(out.data, nullptr)->Has(ngplus::kNextCycle));
    const Bytes doll = ReadFile(game / "dvdroot_ps4/script/talk/m21_00_00_00.talkesdbnd.dcx");
    assert(!doll.empty() && !menu_assets::DollScripts(doll).empty());
    std::puts("game files: ok");
}
}

int main(int argc, char** argv) {
    Edits();
    Refusals();
    if (argc > 1) Game(argv[1]);
    std::puts("ngplus script: ok");
    return 0;
}
