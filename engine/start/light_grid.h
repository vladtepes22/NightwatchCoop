// SPDX-License-Identifier: GPL-3.0-or-later
// The light grid's tile matched to the scene size (patches.cpp writes it; header only for tests/test_light_grid.cpp).
// The measurements and the choice of a quarter of the frame are droogie/bbhost's (GPL-3.0-or-later,
// src/engine/graphics_patch.cpp "Light grid"); the code and the reading of the game's code below are ours.
//
// What the game does (1.09, offsets in the image):
//   * Its graphics manager's constructor sets the tile: mov dword [rbx + 0x78a8], 128 at 0x2295cb6 and
//     [rbx + 0x78ac], 128 at 0x2295cc0. The only readers are the two below (and the debug menu's entry at 0x22b9465).
//   * Each frame 0x22a5cfd.. cuts the light pass's target (width + twice its guard band, height the same) into
//     ceil(size / tile) tiles a side and those into 3 x 3 jobs (0x513ae80 / 0x513ae84), each a pixel rectangle
//     clamped to the target (0x22a5e3e).
//   * A job (0x22b4660) bins every local light into each tile of its rectangle the light's volume meets (0xea4410:
//     one growing list a tile, no fixed size), then draws each tile under the tile's scissor: its lights by type, a
//     batch of up to 12 (or 4) lights a draw until the list ends (0x22bc720, 0x22bd110, 0x22bdb00, 0x22be4f0).
// So a light over k tiles is drawn k times, and nothing limits the lights of a tile: a larger tile drops none. A
// pixel is shaded by every light of its tile, in the game's own grid too (a 128 pixel tile is larger than most
// lights), so a light adds nothing outside its own reach or the game's tiles would show as squares; with larger
// tiles the same sum is made of fewer, larger draws.
//
// The tile here is the scene over kTilesASide on each axis, never smaller than the game's 128. The 3 x 3 jobs stay:
// with at least 3 tiles a side each job keeps a tile, and a job never has more tiles than the game's own (16 of
// them in all against 135 at 1920x1080), so no job draws more than it could before. One tile for the whole frame
// (the "Light Grid" patches) saves a few more draws but shades the whole frame for every batch: measured slower on
// the GPU by bbhost (a 3070 Ti laptop 83 FPS against 91 with a quarter).
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

namespace lightgrid {

constexpr std::uint64_t kTileWidth = 0x2295cb6, kTileHeight = 0x2295cc0;  // 10 bytes each, the tile at + 6
constexpr std::uint64_t kSitesEnd = kTileHeight + 10;
constexpr char kWidthCode[] = "c783a878000080000000";   // mov dword [rbx + 0x78a8], 128
constexpr char kHeightCode[] = "c783ac78000080000000";  // mov dword [rbx + 0x78ac], 128
constexpr std::uint32_t kGameTile = 128, kLargestTile = 16384;
constexpr unsigned kTilesASide = 4, kFewestTiles = 3, kMostTiles = 16;

struct Tile {
    std::uint32_t w = kGameTile, h = kGameTile;
    bool operator==(const Tile&) const = default;
};

/// The tile for a scene of w x h pixels cut into `a_side` tiles on each axis (rounded up, so the tiles cover the
/// scene), at least the game's 128. A scene without a size keeps the game's tile.
inline Tile TileFor(int w, int h, unsigned a_side = kTilesASide) {
    if (w <= 0 || h <= 0) return {};
    a_side = std::clamp(a_side, kFewestTiles, kMostTiles);
    const auto side = [&](int pixels) {
        return std::clamp((std::uint32_t(pixels) + a_side - 1) / a_side, kGameTile, kLargestTile);
    };
    return {side(w), side(h)};
}

/// BB_LIGHT_GRID: unset, empty or 0 keeps the game's grid (the default until the picture is checked in the game);
/// 1 is a quarter of the scene on each axis; 3..16 that many tiles a side (2 counts as 3: every job needs a tile).
/// Anything else: the game's grid.
inline std::optional<unsigned> TilesASide(std::string_view value) {
    if (value.empty() || value.size() > 2 || value.find_first_not_of("0123456789") != std::string_view::npos)
        return std::nullopt;
    unsigned n = 0;
    for (const char c : value) n = n * 10 + unsigned(c - '0');
    if (n == 0) return std::nullopt;
    if (n == 1) return kTilesASide;
    return std::clamp(n, kFewestTiles, kMostTiles);
}

/// The tiles a side the game cuts `pixels` (target and guard bands) into with a tile of `tile`.
inline std::uint32_t TilesAcross(std::uint32_t pixels, std::uint32_t tile) {
    return tile ? (pixels + tile - 1) / tile : 0;
}

} // namespace lightgrid
