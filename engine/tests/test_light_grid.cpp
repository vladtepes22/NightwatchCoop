// SPDX-License-Identifier: GPL-3.0-or-later
// The light grid's tile for a scene size (start/light_grid.h): sizes to tiles, and what the game then cuts.
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "start/light_grid.h"

namespace {
using namespace lightgrid;

int Failures() {
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    // A quarter of the scene on each axis.
    expect(TileFor(1920, 1080) == Tile{480, 270}, "1920x1080: 480x270");
    expect(TileFor(2560, 1440) == Tile{640, 360}, "2560x1440: 640x360");
    expect(TileFor(3840, 2160) == Tile{960, 540}, "3840x2160: 960x540");
    expect(TileFor(1280, 800) == Tile{320, 200}, "1280x800: 320x200");
    expect(TileFor(1280, 720) == Tile{320, 180}, "1280x720: 320x180");
    expect(TileFor(3440, 1440) == Tile{860, 360}, "3440x1440: 860x360");
    expect(TileFor(5120, 1440) == Tile{1280, 360}, "5120x1440: 1280x360");
    // Rounded up: four tiles cover the scene.
    expect(TileFor(1366, 768) == Tile{342, 192}, "1366x768: 342x192, rounded up");
    expect(TileFor(1921, 1081) == Tile{481, 271}, "an odd size rounds up");
    // Never smaller than the game's tile; no size, the game's tile.
    expect(TileFor(640, 360) == Tile{160, 128}, "640x360: the height keeps the game's 128");
    expect(TileFor(320, 180) == Tile{128, 128}, "a small scene keeps the game's tile");
    expect(TileFor(0, 1080) == Tile{} && TileFor(1920, 0) == Tile{} && TileFor(-5, -5) == Tile{},
           "no size: the game's tile");
    expect(Tile{}.w == kGameTile && Tile{}.h == kGameTile, "the game's tile is 128x128");
    expect(TileFor(1 << 20, 1 << 20) == Tile{kLargestTile, kLargestTile}, "a huge scene stops at the largest tile");
    // Tiles a side for experiments: at least 3 (every one of the game's 3 x 3 jobs keeps a tile), at most 16.
    expect(TileFor(1920, 1080, 8) == Tile{240, 135}, "8 a side: 240x135");
    expect(TileFor(1920, 1080, 3) == Tile{640, 360}, "3 a side: 640x360");
    expect(TileFor(1920, 1080, 1) == TileFor(1920, 1080, 3), "fewer than 3 a side is 3");
    expect(TileFor(3840, 2160, 99) == TileFor(3840, 2160, 16), "more than 16 a side is 16");

    // What the game cuts with the tile: ceil(pixels / tile), never fewer than its 3 jobs a side, never more tiles
    // than its own grid had.
    const int sizes[][2] = {{1280, 720}, {1280, 800}, {1366, 768}, {1600, 900}, {1920, 1080}, {1920, 1200},
                            {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}, {5120, 1440}, {5120, 2880},
                            {7680, 4320}, {960, 540}, {853, 480}, {1477, 831}};
    for (const auto& s : sizes) {
        for (unsigned a_side = kFewestTiles; a_side <= kMostTiles; ++a_side) {
            const Tile t = TileFor(s[0], s[1], a_side);
            for (const std::uint32_t guard : {0u, 8u, 64u}) {
                const std::uint32_t across = TilesAcross(std::uint32_t(s[0]) + 2 * guard, t.w);
                const std::uint32_t down = TilesAcross(std::uint32_t(s[1]) + 2 * guard, t.h);
                expect(across >= 3 && down >= 3, "every job of the game's 3 x 3 keeps a tile");
                expect(across <= TilesAcross(std::uint32_t(s[0]) + 2 * guard, kGameTile) &&
                           down <= TilesAcross(std::uint32_t(s[1]) + 2 * guard, kGameTile),
                       "never more tiles than the game's own grid");
                expect(std::uint64_t(across) * t.w >= std::uint32_t(s[0]) + 2 * guard &&
                           std::uint64_t(down) * t.h >= std::uint32_t(s[1]) + 2 * guard,
                       "the tiles cover the target");
            }
        }
    }
    expect(TilesAcross(1920, TileFor(1920, 1080).w) == 4 && TilesAcross(1080, TileFor(1920, 1080).h) == 4,
           "1920x1080 is 4 x 4 tiles (the game's 128: 15 x 9)");
    expect(TilesAcross(1920, kGameTile) == 15 && TilesAcross(1080, kGameTile) == 9, "the game's grid at 1920x1080");

    // BB_LIGHT_GRID.
    expect(!TilesASide("") && !TilesASide("0") && !TilesASide("00"), "unset or 0: the game's grid");
    expect(TilesASide("1") == kTilesASide, "1: a quarter of the scene");
    expect(TilesASide("2") == 3u && TilesASide("3") == 3u && TilesASide("4") == 4u && TilesASide("8") == 8u,
           "a count is tiles a side, at least 3");
    expect(TilesASide("16") == 16u && TilesASide("99") == 16u, "at most 16 a side");
    expect(!TilesASide("on") && !TilesASide("-1") && !TilesASide("4x4") && !TilesASide("123") && !TilesASide(" 1"),
           "anything else: the game's grid");

    // The code the start checks before it writes.
    expect(sizeof kWidthCode == 21 && sizeof kHeightCode == 21, "the two moves are 10 bytes each");
    expect(kTileHeight == kTileWidth + 10 && kSitesEnd == kTileHeight + 10, "the height's move follows the width's");
    return failures;
}
}

int main() {
    const int failures = Failures();
    if (failures) {
        std::printf("%d light grid checks failed\n", failures);
        return 1;
    }
    std::printf("light grid: ok\n");
    return 0;
}
