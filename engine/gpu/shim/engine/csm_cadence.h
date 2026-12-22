// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::CsmCadence {
/// BB_CSM_RATE=<Hz>: the sun's far shadow cascades drawn at most that often. Unset or 0: nothing is hooked.
/// After Graphics::InstallDirectionalShadows, which checks the same function's entry.
bool Install(std::uint8_t* image, std::size_t size);
}
