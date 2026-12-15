// SPDX-License-Identifier: GPL-3.0-or-later
// The restart cover over the game's own restarts (exit code 75): bb-start outlives the game, so it puts a plain black
// window at the game window's place when the old game asks (just before it ends), keeps it over the next start, and
// closes it when the new game shows its window (gpu/restart_cover.h has the whole design and the rules).
#pragma once

namespace start::cover {

/// RunPartyLoop's start: the events the game asks through (BB_COVER_HOST) and the thread that owns the cover window.
/// Nothing in a headless run (BB_HEADLESS=1: no window may show).
void Begin();

/// RunProbe: a game started (its process id) / ended.
void GameStarted(unsigned long pid);
void GameEnded();

/// RunPartyLoop, after a game ended: `relaunch` (exit code 75, its relaunch file applied) passes a standing cover on to
/// the next start (BB_RESTART_COVER); anything else (a crash, a quit, a refused relaunch) ends the cover and clears the
/// variable, so a crash restart is never covered nor hidden.
void NextStart(bool relaunch);

} // namespace start::cover
