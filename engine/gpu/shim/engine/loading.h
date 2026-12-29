// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace BbEngine::Loading {
/// After LiveClock::Install: the loading rate depends on that clock.
void Install(std::uint8_t* image);
void Tick(std::uint64_t pacer);
bool ScreenUp();
/// The loading screen is up: the game's load request with no cutscene playing, the party
/// seam holding the screen after the request cleared, or the game's loading card still
/// raising, up or fading out over the world. And whether the game shows its 3D
/// world: neither on the title screen, the world alone in play.
bool Requested();
bool WorldShown();
/// Fast loading holds this loading screen at its own rate (BB_FAST_LOADING=1, no cutscene; loading_rules.h Fps): the
/// Live FPS clock (live_clock.cpp), which sets the pacer's frame time every frame, keeps that pace too.
bool FastPace();
/// That rate's frame time in seconds (0: no pace, BB_LOADING_UNPACED=1).
float Target();
}
