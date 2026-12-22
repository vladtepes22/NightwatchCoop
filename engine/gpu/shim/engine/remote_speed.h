// SPDX-License-Identifier: GPL-3.0-or-later
// Diagnostic BB_REMOTE_SPEED_LOG=1: the speed class of other players' hunters and of the enemies another PC runs.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::RemoteSpeed {
/// Four hooks that only read; none unless BB_REMOTE_SPEED_LOG is on.
bool Install(std::uint8_t* image, std::size_t size);
}
