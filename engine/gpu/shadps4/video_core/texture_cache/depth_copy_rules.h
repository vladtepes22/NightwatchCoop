// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: when a guest word copy (the game's texel buffer copy compute shader, 3d5ebf4e:
// dst[i] = src[i], 32-bit words) of a depth buffer's memory into a float color texture's memory
// can be done as one image copy instead of depth image -> guest memory -> color image. The
// texture cache writes an image into memory (TileManager::TileImage) and reads it back
// (DetileImage) with the same layout parameters: the tile mode, array mode, bits per texel,
// samples, bank swizzle, alt tile, pitch and size below. Equal on both sides, the round trip
// gives every texel's 32 bits unchanged, which is what an image copy does. Pure logic, tested
// natively (depth-copy-rules-test).
#pragma once

#include <cstdint>

namespace DepthCopyRules {

struct Surface {
    std::uint64_t address;
    std::uint64_t guest_size;
    std::uint32_t width, height, depth;
    std::uint32_t pitch;
    std::uint32_t num_bits;
    std::uint32_t num_samples;
    std::uint32_t levels, layers;
    std::uint32_t tile_mode, array_mode;
    std::uint32_t bank_swizzle;
    bool alt_tile;
    bool is_depth;
    bool is_float32; // D32 float depth, or R32 float color
    std::uint32_t skip_levels;
};

/// nullptr when the copy of `size` bytes from `src` to `dst` equals an image copy from the depth
/// image `s` to the color image `d` (the bytes past the images' size, if any, are copied as they
/// are by the caller); otherwise why not.
inline const char* Rejection(const Surface& s, const Surface& d, std::uint64_t src,
                             std::uint64_t dst, std::uint64_t size) {
    if (s.address != src || d.address != dst) {
        return "an image does not start where the copy does";
    }
    if (!s.is_depth || d.is_depth) {
        return "not a depth image into a color image";
    }
    if (!s.is_float32 || !d.is_float32 || s.num_bits != 32 || d.num_bits != 32) {
        return "not 32-bit float texels on both sides";
    }
    if (s.guest_size != d.guest_size || size < s.guest_size) {
        return "the copy does not cover both images exactly";
    }
    if (s.width != d.width || s.height != d.height || s.depth != d.depth || s.pitch != d.pitch) {
        return "different size or pitch";
    }
    if (s.num_samples != 1 || d.num_samples != 1 || s.levels != 1 || d.levels != 1 ||
        s.layers != 1 || d.layers != 1 || s.skip_levels != 0 || d.skip_levels != 0) {
        return "not one sample, one level, one layer";
    }
    if (s.tile_mode != d.tile_mode || s.array_mode != d.array_mode ||
        s.bank_swizzle != d.bank_swizzle || s.alt_tile != d.alt_tile) {
        return "different guest tiling";
    }
    return nullptr;
}

} // namespace DepthCopyRules
