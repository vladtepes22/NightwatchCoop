// SPDX-License-Identifier: GPL-3.0-or-later
// Isz chalice fix (bbport.ini isz_chalice_fix): sets event flags 5290 and 5291 in the player's own save once per
// character load, so the Isz Root Chalice's unique-item pool can reset (party_isz_chalice_rules.h).
#pragma once

namespace coop::iszchalice {
/// Main thread, every frame for every player (solo included): the engine's frame hook calls it.
void Tick();
}
