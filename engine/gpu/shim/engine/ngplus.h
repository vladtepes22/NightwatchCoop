// SPDX-License-Identifier: GPL-3.0-or-later
// Manual NG+ (Enhancements): an ending leaves the hunter in the Dream, and the Doll starts the next cycle when asked.
// The Dream's events and the Doll's script are the starter's edits (tools/engine/ngplus_script.h); this mounts the
// events and passes the setting to them live.
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::ManualNgPlus {
// After Rebirth::Install: the events are mounted only while the Doll's prepared script (which can start the next
// cycle) is the one the game loads.
bool Install(std::uint8_t* image, std::size_t size);
void Tick();
}
