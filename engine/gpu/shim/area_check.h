// SPDX-License-Identifier: GPL-3.0-or-later
// The area check (BB_AREA_CHECK; rules and places in area_check_rules.h): a hands-off GPU benchmark. It continues
// the save on the title, travels to each place's lamp, stands the player at the place's view, switches off the enemies
// around it, resets the camera, waits out the settle, then measures a window and logs one line per place:
//
//   [area-check] window <place> pass <n> begin_qpc_ms <t> end_qpc_ms <t> frames <n> fps <f> p50_ms <f> p99_ms <f>
//                low1_fps <f> low01_fps <f> max_ms <f> valid <0|1> reason <word> pos <x> <y> <z>
//
// The QPC times (QueryPerformanceCounter, ms) let tools/area_check.py cut the same windows out of a PresentMon
// capture (CPUStartQPCTimeInMs, --qpc_time_ms) for GPU busy time and the frame times as presented. The frame times
// in the line are the main-thread tick's (the game's frame), for a run without PresentMon. When every place is done
// it logs "[area-check] finished" and ends the game (exit 0). Solo only; needs lamp travel (BB_LAMP_TRAVEL, on by
// default), whose main-thread tick calls ours. Run it on a copy of a save: flags and the last lamp change it.
#pragma once

namespace coop::areacheck {

/// bbgpu_patch_image, after lamptravel::Install: parses BB_AREA_CHECK.
void Install();
/// Main thread, once a game frame (lamp travel's tick).
void Tick();

} // namespace coop::areacheck
