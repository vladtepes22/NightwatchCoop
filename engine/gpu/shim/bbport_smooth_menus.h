// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace BbSmoothMenus {
/// bbgpu_patch_image, every mode, after the crash guards and coop::HooksInit: the game's menus, area titles and boss
/// banners move at the screen's rate instead of 30 poses a second (bbport.ini smooth_menus, BB_SMOOTH_MENUS; off by
/// default). Off at start: nothing is hooked. This PC's picture only.
void Install();
/// The hooks are in and nothing unexpected has turned them off.
bool Running();
} // namespace BbSmoothMenus
