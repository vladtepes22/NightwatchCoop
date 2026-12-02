// SPDX-License-Identifier: GPL-3.0-or-later
// Game files the starter prepared (BB_PC_MENU_ASSETS: Rebirth's and Manual NG+'s edited talk scripts and events) and
// mounted over the game's while the game runs.
#pragma once

namespace BbEngine {
// Mounts `assets`/`relative` over the game's `relative`, unless it was not prepared (the starter skips a file it cannot
// edit) or the game would load the file from somewhere else than the one it was made from (the game folder `game`, or
// the mods overlay BB_GAME_MERGED). `what` names it in the log.
bool MountPrepared(const char* relative, const char* assets, const char* game, const char* what);
// True when the game loads `relative` from the prepared copy in `assets`.
bool PreparedMounted(const char* relative, const char* assets);
}
