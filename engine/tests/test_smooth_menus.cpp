// SPDX-License-Identifier: GPL-3.0-or-later
// Smooth menus' blend (shim/bbport_smooth_menus_rules.h) on a made-up Scaleform render context: one entry page, a table
// per snapshot, change lists, copy on write, captures and destroyed nodes as the game's code has them.
#include "bbport_smooth_menus_rules.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <memory>
#include <set>

using namespace BbSmoothMenus;
using BbScaleform::Wr;
using BbScaleform::Wr32;

namespace {
constexpr float kFrame = 1.0f / 30.0f;

u64 At(const void* p) { return reinterpret_cast<u64>(p); }

struct World {
    struct alignas(4096) PageMemory { u8 b[4096]; };
    struct Snapshot { alignas(16) u8 head[0xa0]{}; alignas(16) u8 table[0x268]{}; alignas(16) u8 block[0x400]{}; };
    std::unique_ptr<PageMemory> page{new PageMemory{}};
    alignas(16) u8 ctx[0x200]{};
    std::vector<std::unique_ptr<Snapshot>> snapshots;
    std::vector<std::unique_ptr<std::array<u8, kDataSize>>> data;
    std::set<u64> dead;
    std::vector<std::pair<u64, Pose>> shown; // what the last capture took
    int wrote = 0, dead_touched = 0;
    bool refuse_read = false, busy = false;
    int held = 0;

    World() { NewSnapshot(); }
    u64 Ctx() const { return At(ctx); }
    u64 Entry(int i) const { return At(page->b) + BbScaleform::kPageEntries + u64(i) * BbScaleform::kEntrySize; }
    Snapshot& Now() { return *snapshots.back(); }
    u64 Slot(int i) { return At(Now().table) + BbScaleform::kTableData + u64(i) * 8; }
    u64 Data(int i) { return Rd(Slot(i)); }
    Pose Now(int i) { return ReadPose(Bytes(Data(i))); }

    void NewSnapshot() {
        auto s = std::make_unique<Snapshot>();
        Wr(At(s->head) + kSnapshotContext, Ctx());
        Wr(At(s->head) + kSnapshotChanges, At(s->block));
        if (!snapshots.empty()) {
            std::memcpy(s->table + 0x28, Now().table + 0x28, 0x240);
            Wr(At(s->table) + kTablePrevious, At(Now().table));
        }
        Wr(At(page->b) + kPageSnapshot, At(s->head));
        Wr(At(page->b) + kPageTable, At(s->table));
        Wr(Ctx() + kCtxCurrent, At(s->head));
        snapshots.push_back(std::move(s));
    }
    u8* Writable(u64 entry, u32 bits) { // +0x82a70
        dead_touched += int(dead.count(entry));
        const int i = int((entry - Entry(0)) / BbScaleform::kEntrySize);
        if (const u64 item = Rd(entry)) {
            Wr32(item + 8, Rd32(item + 8) | bits);
        } else {
            Copy(i);
            const u64 block = At(Now().block);
            const u32 n = Rd32(block + kBlockCount);
            const u64 slot = block + kBlockItems + u64{n} * 16;
            Wr32(block + kBlockCount, n + 1);
            Wr(slot, entry);
            Wr32(slot + 8, bits);
            Wr(entry, slot);
        }
        return reinterpret_cast<u8*>(Data(i));
    }
    void Copy(int i) {
        data.push_back(std::make_unique<std::array<u8, kDataSize>>());
        if (const u64 old = Data(i)) std::memcpy(data.back()->data(), Bytes(old), kDataSize);
        Wr(Slot(i), At(data.back()->data()));
    }
    void Create(int i, float x, float alpha) {
        dead.erase(Entry(i));
        Wr(Slot(i), 0);
        Wr(Entry(i), 0);
        u8* d = Writable(Entry(i), kChangeCreated);
        Wr(At(d), 0x1234);
        d[kDataFlags] = 1;
        const float place[8] = {1, 0, 0, x, 0, 1, 0, 0}, colour[8] = {1, 1, 1, alpha, 0, 0, 0, 0};
        std::memcpy(d + kDataMatrix, place, 32);
        std::memcpy(d + kDataColour, colour, 32);
    }
    void Destroy(int i) { // +0x82790
        if (const u64 item = Rd(Entry(i))) Wr(item, 0), Wr32(item + 8, 0xdead);
        Wr(Slot(i), Data(i) | 1);
        std::memset(page->b + BbScaleform::kPageEntries + std::size_t(i) * BbScaleform::kEntrySize, 0xdd, 56);
        dead.insert(Entry(i));
    }
    void Move(int i, float x) {
        float place[8];
        std::memcpy(place, Bytes(Data(i)) + kDataMatrix, 32);
        place[3] = x;
        SetPlace(Entry(i), place);
        --wrote;
    }
    void Fade(int i, float a) {
        float colour[8];
        std::memcpy(colour, Bytes(Data(i)) + kDataColour, 32);
        colour[3] = a;
        SetColour(Entry(i), colour);
        --wrote;
    }
    void Take() { // +0x84c20
        shown.clear();
        for (int i = 0; i < 72; ++i)
            if (Data(i) && !(Data(i) & 1)) shown.emplace_back(Entry(i), Now(i));
        const u64 block = At(Now().block), taken = At(Now().head);
        for (u32 n = 0; n < Rd32(block + kBlockCount); ++n)
            if (const u64 e = Rd(block + kBlockItems + u64{n} * 16)) Wr(e, 0);
        NewSnapshot();
        Wr(Ctx() + kCtxCaptured, taken);
        Wr(Ctx() + kCtxCaptures, Rd(Ctx() + kCtxCaptures) + 1);
    }
    float ShownX(int i) const {
        for (const auto& [e, p] : shown) if (e == Entry(i)) return p.place[3];
        return -1;
    }
    float ShownAlpha(int i) const {
        for (const auto& [e, p] : shown) if (e == Entry(i)) return p.colour[3];
        return -1;
    }
    // The game's calls, as Movie makes them.
    bool Hold(u64 context) {
        assert(context == Ctx() && held == 0);
        if (busy) return false;
        ++held;
        return true;
    }
    void Release() { assert(held-- == 1); }
    bool SafeRead(u64 at, void* to, std::size_t n) {
        if (refuse_read) return false;
        std::memcpy(to, Bytes(at), n);
        return true;
    }
    void SetPlace(u64 entry, const float (&place)[8]) { ++wrote, std::memcpy(Writable(entry, 1) + kDataMatrix, place, 32); }
    void SetColour(u64 entry, const float (&colour)[8]) { ++wrote, std::memcpy(Writable(entry, 2) + kDataColour, colour, 32); }
};

struct Player {
    World w;
    Movie m;
    Counts c;
    float t = 0;
    const char* Step(auto run) { 
        t -= kFrame;
        return m.Step(w, w.Ctx(), w.Entry(0), c, [&] { assert(w.held == 0), run(); }); // (other threads' changes go on)
    }
    const char* Show(auto also) { return m.Capture(w, w.Ctx(), t, kFrame, c, [&] { also(); w.Take(); }); }
    const char* Show() { return Show([] {}); }
};
bool Near(float a, float b) { return std::fabs(a - b) < 0.02f; }

/// A movie at 120 FPS with node 1 at x = 100 (alpha 1), shown once.
std::unique_ptr<Player> Start() {
    auto p = std::make_unique<Player>();
    p->w.Create(0, 0, 1);
    p->w.Create(1, 100, 1);
    p->w.Create(2, 500, 1);
    assert(!p->Show());
    p->t += kFrame / 4;
    return p;
}
void Tick(Player& p) { p.t += kFrame / 4; }

void Smooth() {
    auto p = Start();
    p->t = kFrame;
    assert(!p->Show());
    p->t = kFrame + kFrame / 4;
    assert(!p->Step([&] { p->w.Move(1, 140), p->w.Fade(1, 0.6f), p->w.Move(0, 7); }));
    assert(p->m.Tracks() == 1); // the root is not ours
    for (int q = 1; q <= 3; ++q) {
        assert(!p->Show());
        assert(Near(p->w.ShownX(1), 100 + 10.0f * float(q)) && Near(p->w.ShownAlpha(1), 1 - 0.1f * float(q)));
        assert(p->w.Now(1).place[3] == 140 && p->w.Now(1).colour[3] == 0.6f); // the game's own pose is back
        Tick(*p);
    }
    // The next step goes on from the game's pose, not from a blended one.
    assert(!p->Step([&] { p->w.Move(1, 180); }));
    assert(!p->Show());
    assert(Near(p->w.ShownX(1), 140) && p->w.ShownAlpha(1) == 0.6f);
    Tick(*p);
    assert(!p->Show() && Near(p->w.ShownX(1), 150));
    Tick(*p), Tick(*p), Tick(*p);
    // Motion over: the last pose is shown exactly, then nothing changes any more.
    assert(!p->Step([] {}));
    assert(p->m.Tracks() == 0 && !p->Show() && p->w.ShownX(1) == 180);
    const int wrote = p->w.wrote;
    Tick(*p);
    assert(!p->Show() && p->w.wrote == wrote && p->c.kept == 0);
}

void ThirtyFps() {
    auto p = Start();
    for (int i = 1; i < 6; ++i) {
        p->t = kFrame * 1.02f;
        assert(!p->Step([&] { p->w.Move(1, 100 + 10.0f * float(i)); }) && !p->Show());
        assert(p->w.ShownX(1) == 100 + 10.0f * float(i));
    }
    assert(p->w.wrote == 0);
}

std::unique_ptr<Player> Moving() {
    auto p = Start();
    p->t = kFrame;
    assert(!p->Show());
    p->t = kFrame * 1.25f;
    assert(!p->Step([&] { p->w.Move(1, 140), p->w.Move(2, 520); }) && !p->Show() && p->m.Tracks() == 2);
    Tick(*p);
    return p;
}

void Lifetime() {
    { // destroyed between frames
        auto p = Moving();
        p->w.Destroy(1);
        assert(!p->Show() && p->m.Tracks() == 1 && p->w.dead_touched == 0 && Near(p->w.ShownX(2), 510));
    }
    { // destroyed inside the capture, before the snapshot is taken
        auto p = Moving();
        assert(!p->Show([&] { p->w.Destroy(1); }) && p->m.Tracks() == 1 && p->w.dead_touched == 0);
    }
    { // destroyed, and a new node at its address
        auto p = Moving();
        p->w.Destroy(1);
        p->w.Create(1, 140, 1);
        assert(!p->Show() && p->w.ShownX(1) == 140 && p->m.Tracks() == 1);
    }
    { // destroyed in the timeline's step
        auto p = Moving();
        p->t = kFrame * 1.02f; // (last shown at 0.25)
        assert(!p->Step([&] { p->w.Move(1, 170), p->w.Destroy(1), p->w.Move(2, 540); }) && !p->Show());
        assert(p->m.Tracks() == 1 && p->w.dead_touched == 0);
    }
    { // another capture came between: everything is forgotten, the movie shows its own poses
        auto p = Moving();
        p->w.Take();
        p->w.Destroy(1);
        const int wrote = p->w.wrote;
        assert(!p->Show() && p->m.Tracks() == 0 && p->w.wrote == wrote && p->w.ShownX(2) == 520);
    }
}

void GameChangesWin() {
    { // set by the game's code after the step: shown at once
        auto p = Moving();
        p->w.Move(1, 131);
        assert(!p->Show() && p->w.ShownX(1) == 131 && p->w.Now(1).place[3] == 131);
    }
    { // hidden
        auto p = Moving();
        p->w.Writable(p->w.Entry(1), kChangeVisible)[kDataFlags] = 0;
        assert(!p->Show() && p->w.Now(1).place[3] == 140 && p->m.Tracks() == 1);
    }
    { // changed while the capture runs: left as it is
        auto p = Moving();
        assert(!p->Show([&] { p->w.Move(1, 133); }) && p->w.Now(1).place[3] == 133 && p->c.kept == 1);
    }
    { // changed between two steps, then stepped: the blend starts at the changed pose
        auto p = Moving();
        p->w.Move(1, 160);
        assert(!p->Show());
        p->t = kFrame * 1.25f; // (last shown at 0.5)
        assert(!p->Step([&] { p->w.Move(1, 180); }) && !p->Show() && Near(p->w.ShownX(1), 165));
    }
}

void Broken() {
    {
        auto p = Moving();
        Wr32(At(p->w.Now().block) + kBlockCount, 64);
        const int wrote = p->w.wrote;
        World& w = p->w;
        assert(p->m.Capture(w, w.Ctx(), p->t, kFrame, p->c, [] {}) && p->w.wrote == wrote && p->m.Tracks() == 0);
    }
    {
        auto p = Moving();
        Wr(p->w.Entry(1), 0x40); // does not point back at its item
        World& w = p->w;
        assert(p->m.Capture(w, w.Ctx(), p->t, kFrame, p->c, [] {}) && p->m.Tracks() == 0);
        assert(p->w.Now(2).place[3] == 520); // what was blended before it is still put back
    }
    {
        auto p = Start();
        p->w.refuse_read = true;
        assert(p->Step([&] { p->w.Move(1, 120); }) && p->m.Tracks() == 0);
    }
    { // the nodes stay busy: the movie runs on without a blend
        auto p = Moving();
        p->w.busy = true;
        const int wrote = p->w.wrote;
        bool ran = false;
        assert(p->Show([&] { ran = true; }) && ran && p->w.wrote == wrote && p->m.Tracks() == 0);
        ran = false;
        assert(p->Step([&] { ran = true; }) && ran);
    }
    { // the capture refused (context shutting down): put back in the same snapshot
        auto p = Moving();
        World& w = p->w;
        assert(!p->m.Capture(w, w.Ctx(), p->t, kFrame, p->c, [] {}) && w.Now(1).place[3] == 140);
    }
}

void Rules() {
    const float a[8] = {1, 0, 0, 0, 0, 1, 0, 0}, near[8] = {1, 0, 0, 1599, 0, 1, 0, 0}, far[8] = {1, 0, 0, 1601, 0, 1, 0, 0};
    const float flip[8] = {-0.4f, 0, 0, 0, 0, 1, 0, 0}, small[8] = {0.1f, 0, 0, 0, 0, 1, 0, 0}, nan[8] = {NAN};
    assert(PlaceMoves(a, near) && !PlaceMoves(a, far) && !PlaceMoves(small, flip) && !PlaceMoves(a, nan));
    const float clear[8] = {1, 1, 1, 0}, half[8] = {1, 1, 1, 0.5f}, full[8] = {1, 1, 1, 1};
    assert(ColourMoves(clear, half) && !ColourMoves(clear, full));
    float out[8];
    BlendColour(clear, half, 0, out);
    assert(out[3] == kAlphaFloor);
    BlendColour(clear, clear, 0.5f, out);
    assert(out[3] == 0);
    assert(BlendWanted(kFrame / 2, kFrame) && !BlendWanted(kFrame, kFrame) && !BlendWanted(0, kFrame) && !BlendWanted(NAN, kFrame));
}
} // namespace

int main() {
    Rules();
    Smooth();
    ThirtyFps();
    Lifetime();
    GameChangesWin();
    Broken();
    std::puts("smooth menus: ok");
}
