// SPDX-License-Identifier: GPL-3.0-or-later
// The play time keeps the parts of a millisecond the game drops every frame, so the save list's clock runs at real
// speed above 30 FPS (play_time.cpp, play_time_rules.h). BB_PLAY_TIME=0 leaves the game's add alone.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::PlayTime {
bool Install(std::uint8_t* image, std::size_t size);
}
