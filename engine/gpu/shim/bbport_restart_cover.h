// SPDX-License-Identifier: GPL-3.0-or-later
// The game's side of the restart cover (gpu/restart_cover.h): a start under a cover (BB_RESTART_COVER names it, its
// owner's event still stands) makes its window hidden, so the boot screens, the title and the load happen behind the
// black cover; the window shows when the character is playable (or at the first frame on the title, or when the
// player must see something, or the cover ended), and the owner then closes the cover.
#pragma once

struct SDL_Window;

namespace BbRestartCover {

/// Window creation: true when this start is covered and its window is made hidden. Never in a headless run.
bool StartHidden();

/// The window is hidden under the cover still (it counts as in the foreground meanwhile: no background frame limit).
bool Hidden();

/// The window thread, every pump: shows the window when bb_reveal_now says so (looked at every 100 ms).
/// `asks_player`: a text prompt is open.
void Poll(SDL_Window* window, bool asks_player);

} // namespace BbRestartCover
