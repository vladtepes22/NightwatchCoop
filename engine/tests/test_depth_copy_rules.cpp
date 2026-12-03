// SPDX-License-Identifier: GPL-2.0-or-later
// The game's depth buffer word copy as one image copy (video_core/texture_cache/depth_copy_rules.h).
#include <cstdio>

#include "video_core/texture_cache/depth_copy_rules.h"

namespace {
using DepthCopyRules::Rejection;
using DepthCopyRules::Surface;

// As seen in Central Yharnam: the 1080p D32 depth buffer (tile index 0, 2D thin, pitch 2048) and
// the R32 float texture the game copies it into; the copy is 0xb70000 bytes (the stencil past it).
constexpr std::uint64_t Src = 0x10573f0000, Dst = 0x1071fd0000, Size = 0xb70000;
Surface Depth() {
    return {.address = Src, .guest_size = 0x900000, .width = 1920, .height = 1080, .depth = 1,
            .pitch = 2048, .num_bits = 32, .num_samples = 1, .levels = 1, .layers = 1,
            .tile_mode = 0, .array_mode = 4, .bank_swizzle = 0, .alt_tile = false,
            .is_depth = true, .is_float32 = true, .skip_levels = 0};
}
Surface Color() {
    Surface s = Depth();
    s.address = Dst;
    s.is_depth = false;
    return s;
}

int Failures() {
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    const auto accepted = [](const Surface& s, const Surface& d, std::uint64_t src = Src,
                             std::uint64_t dst = Dst, std::uint64_t size = Size) {
        return Rejection(s, d, src, dst, size) == nullptr;
    };
    expect(accepted(Depth(), Color()), "same layout: one image copy");
    expect(accepted(Depth(), Color(), Src, Dst, 0x900000), "a copy of exactly the images");
    expect(!accepted(Depth(), Color(), Src, Dst, 0x8ff000), "a copy shorter than the images");
    expect(!accepted(Depth(), Color(), Src + 0x1000, Dst), "a copy not from the depth's start");
    expect(!accepted(Depth(), Color(), Src, Dst + 0x1000), "a copy not to the texture's start");
    expect(!accepted(Color(), Depth(), Dst, Src), "color into depth");
    expect(!accepted(Depth(), [] { auto d = Color(); d.is_depth = true; d.address = Dst; return d; }()),
           "depth into depth");
    const auto changed = [&](auto change) {
        Surface d = Color();
        change(d);
        return accepted(Depth(), d);
    };
    expect(!changed([](Surface& d) { d.tile_mode = 14; }), "another tile mode");
    expect(!changed([](Surface& d) { d.array_mode = 2; }), "another array mode");
    expect(!changed([](Surface& d) { d.bank_swizzle = 1; }), "another bank swizzle");
    expect(!changed([](Surface& d) { d.alt_tile = true; }), "alt tile on one side");
    expect(!changed([](Surface& d) { d.pitch = 1920; }), "another pitch");
    expect(!changed([](Surface& d) { d.width = 1280; }), "another width");
    expect(!changed([](Surface& d) { d.height = 720; }), "another height");
    expect(!changed([](Surface& d) { d.guest_size = 0x800000; }), "another guest size");
    expect(!changed([](Surface& d) { d.is_float32 = false; }), "not a 32-bit float texture");
    expect(!changed([](Surface& d) { d.num_bits = 64; }), "64-bit texels");
    expect(!changed([](Surface& d) { d.num_samples = 4; }), "multisampled");
    expect(!changed([](Surface& d) { d.levels = 2; }), "mipmapped");
    expect(!changed([](Surface& d) { d.layers = 2; }), "layered");
    expect(!changed([](Surface& d) { d.skip_levels = 1; }), "a reduced texture");
    return failures;
}
} // namespace

int main() {
    const int failures = Failures();
    std::printf(failures ? "depth-copy-rules-test: %d failed\n" : "depth-copy-rules-test: ok\n",
                failures);
    return failures ? 1 : 0;
}
