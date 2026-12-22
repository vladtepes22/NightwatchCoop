// SPDX-License-Identifier: GPL-3.0-or-later
// Whole-number graphics parameters keep their value while the game blends from one light zone to the next (colour table,
// blur samples, environment map, shadow light): without it they drop by one for single frames, at 60 and 120 FPS most of all.
// Only this PC's picture. BB_ZONE_BLEND=0: the game's own blend.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::ZoneBlend {
bool Install(std::uint8_t* image, std::size_t size);
}
