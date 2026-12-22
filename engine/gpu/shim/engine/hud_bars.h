// SPDX-License-Identifier: GPL-3.0-or-later
// HUD bars: the yellow part of the HP, stamina, enemy and boss bars drains at the 30 FPS speed at any frame rate.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::HudBars {
/// Hooks the game's bar update. BB_HUD_BARS=0 leaves it alone, =log also reports every 10 s.
bool Install(std::uint8_t* image, std::size_t size);
}
