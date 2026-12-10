// SPDX-License-Identifier: GPL-3.0-or-later
// Absolution (0.8.3; setting `absolution`, off by default; System > Party Settings > My party: Your save, the
// launcher, bbport.ini; solo and party): an NPC the player turned hostile by hitting it is forgiven when the player
// next wakes in the Hunter's Dream. Rules and the store: absolution_rules.h; design: docs/party/absolution.md.
#pragma once

#include <string>

namespace coop::absolution {

/// Main thread, once a frame, solo and party (lamp_travel.cpp Tick). The recorder runs whatever the setting says
/// (it only writes our own record flags); the forgiving runs only with the setting on.
void Tick();

/// Test aid (smoke phase `ab`): `{ab.NAME}` in a director test string becomes a value of the `absolve` table row
/// BB_ABSOLUTION_TEST_ROW picks ("hp:1" = the second row of kind hp, "talk:0"; default "hp:0"), so no test names a
/// game id: entity, hostile, first, last, map ("m24_00"), lamp (the return point of the first lamp of the
/// character's map) and dream (the Hunter's Dream's return point). Unknown names and a missing row become 0.
std::string TestExpand(const std::string& text);

}  // namespace coop::absolution
