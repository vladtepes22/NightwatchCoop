# Profile-guided builds (PGO) on Windows

State, 29 Nov: the build steps below were run end to end with clang 23 (CLANG64); no profile
recorded in play exists yet, so no release uses one and the gain is unmeasured. The older
figure in `parallel_gpu.md` (GPU thread -4.8% us/draw) is from GCC on Linux.

## What the switch does

`BB_PGO` (build.sh; `generate`, `use`, `off`) reaches only the CMake side, `engine/gpu`: the GPU
library (video core, shader recompiler, shim with the co-op code, sirit, FSR) and the tools
built there (`bb-shader-lab`, `bb-engine-assets`, `bb-zstdpack`, the native tests). The runtime
in `src/` and `bb-start.exe` are compiled by build.sh without it; `bb-probe.exe` only links the
profile runtime (through `bbgpu_link.txt`).

- `generate`: `-fprofile-generate=<engine>/pgo -fprofile-update=atomic` and `BB_PGO_GENERATE`,
  which starts the `bb:pgo` thread (shim/bbgpu.cpp): every 30 s it writes the counters and resets
  them (log line `PGO: profile written`), because the game often ends without `atexit`.
  Files: `default_<signature>_0.profraw`, one per program; a later write adds to the file.
  The folder is compiled in as an absolute path (`J:/engine/pgo/...` for a build on J:);
  `LLVM_PROFILE_FILE=<dir>\default_%m.profraw` in the environment moves it (keep `%m`).
- `use`: `-fprofile-use=<engine>/pgo/default.profdata -mllvm -pgso=false`. build.sh merges
  `pgo/*.profraw` into `pgo/default.profdata` first when a raw file is newer.
- no `BB_PGO`: `use` when `pgo/default.profdata` (or a raw profile) is there, else `off`.

`engine/pgo/` is git-ignored: a profile is a build input kept beside the build tree, never
committed (it is a binary of several MB that goes stale with the sources).

Switching `off` -> `generate` -> `use` recompiles the whole GPU library each time (the flags are
part of the CMake configuration): about 8 minutes at `BB_JOBS=6`. The party build ID does not
depend on it (it hashes `shim/` and `src/` sources and the version, `gpu/CMakeLists.txt`), but
every switch reconfigures, and a configure re-hashes the sources: the ID then follows the
current sources, as with any `cmake out/gpu`.

## A headless run cannot record the profile

`BB_HEADLESS=1` returns at the top of `Rasterizer::Draw` and `DrawIndirect`
(vk_rasterizer.cpp) and skips presentation (vk_presenter.cpp). A profile from
`tools/smoke-game.py` has 2 million entries into `Draw` and zero counts in `DrawRecord`,
`GetGraphicsPipeline` and everything under them, about three quarters of the GPU thread's time
in play. A build using it would treat the draw path as never run. The profile has to come from
a visible game, which the user plays.

## Steps for a release

1. Instrumented build and test folder (the build tree is `J:` here):

   ```
   rm -f /j/engine/pgo/*
   cd /j/engine && BB_PGO=generate BB_JOBS=6 bash build.sh
   tools\package-seamless.ps1 -Base <package base> -Destination C:\Games\NightwatchNewHook\<version>-pgo-record -Game <game dir>
   rm -f /j/engine/pgo/*.profraw      # the packaging ran the instrumented bb-shader-lab
   ```

   Add a `RUN-PGO-RECORD.cmd` to the folder that sets
   `LLVM_PROFILE_FILE=%~dp0pgo-profile\default_%%m.profraw` and starts the launcher.
2. The user plays 10-15 minutes from that .cmd (a busy area, fights, camera turns, menus, the
   map, a warp), with the usual graphics settings. The game is slower while recording.
3. Copy the folder's `pgo-profile\*.profraw` to `/j/engine/pgo/`, then a plain build:

   ```
   cd /j/engine && BB_JOBS=6 bash build.sh      # "PGO: merged N raw profile(s)", "GPU library: PGO use"
   ninja -C out/gpu seamless-tests && (cd out/gpu && ctest -j6)
   ```

   then the smoke run and the release steps as usual. Keep `pgo/default.profdata` with the
   build tree and delete the raw files.
4. Measure before shipping: the same scene in a visible game with `BB_FRAME_STATS=1`, the PGO
   build against a `BB_PGO=off` build of the same sources ("GPU thread us/draw", FPS with
   `BB_FPS_LIMIT=0`), at least two runs each. Ship the profile build only with a gain above
   the noise.

## Things to know

- Any leftover file in `pgo/` changes the next plain build: after a `generate` build every run
  of an instrumented program (the game, `bb-shader-lab` during packaging, a test) drops a raw
  profile there, and build.sh would merge and use it. Empty the folder, or say `BB_PGO=off`.
- Stale profiles: clang matches each function by a hash of its control flow. A function
  changed since the recording is compiled without profile data and the rest keeps theirs
  ("function control flow change detected (hash mismatch) ... counts discarded"; the build
  switches these warnings off with `-Wno-backend-plugin` and the `-Wno-profile-instr-*` flags,
  so the build log stays silent). Record again after larger changes to the video core.
- The naked entry stubs (`shim/engine/camera_timing.cpp`) get no counters (checked in the
  disassembly of the instrumented `bb-probe.exe`); file-level `asm` blocks and the guest's own
  code are never instrumented.
- The instrumented `bb-probe.exe` is about 117 MB (79 MB normally) and holds source paths of
  the build drive: a test build for recording only, never a release file.
