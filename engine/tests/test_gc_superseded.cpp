// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of the rule for render targets the game has left (texture_cache/gc_superseded.h).
#include <cassert>
#include <cstdio>
#include <vector>
#include "gpu/shadps4/video_core/texture_cache/gc_superseded.h"

using namespace VideoCore::GcSuperseded;

namespace {
constexpr u64 MiB = 1024 * 1024;

Target Make(u64 begin, u64 size, u64 written) {
    return {.memory = {begin, begin + size}, .written = written, .last_used = written,
            .gpu_written = true};
}
Overwrite By(const Target& t) {
    return {t.memory, t.written, t.padding};
}
bool Gone(const Target& t, std::vector<Overwrite> writes) {
    return Superseded(t, writes);
}

/// The cache as the collector sees it: targets, and what freed ones wrote over the others.
struct Cache {
    struct Entry {
        Target target;
        std::vector<Overwrite> lost;
    };
    std::vector<Entry> images;

    bool IsSuperseded(std::size_t i) const {
        auto writes = images[i].lost;
        for (std::size_t j = 0; j < images.size(); ++j) {
            if (j != i && Overwrites(images[j].target, images[i].target.last_used)) {
                writes.push_back(By(images[j].target));
            }
        }
        return Superseded(images[i].target, writes);
    }
    void Free(std::size_t i) {
        const Target freed = images[i].target;
        images.erase(images.begin() + std::ptrdiff_t(i));
        for (auto& image : images) {
            if (Overwrites(freed, image.target.last_used)) {
                image.lost.push_back(By(freed));
            }
        }
    }
    u64 Bytes() const {
        u64 bytes = 0;
        for (const auto& image : images) {
            bytes += image.target.memory.end - image.target.memory.begin;
        }
        return bytes;
    }
};
} // namespace

int main() {
    const Target old = Make(0x100000, 0x400000, 100);
    const Target over = Make(0x100000, 0x400000, 200);

    // Written over whole, by one image or several, exactly or shifted.
    assert(Gone(old, {By(over)}));
    assert(Gone(old, {By(Make(0x80000, 0x500000, 200))}));
    assert(Gone(old, {By(Make(0x300000, 0x300000, 300)), By(Make(0x0, 0x200000, 200)),
                      By(Make(0x180000, 0x200000, 250))}));
    // Not whole: a page left at either end, or a hole (also behind a long early one).
    assert(!Gone(old, {}));
    assert(!Gone(old, {By(Make(0x101000, 0x400000, 200))}));
    assert(!Gone(old, {By(Make(0x0, 0x4ff000, 200))}));
    assert(!Gone(old, {By(Make(0x0, 0x300000, 200)), By(Make(0x100000, 0x1000, 200)),
                       By(Make(0x301000, 0x300000, 200))}));

    // Only writes after its last use count: an earlier one, the same submission, and a last use
    // later than its own last write (it was read since) keep it.
    assert(!Gone(old, {By(Make(0x100000, 0x400000, 99))}));
    assert(!Gone(old, {By(Make(0x100000, 0x400000, 100))}));
    Target read_later = old;
    read_later.last_used = 250;
    assert(!Gone(read_later, {By(over)}));

    // What counts as a write. Made or found but never written, or only in part (one mip or layer,
    // an upload: `written` is not set by those).
    assert(Overwrites(over, 100));
    Target t = over;
    t.written = 0;
    assert(!Overwrites(t, 0));
    t = over;
    t.gpu_written = false;
    assert(!Overwrites(t, 100));
    t = over;
    t.depth = true;
    assert(!Overwrites(t, 100));
    t = over;
    t.multisampled = true;
    assert(!Overwrites(t, 100));

    // A write to all of an image: every mip and layer, or an unknown part of one that has one of
    // each (a pass into a scene proxy, a storage view without its range).
    {
        const Subresources first{0, 0, 1, 1}, second_mip{1, 0, 1, 1}, second_layer{0, 1, 1, 1},
            cube{0, 0, 1, 6}, mips{0, 0, 4, 1};
        static_assert(WritesAll(nullptr, 1, 1));
        static_assert(!WritesAll(nullptr, 2, 1) && !WritesAll(nullptr, 1, 6));
        assert(WritesAll(&first, 1, 1));
        assert(!WritesAll(&first, 4, 1) && !WritesAll(&first, 1, 6));
        assert(!WritesAll(&second_mip, 4, 1) && !WritesAll(&second_layer, 1, 6));
        assert(WritesAll(&cube, 1, 6) && !WritesAll(&cube, 4, 6));
        assert(WritesAll(&mips, 4, 1));
    }
    // A target in use through its proxy alone: its last use moves on (bindings mark the image,
    // whichever of the two they read), so writes before that say nothing.
    {
        Target proxied = old;
        proxied.last_used = 400;
        assert(!Gone(proxied, {By(over)}));
        assert(Gone(proxied, {By(Make(0x100000, 0x400000, 401))}));
    }

    // Images the rule never frees, written over or not.
    const auto kept = [&](auto change) {
        Target image = old;
        change(image);
        return !Gone(image, {By(over)});
    };
    assert(kept([](Target& i) { i.gpu_written = false; }));
    assert(kept([](Target& i) { i.depth = true; }));
    assert(kept([](Target& i) { i.multisampled = true; }));
    assert(kept([](Target& i) { i.tiled = false; }));       // the CPU may read it
    assert(kept([](Target& i) { i.guest_wrote = true; }));  // GcEvict::Decide's, as before
    assert(kept([](Target& i) { i.referenced = true; }));   // bound, presented, readback
    assert(kept([](Target& i) { i.memory.end = i.memory.begin; }));

    // Padding: a small image inside a big one's could lie where no texel does.
    Target padded = over;
    padded.padding = 0x20000;
    assert(Gone(old, {By(padded)}));
    assert(!Gone(Make(0x4e0000, 0x20000, 100), {By(padded)}));
    assert(Gone(Make(0x4e0000 - 0x1000, 0x21000, 100), {By(padded)}));

    // The covering image goes first: what it wrote still counts, and in the order of the writes.
    {
        Cache c{{{old, {}}, {over, {}}}};
        c.Free(1);
        assert(c.IsSuperseded(0));
        // Used again since: the note is older than its contents, it stays.
        c.images[0].target.written = c.images[0].target.last_used = 300;
        assert(!c.IsSuperseded(0));
    }
    // Freeing the older one says nothing about the newer.
    {
        Cache c{{{old, {}}, {over, {}}}};
        c.Free(0);
        assert(!c.IsSuperseded(0));
    }

    // The tour of 30 Dec: ten layouts of 14 targets over 359 MiB, each a little further on.
    {
        Cache c;
        for (u64 layout = 0; layout < 10; ++layout) {
            u64 at = 0x1055400000 + layout * 0x30000;
            for (u64 i = 0; i < 28; ++i) {
                const u64 size = i % 2 ? 8 * MiB + 0x40000 : 16 * MiB + 0x80000;
                Target target = Make(at, size, 1000 * (layout + 1) + i);
                target.padding = size / 136; // 1080 lines of 1088
                c.images.push_back({target, {}});
                at += size;
            }
        }
        const u64 before = c.Bytes();
        // In any order: here the newest that may go first, the order that needs the notes.
        for (bool any = true; any;) {
            any = false;
            for (std::size_t i = c.images.size(); i-- > 0;) {
                if (c.IsSuperseded(i)) {
                    assert(c.images[i].target.written < 10000); // never one of the last layout
                    c.Free(i);
                    any = true;
                    break;
                }
            }
        }
        // The last layout, and of each older one at most the target that starts before it.
        assert(before > 3300 * MiB);
        assert(c.images.size() >= 28 && c.images.size() <= 28 + 9);
        assert(c.Bytes() < 520 * MiB);
    }

    static_assert(CouldShow(FirstUse::Read) && CouldShow(FirstUse::LoadBlended) &&
                  CouldShow(FirstUse::LoadDrawn));
    static_assert(!CouldShow(FirstUse::Clear) && !CouldShow(FirstUse::Write) &&
                  !CouldShow(FirstUse::GuestData));
    std::printf("gc-superseded-test: ok\n");
    return 0;
}
