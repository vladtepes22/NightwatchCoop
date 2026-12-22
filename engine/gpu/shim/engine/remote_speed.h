// SPDX-License-Identifier: GPL-3.0-or-later
// The speed class of other players' hunters and of the enemies another PC runs, above 30 FPS (BB_FRAMERATE_REMOTE), and
// the diagnostic BB_REMOTE_SPEED_LOG=1.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::RemoteSpeed {
/// The two speeds by each update's own step instead of the game's fixed x 30; `stepped`: the frame rate code runs.
/// BB_FRAMERATE_REMOTE=0: the game's x 30.
bool InstallRate(std::uint8_t* image, std::size_t size, bool stepped);
/// Four hooks that only read; none unless BB_REMOTE_SPEED_LOG is on.
bool Install(std::uint8_t* image, std::size_t size);
}
