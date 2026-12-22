// SPDX-License-Identifier: GPL-3.0-or-later
// Visual effects that count updates instead of time, above 30 FPS (bbport_effect_pace.cpp).
#pragma once

namespace BbEffectPace {
/// Installs the hooks BB_SFX_PACE and BB_SFX_COUNT ask for (bbgpu_patch_image, after coop::HooksInit and the Live
/// clock; byte-verified). Neither set: nothing is hooked.
void Install();
} // namespace BbEffectPace
