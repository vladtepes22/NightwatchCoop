# Live FPS clock

Ported on 3 Nov 2026 from visy's 0.7.8 (18907808, 13a35bbb), which took it from Mrsuss60's Windows port
(a7cbfae6, 83a168ee, the live-FPS part of dcdb834f; GPL-2.0-or-later). On by default, as in visy's tree.

## What runs

| | Native frame rate (before) | Live FPS clock |
|---|---|---|
| Patches | the FPS++ lists written by the engine (`engine/frame_rate.cpp`) or the FPS++ patches | `60 FPS++ (Deltatime)` (`patches/Bloodborne.xml`, appended after the Party: patches) |
| Step | fixed per rate, data sites retuned while the game holds a lower rate | the measured frame time, clamped to [1/240 s, 1/`max_dt_hz`]; +-1.5% jitter locked to the target with the rest carried |
| Code | `gpu/shim/engine/frame_rate.cpp` | `gpu/shim/engine/live_clock.cpp`, rules in `live_clock_rules.h` (`live-clock-test`) |
| Steady cloth time (`start/frame_time_code.inc`, `scripts/cloth_time.py`) | on | on: the base hands the cloth each frame's raw time, and uneven frames kick it. The stiffness (`BB_CLOTH_FIX`, 0 = the game's) goes by the same steady time: x 60 dt, as the game takes 60 cloth steps a second |
| A cutscene's hidden pre-roll (`remo_preroll.h`) | 1 / the rate a tick | the game runs a cut ahead unseen before its first picture (10 frames; the opening's first cut 297), with no wait and no drawing. Such a tick steps the game's 1/30 s, not its measured time (1/240 s at least: 8 times the ticks, a frozen picture); the cloth takes it in steps of its usual length. Shown frames are not touched. The log counts the first 40 |
| Steady cloth, plant sway, jump drag (`start/frame_time_code.inc`) | on | left out: the Deltatime base handles the same code (it rewrites the drag site too) |
| HUD bars, the yellow part (`hud_bars.cpp`, `hud-bars-test`) | by the frame's step | by the frame's step: the game takes 1/45 of the maximum off each frame, a 30 FPS value |
| Plants' wind force | from the frame-time code | fixed at 1/30 (`GrassWind`, visy 0.7.8 af45a20a: the Deltatime base used the live step as the force, so plants shook); the wave time keeps the live step. The 1/30 lives in the stub page: the Deltatime patch sets the game's own 1/30 (0x4926364) to 1/60 |
| Character preview's turn (creation, Dream mirror; `frame_rate.cpp`, bbhost f659d6b1d) | the frame's share of the game's turn step, from `FrameRate::Tick` | the same |

The start (`start/patches.cpp`) picks it when Live FPS is wanted (`BB_LIVE_FPS` over bbport.ini `live_fps`, never
at 30 FPS or `BB_FPS_PATCH=0`), the engine is on, and every site of the base matches the 1.09 executable
(`Bloodborne-1.09-sites.json`). It then sets `BB_LIVE_FPS_ACTIVE=1`, leaves out the FPS++ / Sprint Fix /
Performance patches (and external patches named fps++, no deltatime or performance patch), and does not set
`LANTERN_FRAMERATE_FROM_ENGINE`. Otherwise the usual frame rate, with a log line.

In the game, `LiveClock::Install` checks the step block at `0x2018e3d` byte for byte, replaces it with a call to
`LiveClockTick` (registers, flags and xmm0-15 kept), hooks the pacer's mode (`0x203493d`, `0x2034d96`) so the pacer
waits for the target, and lowers the pacer's four frame time constants to 1/240 s. `frame_rate.cpp` stands aside
but keeps counting steps from the global step (`0x535a908`), so `FrameRate::Steps/GameSeconds/LastDt` (lift watch,
world actions) work as before.

## Switches

| Switch | Meaning |
|---|---|
| `live_fps` (bbport.ini, default 1), `BB_LIVE_FPS` (wins) | on / off at the next start. Launcher: Graphics > Frame rate > Live FPS clock. Insert menu: Live FPS |
| `target_fps` (bbport.ini, 30..239, `uncap`) | the target; the launcher's frame rate sets it at start, the Insert menu changes it at once (the vblank of the start's preset still limits it) |
| `BB_FRAMERATE_TURN=0` | the character preview turns by the game's step each frame again (2x at 60 FPS, 4x at 120), Live FPS on or off |
| `smooth_menus` (bbport.ini, default 0), `BB_SMOOTH_MENUS` (wins) | menus, area titles and banners between their 30 poses a second (`bbport_smooth_menus.cpp`): on at the next start, off at once. Works without the Live FPS clock too |
| `BB_CLOTH_TIME=0` | no steady cloth time: the cloth steps by the frame's raw time |
| `BB_HUD_BARS=0` | the yellow part of the HP, stamina, enemy and boss bars drains by a fixed amount a frame, as before (twice too fast at 60 FPS); `log` reports the bars' updates every 10 s |
| `BB_EYE_ADAPT=0` | the eye adaptation takes the game's fixed 1/60 s a frame again (2x the console's pace at 60 FPS, 4x at 120). On, it follows each frame's measured length, also with the native frame rate (`gpu/shim/engine/eye_adapt.cpp`); at 30 FPS nothing changes |
| `BB_REMO_PREROLL=0` | a cutscene's hidden pre-roll ticks step by their measured time, as before |
| `max_dt_hz`, `BB_MAX_DT_HZ` | the step's upper clamp (30 = 1/30 s, as the game) |

## Party

Frame rate stays local: the base is cosmetic (`start/party.cpp` kCosmetic), so it is not in the party patch hash, and
the clock installs no party hook. "Party: Fast rejoin" writes four of the base's bytes; the party patch wins there
(`partywins`), as with the FPS++ patches.

## Not taken from visy

The presenter change in `videoout/driver.cpp` (our presenter keeps the start's limit; the pacer holds the target);
his `run.bat` changes (ours is `bb-start.exe`; Live FPS on / off takes effect at the next start); the hooks mode (deadinside's
`bbport_frame_rate.cpp`), which our tree never had.
