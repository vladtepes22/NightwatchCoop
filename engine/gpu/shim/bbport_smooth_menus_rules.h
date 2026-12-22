// SPDX-License-Identifier: GPL-3.0-or-later
// The pure part of smooth menus (bbport_smooth_menus.cpp; tests/test_smooth_menus.cpp runs it on a made-up render
// context). The idea (blend the last two 30 FPS poses for the capture, put the game's pose back after it) and the limits
// of a step that is motion and not a jump are from BB Vulkan c1b77effd (gpu/shim/bbport_ui_interp, GPL-2.0-or-later);
// the way it finds the nodes is our own.
//
// BB Vulkan keeps pointers to the display objects and has to hear of every one that dies. Here no stored pointer is ever
// followed. A Scaleform render context (MovieImpl +0x5350) lists the nodes changed since its last capture: the snapshot
// being built (+0xd0) has a chain of blocks (+0x28) of {node, change bits}, and a node destroyed takes itself off that
// list (guest +0x8296a). Every node we blend was put back after the capture, so it is a changed node and must stand in
// the list. Only nodes read from the list just now are touched; ours are looked up in it by address and forgotten when
// missing. A new node at an old address carries the "created" bit and is left alone. A capture that is not ours starts a
// new list (another snapshot, a higher count at +0xf0), and everything is forgotten.
#pragma once

#include "bbport_scaleform_logic.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace BbSmoothMenus {

using BbScaleform::Rd;
using BbScaleform::Rd32;
using BbScaleform::u32;
using BbScaleform::u64;
using BbScaleform::u8;

// Context, snapshot, change block, entry page, table, node data (checked in the 1.09 executable: +0x82a70, +0x84bf0,
// +0x84c20, +0xde6a0).
constexpr u64 kCtxCurrent = 0xd0, kCtxCaptured = 0xd8, kCtxCaptures = 0xf0;
constexpr u64 kSnapshotContext = 0x10, kSnapshotChanges = 0x28;
constexpr u64 kBlockNext = 0, kBlockCount = 8, kBlockItems = 0x10;
constexpr u32 kBlockMax = 63;
constexpr int kBlocksMax = 4096;
constexpr u64 kPageSnapshot = 0x18, kPageTable = 0x20, kTablePrevious = 0x18;
constexpr u64 kDataFlags = 0x0a, kDataMatrix = 0x10, kDataColour = 0x50, kDataSize = 0x70;
constexpr u32 kChangeMatrix = 1, kChangeColour = 2;
constexpr u32 kChangeVisible = 4, kChange3D = 0x2000, kChangeCreated = 0x80000000u;
constexpr u32 kChangeNotMotion = kChangeVisible | kChange3D | kChangeCreated;
constexpr u32 kFlagVisible = 1, kFlag3D = 0x200;

/// A node's place (2 x 4, the translation at [3] and [7], in twips: 20 to a stage pixel) and its colour transform
/// (multiply r g b a, add r g b a).
struct Pose {
    float place[8];
    float colour[8];
};
inline bool Same(const float (&a)[8], const float (&b)[8]) { return std::memcmp(a, b, sizeof a) == 0; }

/// A step the timeline drew as motion. BB Vulkan measured the game's 103 .gfx files: 99 of 100 animation steps move at
/// most 16 pixels, the smallest jump to a new layout moves 91. A flip or a big change of size is a cut as well.
inline bool PlaceMoves(const float (&a)[8], const float (&b)[8]) {
    for (int i = 0; i < 8; ++i)
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return false;
    const float dx = b[3] - a[3], dy = b[7] - a[7];
    if (dx * dx + dy * dy > 1600.0f * 1600.0f) return false;
    for (const int i : {0, 1, 4, 5})
        if (std::fabs(b[i] - a[i]) > 0.55f) return false;
    return (a[0] * a[5] - a[1] * a[4]) * (b[0] * b[5] - b[1] * b[4]) >= -1e-6f;
}
inline bool ColourMoves(const float (&a)[8], const float (&b)[8]) {
    for (int i = 0; i < 8; ++i) {
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return false;
        if (std::fabs(b[i] - a[i]) > (i < 4 ? 0.65f : 180.0f)) return false;
    }
    return true;
}

inline void Blend(const float (&a)[8], const float (&b)[8], float t, float (&out)[8]) {
    for (int i = 0; i < 8; ++i) out[i] = a[i] + (b[i] - a[i]) * t;
}
/// The colour never blends down to an alpha the renderer takes for nothing while either end shows something: a visible
/// clip at alpha 0 has crashed the game's mask clear (NW-c679fc2; the floor is Auto-Hide HUD's).
constexpr float kAlphaFloor = 0.02f;
inline void BlendColour(const float (&a)[8], const float (&b)[8], float t, float (&out)[8]) {
    Blend(a, b, t, out);
    if (std::max(a[3], b[3]) > kAlphaFloor) out[3] = std::max(out[3], kAlphaFloor);
}

/// Blending is for frames shorter than the movie's own: at 30 FPS (up to about 35) the game's poses go out as they are.
inline bool BlendWanted(float step, float frame_time) {
    return std::isfinite(step) && std::isfinite(frame_time) && frame_time > 1e-4f && step > 0 && step < frame_time * 0.85f;
}
inline float BlendAt(float remainder, float frame_time) { return std::clamp(remainder / frame_time, 0.0f, 1.0f); }

struct Change {
    u64 entry, slot;
    u32 bits;
};
/// The nodes on `snapshot`'s change list. False: the list is not what we know.
inline bool ReadChanges(u64 snapshot, std::vector<Change>& out) {
    out.clear();
    if (!snapshot) return false;
    int blocks = 0;
    for (u64 b = Rd(snapshot + kSnapshotChanges); b; b = Rd(b + kBlockNext)) {
        const u32 n = Rd32(b + kBlockCount);
        if (n > kBlockMax || ++blocks > kBlocksMax) return false;
        for (u32 i = 0; i < n; ++i) {
            const u64 slot = b + kBlockItems + u64{i} * 16;
            if (const u64 entry = Rd(slot)) out.push_back({entry, slot, Rd32(slot + 8)});
        }
    }
    return true;
}

/// The data of a node just read from a change list, in the snapshot being built (`current`); 0 when it does not hang
/// together. `pending`: the list is the current one, where the node points back at its item.
inline u64 NodeData(const Change& c, u64 current, bool pending) {
    const u64 page = c.entry & BbScaleform::kPageMask;
    const u64 at = c.entry - page;
    if (at < BbScaleform::kPageEntries || (at - BbScaleform::kPageEntries) % BbScaleform::kEntrySize) return 0;
    const u64 i = (at - BbScaleform::kPageEntries) / BbScaleform::kEntrySize;
    if (i >= BbScaleform::kEntriesPerPage || Rd(page + kPageSnapshot) != current) return 0;
    if (pending && Rd(c.entry) != c.slot) return 0;
    const u64 table = Rd(page + kPageTable);
    if (!table) return 0;
    const u64 data = Rd(table + BbScaleform::kTableData + i * 8);
    return data & 1 ? 0 : data;
}
/// Where the last capture's data of the same node is (0: it was not in it).
inline u64 CapturedData(u64 entry) {
    const u64 page = entry & BbScaleform::kPageMask;
    const u64 before = Rd(Rd(page + kPageTable) + kTablePrevious);
    const u64 i = (entry - page - BbScaleform::kPageEntries) / BbScaleform::kEntrySize;
    return before ? Rd(before + BbScaleform::kTableData + i * 8) & ~u64{1} : 0;
}

inline u32 Flags(const u8* data) { return u32(data[kDataFlags]) | u32(data[kDataFlags + 1]) << 8; }
inline bool Drawn2D(u32 flags) { return (flags & kFlagVisible) && !(flags & kFlag3D); }
inline Pose ReadPose(const u8* data) {
    Pose p;
    std::memcpy(p.place, data + kDataMatrix, sizeof p.place);
    std::memcpy(p.colour, data + kDataColour, sizeof p.colour);
    return p;
}
inline const u8* Bytes(u64 a) { return reinterpret_cast<const u8*>(static_cast<std::uintptr_t>(a)); }

struct Counts {
    u64 steps = 0, captures = 0, nodes = 0, jumps = 0, dropped = 0, kept = 0;
};

/// One movie's blend. Every call is made by the thread that holds the movie's lock. `Game` gives the game's own calls:
///   SafeRead(u64 at, void* to, size_t n) -> bool
///   SetPlace(u64 entry, const float (&place)[8]); SetColour(u64 entry, const float (&colour)[8]);
///   Hold(u64 ctx) -> bool, Release(): nobody else makes, changes or destroys a node of the context in between
/// Step and Capture return null, or what was not as expected: the caller then never blends again.
class Movie {
public:
    /// Around the timeline's step to its next frame (`run`): what it moved, from where to where.
    template <typename Game, typename Run>
    const char* Step(Game& game, u64 ctx, u64 root, Counts& counts, Run run) {
        ++steps_;
        tracks_.clear();
        const u64 current = Rd(ctx + kCtxCurrent), captures = Rd(ctx + kCtxCaptures);
        seen_.clear();
        const bool held = game.Hold(ctx);
        const char* wrong = !held ? kBusy : !ReadChanges(current, changes_) ? "the change list before a step" : nullptr;
        for (std::size_t i = 0; !wrong && i < changes_.size(); ++i) {
            if (changes_[i].bits & kChangeCreated) continue;
            const u64 data = NodeData(changes_[i], current, true);
            if (!data) {
                wrong = "a changed node before a step";
                break;
            }
            seen_.push_back({changes_[i].entry, Flags(Bytes(data)), ReadPose(Bytes(data))});
        }
        if (held) game.Release();
        run();
        if (wrong) return wrong;
        if (!game.Hold(ctx)) return kBusy;
        wrong = Stepped(game, ctx, root, current, captures, counts);
        game.Release();
        return wrong;
    }

private:
    static constexpr const char* kBusy = "how long a node takes to change";

    template <typename Game>
    const char* Stepped(Game& game, u64 ctx, u64 root, u64 current, u64 captures, Counts& counts) {
        if (Rd(ctx + kCtxCurrent) != current || Rd(ctx + kCtxCaptures) != captures) return nullptr;
        if (!ReadChanges(current, changes_)) return "the change list after a step";
        std::sort(seen_.begin(), seen_.end(), [](const Seen& a, const Seen& b) { return a.entry < b.entry; });
        for (const Change& c : changes_) {
            if (c.entry == root || (c.bits & kChangeNotMotion) || !(c.bits & (kChangeMatrix | kChangeColour))) continue;
            const u64 data = NodeData(c, current, true);
            if (!data) return Forget("a changed node after a step");
            Track t{c.entry, {}, ReadPose(Bytes(data)), false, false};
            u32 flags = 0;
            const auto s = std::lower_bound(seen_.begin(), seen_.end(), c.entry,
                                            [](const Seen& a, u64 e) { return a.entry < e; });
            if (s != seen_.end() && s->entry == c.entry) {
                t.from = s->pose;
                flags = s->flags;
            } else {
                // Its first change since the capture: the game made a new copy of its data, the old one is the capture's.
                const u64 old = CapturedData(c.entry);
                if (!old) continue;
                u8 bytes[kDataSize];
                if (!game.SafeRead(old, bytes, sizeof bytes) || std::memcmp(bytes, Bytes(data), 8) != 0)
                    return Forget("a node's captured data"); // (its first eight bytes name its class)
                t.from = ReadPose(bytes);
                flags = Flags(bytes);
            }
            if (!Drawn2D(flags) || !Drawn2D(Flags(Bytes(data)))) continue;
            t.place = !Same(t.from.place, t.to.place);
            t.colour = !Same(t.from.colour, t.to.colour);
            if (t.place && !PlaceMoves(t.from.place, t.to.place)) t.place = false, ++counts.jumps;
            if (t.colour && !ColourMoves(t.from.colour, t.to.colour)) t.colour = false, ++counts.jumps;
            if (t.place || t.colour) tracks_.push_back(t);
        }
        std::sort(tracks_.begin(), tracks_.end(), [](const Track& a, const Track& b) { return a.entry < b.entry; });
        snapshot_ = current;
        captures_ = captures;
        ++counts.steps;
        return nullptr;
    }

public:
    /// Around the capture (`run`) at the end of the movie's advance: `remainder` is the time since its last step.
    template <typename Game, typename Run>
    const char* Capture(Game& game, u64 ctx, float remainder, float frame_time, Counts& counts, Run run) {
        const float step = timed_ ? remainder - remainder_ + float(steps_) * frame_time : 0.0f;
        remainder_ = remainder;
        timed_ = true;
        steps_ = 0;
        const u64 current = Rd(ctx + kCtxCurrent), captures = Rd(ctx + kCtxCaptures);
        if (snapshot_ != current || captures_ != captures || !BlendWanted(step, frame_time)) tracks_.clear();
        if (tracks_.empty()) {
            run();
            return nullptr;
        }
        if (!game.Hold(ctx)) {
            run();
            return Forget(kBusy);
        }
        const char* wrong = Blended(game, ctx, current, captures, remainder, frame_time, counts, run);
        game.Release();
        return wrong;
    }

    std::size_t Tracks() const { return tracks_.size(); }

private:
    template <typename Game, typename Run>
    const char* Blended(Game& game, u64 ctx, u64 current, u64 captures, float remainder, float frame_time, Counts& counts,
                        Run run) {
        const char* wrong = ReadChanges(current, changes_) ? nullptr : "the change list before a capture";
        const float at = BlendAt(remainder, frame_time);
        for (std::size_t i = 0; !wrong && i < changes_.size(); ++i) {
            Track* t = Find(changes_[i].entry);
            if (!t || t->shown || (changes_[i].bits & kChangeNotMotion)) continue;
            const u64 data = NodeData(changes_[i], current, true);
            if (!data) {
                wrong = "a blended node before a capture";
                break;
            }
            // Whatever the game's code changed since the step is shown at once, as it is.
            const Pose now = ReadPose(Bytes(data));
            const bool drawn = Drawn2D(Flags(Bytes(data)));
            t->place = t->place && drawn && Same(now.place, t->to.place);
            t->colour = t->colour && drawn && Same(now.colour, t->to.colour);
            if (t->place) {
                Blend(t->from.place, t->to.place, at, t->out.place);
                game.SetPlace(t->entry, t->out.place);
            }
            if (t->colour) {
                BlendColour(t->from.colour, t->to.colour, at, t->out.colour);
                game.SetColour(t->entry, t->out.colour);
            }
            t->shown = t->place || t->colour;
        }
        Prune(counts, &Track::shown);
        run();
        // The nodes are the game's again: found once more, now in the list the capture took with it.
        const u64 next = Rd(ctx + kCtxCurrent), after = Rd(ctx + kCtxCaptures);
        const bool captured = after == captures + 1;
        const u64 list = captured ? Rd(ctx + kCtxCaptured) : after == captures && next == current ? current : 0;
        if (!ReadChanges(list, changes_)) return Forget("the change list after a capture");
        for (const Change& c : changes_) {
            Track* t = Find(c.entry);
            if (!t || t->back) continue;
            const u64 data = NodeData(c, next, !captured);
            if (!data) {
                if (!wrong) wrong = "a blended node after a capture";
                continue;
            }
            const Pose now = ReadPose(Bytes(data));
            if (t->place && !Same(now.place, t->out.place)) t->place = false, ++counts.kept;
            if (t->colour && !Same(now.colour, t->out.colour)) t->colour = false, ++counts.kept;
            if (t->place) game.SetPlace(t->entry, t->to.place);
            if (t->colour) game.SetColour(t->entry, t->to.colour);
            t->back = t->place || t->colour;
            counts.nodes += t->back;
        }
        Prune(counts, &Track::back);
        for (Track& t : tracks_) t.shown = t.back = false;
        snapshot_ = next;
        captures_ = after;
        ++counts.captures;
        return wrong ? Forget(wrong) : nullptr;
    }

    struct Seen {
        u64 entry;
        u32 flags;
        Pose pose;
    };
    struct Track {
        u64 entry; ///< compared with the change list's entries, never followed
        Pose from, to;
        bool place, colour;
        bool shown = false, back = false;
        Pose out{};
    };
    Track* Find(u64 entry) {
        const auto t = std::lower_bound(tracks_.begin(), tracks_.end(), entry,
                                        [](const Track& a, u64 e) { return a.entry < e; });
        return t != tracks_.end() && t->entry == entry ? &*t : nullptr;
    }
    void Prune(Counts& counts, bool Track::*keep) {
        counts.dropped += std::erase_if(tracks_, [&](const Track& t) { return !(t.*keep); });
    }
    const char* Forget(const char* wrong) {
        tracks_.clear();
        return wrong;
    }

    u64 snapshot_ = 0, captures_ = 0;
    std::vector<Track> tracks_; ///< by entry
    std::vector<Seen> seen_;
    std::vector<Change> changes_;
    float remainder_ = 0;
    bool timed_ = false;
    int steps_ = 0;
};

} // namespace BbSmoothMenus
