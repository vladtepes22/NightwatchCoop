// SPDX-License-Identifier: GPL-3.0-or-later
// Quick items 1-6 and personal effects 1-6 on keys (bind.quick_item_1 .., bind.personal_effect_1 ..) and controller
// buttons (pad.quick_item_1 ..) of their own, none by default. See item_keys.cpp.
#pragma once
#include <cstdint>

namespace ItemKeys {
/// The input read: the item keys and buttons down now (item_keys_rules.h bits); blocked: none of them count.
void Held(std::uint32_t mask, bool blocked);
/// Once per game frame on the game's main thread (engine/features.cpp).
void Tick();
}  // namespace ItemKeys
