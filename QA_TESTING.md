# QA and testing

How Nightwatch Co-op checks a change before it ships, modelled on visy's
[QA_TESTING.md](https://github.com/visy/bloodborne_pc_windows_port/blob/master/QA_TESTING.md). Everything
here runs on one Windows PC with the real game (your own dump, never shipped); nothing needs a second
machine or an online service.

The rule behind all of it: **a change is only as good as the layer that checked it.** A unit test proves
logic, not that the game behaves; a smoke row proves one scripted path; a playtest finds the rest. Every
change report says which layers ran and what stayed unproven.

## 1. Layers

| Layer | Catches | Tool | When |
|---|---|---|---|
| `native` | logic in pure code: party rules, codes, NAT, lifts, menus, settings, shop gates (`*_rules.h`); the `gpu`-labelled shader tests on the real GPU | `ninja -C out/gpu seamless-tests` + `ctest -j8`; change level `ctest -j8 -LE gpu` (the 13 `gpu` tests run one at a time, `motion-shader-test` alone ~10 min: merge and release run them) | every engine change |
| `python` | patch compiler, scripts, save tools, save editor, name filter, net_doctor, the test harness | `python -m pytest tests` in `engine/` (CLANG64 Python, 3.12 or newer; unittest classes and plain `def test_` functions alike; `tests/conftest.py` leaves out visy's `test_native_tests.py`, ctest runs those exes) | scripts or tools touched |
| `tools` | the tools' own Python: the area check (`tools/area_check.py`), the catalog intake, the recipe converter, the game-data merger (its game round trip reads the game, skips without it) | `python -m pytest tools/test_area_check.py tools/test_catalog_intake.py tools/test_recipe_catalog.py tools/merger/tests` | those tools touched; merge; release |
| `worker` | the online Worker (friends, presence, mailboxes, lobby) and its protocol vectors | `npm test` in `tools/online-worker` (vitest in the Workers pool + `vectors.mjs --check`; `npm ci` first when `node_modules` is missing; never deploys or starts `wrangler dev`) | `tools/online-worker` touched; merge; release |
| `relay` | the relay of last resort's server (tokens, sessions, forwarding) | `npm test` in `tools/relay-server` (`node --test`, node >= 24) | `tools/relay-server` touched; merge; release |
| `launcher` | co-op settings, host/join validation, updates, every translated string, display options | `dotnet run --project SeamlessTests`, `tests/LocalizationChecks`, `tests/DisplayChecks` | launcher touched |
| `build` | the release configuration: LTO, the party build ID re-hash | `cmake out/gpu` + `build.sh` | release, or hooks / start-up changed |
| `smoke` | the game boots, reaches the world, ticks the party code, no fault line | `tools/smoke-game.py --new-game` (headless, muted, isolated save); ends 20 s after its last proof, the release level starts cold and runs its whole 240 s | engine hooks, start-up, packaging |
| `coop` | host + guest in one session; scripted co-op rows judged from both logs | `tools/smoke-coop.py --scenario <row>` | party / net code or a row's covered code touched; release |
| `generator` | the world generator's own logic: plans, codes, written maps and events, the build id | `python -I -B -m unittest discover -s tools/randomizer/tests` (reads the game's files as `BB_GAME`; cases for a base mod use the newest installed Nocturne and skip without it) | `tools/randomizer` touched; release |
| `world` | the generator and the launcher agree on what a world is: the launcher runs the generator, accepts the folder it wrote, reads it back as that world (code, manifest, generator major) | `dotnet run --project SeamlessTests -- --world-generate` (no window, no game run; the game's files are only read) | generator or the launcher's randomizer code touched; every merge; release |
| `privacy` | user names, friends' names, addresses, game-derived files in a package | `tools/privacy-scan.py` + file check | every package |
| visible | what a player sees (headless draws nothing) | one numbered checklist for the batch | only what no layer above covers |
| playtest | everything the scripts never thought of | testers with logs, `net_doctor` | after a pre-release |

**A test is in its suite or the build says so.** The configure fails (end of `engine/gpu/cmake/SeamlessTests.cmake`)
when an executable named `*-test` is not built by `seamless-tests` or has no `add_test`, or when an
`engine/tests/test_*.c` / `test_*.cpp` source is built by no target; the exceptions are a commented list there.
The Python layers run through pytest, so a plain `def test_` function counts as much as a `unittest` class.

The restart cover has its own check, run by hand when `RestartCover*.cs` or the join's restart changes (about 7 s):
`SeamlessTests --restart-cover` runs the launcher's real cover over two stand-in games far off the screen and looks every
few milliseconds: one cover, up before the old window goes, gone within a second after the new one shows, no moment
without a window. `--restart-cover late` (the game stopped first) must fail. It takes the keyboard for a moment.

`tools/qa.py` runs the layers for you and prints one table:

```
python tools/qa.py plan --level change          # which layers the touched files need (vs fork/main)
python tools/qa.py run  --level change          # ... and run them
python tools/qa.py run  --level merge           # native (all) + python + tools + worker + relay + launcher + world
python tools/qa.py run  --level release --package <package dir>   # everything, every co-op row
python tools/qa.py run  --only coop --scenario core
```

Each run writes `work/qa/<run>/report.md` (the table to paste into a change report), `report.json` and a
log per layer. Exit code 1 when any layer fails. The release level refuses to build without a `subst`
drive mapped to the tree: exes built under `C:\Users\...` embed the user name.

**Side by side.** `qa.py` runs what does not depend on each other at the same time: `launcher` beside `native`;
`tools`, `worker` then `relay`, and `world` (after `launcher`: one build output) beside each other once native's build and
parallel tests are over, so at merge and release they run while the `gpu` tests take their turns. `python` and `generator`
each run alone after all of that (`test_logdrain` is a timing test), and a game never has a build, a test layer or
another row beside it.

**No time but the test's.** What a run repeats without testing it is left out:

- **Warm cache** (`tools/smoke_common.py`, `<artifacts>/warm-cache/<key>`): what a start makes from the game's files (the
  prepared menus, mirror and effects, the party tables, the shader cache) is copied into each run's new data folder. The key is
  the engine's programs, the game folder and the mods, and the engine still checks each file by its own hashes, so nothing
  stale gets in: the first run after a build starts cold and fills the new entry. `--cold` (smoke-game, smoke-coop) starts without it.
- **The smoke run ends once it is proven**: party tick, headless, silent audio, the new game past its prologue and lamp travel;
  then 20 s more in the world, longer than the slowest of the party's short timers (the desync digest, 15 s), so a crash
  right after the load still fails it. The game must then obey the quit command (a hung one fails). A crash line ends the
  run 5 s later, red. `--seconds` is the deadline; `--soak` keeps a run going until then.
- **The release level's smoke is cold and long** (`--cold --soak`, 240 s): players start cold, and what only happens after
  minutes (the texture cache frees what was unused for 120 s) runs only there.
- **A player's frame rate**: a game without a window counts as in the background, and its 30 FPS limit on Windows' coarse
  timer gave 21 FPS; the runs set `BB_BACKGROUND_FPS=0` and so keep to `--fps` (60). `--env BB_BACKGROUND_FPS=30` is the old rate.
- **Co-op rows**: the guests start as soon as the host has its party code and wait at the title; they get the code when the
  host is in its world, so a guest joins a host in the world in every run. The 15 s of a stable session stay. A game that
  exits by itself ends the row 5 s later, red.

**The randomizer layers.** v0.3.2 shipped a generator whose world folders its launcher did not know, so no
world could be made; `world` is the check for that whole class, and it runs long before a release:

- `world` without `--package` (**tree mode**; change and merge level) stages the tree's own generator the way
  `tools/package-seamless.ps1` ships it (`tools/randomizer/*.py`, no tests) next to the embedded Python that
  script pins (its archive is kept in `work/downloads`, fetched from python.org once, signature checked), then
  makes one world through the tree's launcher code into the run folder (removed after a pass, kept on a
  failure, whose note names the folder the generator wrote). About 25 s (the generator itself ~20 s).
  It proves the pair in the tree; it says nothing about a package.
- `world --package <dir>` (**package mode**; release) does the same with the package's generator and Python,
  and first fails when the package's `randomizer/source` is not byte for byte the tree's `tools/randomizer`
  (a package made from another commit). The summary starts with `tree:` or `package:`.
- `generator` is the generator's unit suite (about 15 min, beside the other layers). It needs the game's
  files; the summary shows skipped cases, which mean a missing input (no Nocturne installed), not a pass.
- Both need the game folder: `--game <dir>` or `BB_QA_GAME` (default `C:\Games\CUSA03173`). No game file is
  written and no game or launcher window opens.
- Without the game, `python` still holds two source-only checks (`engine/tests/test_qa_tools.py`): the folder
  name the generator writes matches the launcher's pattern, and both carry the same generator major.
- At change level `tools/randomizer/**` selects `python` + `generator` + `world`; the launcher's side (`Core/Randomizer.cs`,
  `Core/WorldCode.cs`, `Core/Paths.cs`, `Views/RandomizerPage.cs`, `SeamlessTests/Randomizer*.cs`,
  `SeamlessTests/Program.cs`) selects `python` + `launcher` + `world`. The two sides change and ship from one commit.

**For agents: the harness does the work, you read its stdout.** One `qa.py` command per check; no
hand-built director chains, loops or log greps. A PASS is the table line: paste `report.md`. A FAIL prints a
short note under its layer (also in `failures.txt`): failed tests, first errors, and for a co-op row each
role's first missing line, the last line that did match, the party lines after it (no net trace, perf
tables or periodic dumps) and any crash lines, about 2 KB instead of two ~450 KB session logs. Open a
session log only for a line the note quotes (`grep -n`, then a line range). A timing-sensitive row:
`--repeat 3` (the summary says `N/3 runs passed`; only the first failure's note is printed). Game layers
first wait (up to `--wait-games`, 30 min) for games already running on the PC (another session's test, the
user's game): a `not run: other games still running` row is a busy PC, not a failure to triage. A failing
row stops 5 s after a crash line, and at its deadline the harness stops every game at once, so the note's
first line says how the run ended.

**No slow check for code that did not change** (`tools/qa_covers.py`). `join` runs whenever the `coop` layer does. Every other
row names in `covers` the paths whose change could break it, and runs when one of them, or the row itself, changed since the
newest stable release tag behind HEAD (merge, release; a changed co-op source no row names runs `core` and `deaths`) or the diff base (change; there a covered path outside the party's folders
brings the `coop` layer in). At merge and release the same goes for the `generator` and `world` layers, `worker`, and native's
`gpu` tests; the fast native suite, `python`, `tools`, `relay` (a second), `launcher`, the smoke run and a package's `world` and
`privacy` always run. In doubt a check runs: a row without `covers`, no tag, a row git cannot show at the tag. `plan` says why each
row runs, the report lists the rest ("unchanged since v0.3.4"), `--all` runs everything. The harness is in no `covers`:
whoever changes how rows run also runs them once with `--only coop --all`.

`sameport` is the one row outside the loopback test mode (`"lan": true`, smoke-game's `--lan`): two games on one PC
with the same party port and the PC's LAN address, as a player's splitscreen setup (NW-d57380c); the loopback mode
hides an endpoint the host records wrongly.

## 2. Co-op rows: the game plays itself

There is no external input injection. visy's party code has a built-in **director**
(`BB_PARTY_DIRECTOR_TEST`, reference in `engine/docs/party/DEBUG_SWITCHES.md`) that runs a chain of steps
inside each game: `guest_leave@10`, `guest_rejoin@5`, `guest_die@12`, `host_warp=LAMP@S`,
`host_kill=ENTITY@S`, `guest_press=BUTTONS@S`, conditions such as `^N` (the Nth cooperator) or `?FLAG=V`.

`tools/smoke-coop.py` starts a host and a guest (headless, muted, loopback, isolated copies of the smoke
saves), gives each its own chain and judges **log lines, in order, per role**. The rows live in
`tools/qa_scenarios.json`:

```json
"core": {
  "host":  "host_warp=2412953@25^1*2",
  "guest": "echoes=5000,guest_leave@10,guest_rejoin@5,guest_die@12",
  "expect": [["host", "cooperators 0 -> 1"], ["guest", "guest_leave: Party > Leave pressed"], ...]
}
```

- `trouble` is what goes wrong in a session, in one pair of games: a wrong password, a 15 s link drop, the host's game
  killed (a row's `"kill": {role: [ROLE, REGEX]}` ends that game once ROLE's log shows the line).
- `fiverejoin` (four guests, the fourth Leaves and Rejoins) is run by hand only (`by_hand`): five games need about 40 GB of free commit.
- The basic rows (every row: the JSON file): `join` (session up), `core` (Leave / Rejoin,
  guest death + bloodstain + respawn, party lamp
  travel), `deaths` (host and guest deaths outside a fight: revive at the lamp, session kept; then a load in another map
  without a connection notice), `boss`
  (Gascoigne: the guest goes in first, the host dies in the fight and spectates, then the wipe). A row may
  carry `env` switches for both games (the boss row clears Gascoigne's progress flags).
- `area_check.py` (the visible bench) waits the whole `--settle` (15 s) before every counted window. `--quiet 1`, and always the
  uncounted `--warmup` run, ends it once nothing compiles or streams and the frame time is even for 3 s (`SettleRule` in
  `area_check_rules.h`). Not for counted runs: FPS and GPU time stay the same, but one-off slow frames about 10 s after an
  arrival fall into the window and lower the 1% lows by 3 to 17%. A report refuses runs that settled by different rules
  (`--mixed-settle` shows them all the same).
- A run ends as soon as every expected line is there, or at its deadline; each row prints PASS / FAIL and
  `result.json` keeps the matching line. Any engine fault, `C++ exception`, `VK_ERROR` or `STOP:` line in
  either log fails the run.
- Logs are the oracle: every party subsystem writes a plain line per state change (`Party: cooperators
  0 -> 1`, `Party travel: ...`, `Party B2: ...`). Rows match those lines; nothing is judged from memory
  reads in the script.
- **A co-op fix is proven once in a game**: an existing row, or one in a scratch file (`tools/smoke-coop.py --scenarios <file>
  --scenario <row>`). It becomes a permanent row, with its `covers`, only where a break would be serious and other changes
  could cause it, and a row that starts the same pair of games is extended before a new one is added. A pass that only comes sometimes is
  not evidence: rerun it (`--only coop --scenario X` a few times) and say how many passed.
- visy's own `engine/tools/mp/smoke_party.py` has many more phases, but it drives his single-exe build
  (`bbport.exe`); its phases are the source for our rows (same director steps, same log markers).
- **Scope (decided 26 Oct): our rows check our port, not visy's co-op logic.** visy runs his full suite
  (19 phases, ~1 h) after every merge to his master, so what reaches us has already passed it. What his runs
  can't see is our tree: Lantern's engine, our launcher and `bbport.ini`, his overlay rows placed by hand,
  the conflicts we resolved. The basic loop (`join`, `core`, `deaths`, `boss`: ~8 min) catches a port that
  broke that. Don't port all his phases or rerun his suite on our side; port one phase as a row only when we
  change that co-op behaviour ourselves and it meets the rule for a permanent row above.

Test switches are for tests only. Player-facing behaviour is never controlled by them.

## 3. The change gate

Before a change is committed:

1. `python tools/qa.py run --level change` green (or the layers it names, run by hand).
2. A co-op behaviour change: a game run that shows it (section 2 says when it becomes a permanent row), or a note why none can.
3. Anything a player sees: on the visible checklist for the batch, not claimed as tested.
4. The change report: root cause with evidence, the QA table, what stayed unproven.

Rules every change follows:

- **New behaviour is a toggle**: a `bbport.ini` key, a row on the matching in-game page and in the launcher,
  its texts in the launcher's 13 language files (a missing one falls back to English and LocalizationChecks does not
  report it: it checks placeholders and file-dialog patterns). Host-decided rules show read-only on guests. Fixes get
  no player toggle, at most a `BB_*` switch for testing.
- **New diagnostics are opt-in**: off by default, behind a `BB_*_LOG` switch, rate-limited.
- **Correct over seamless**: if a seamless path glitches, use the game's own loading screen.
- **Any engine change makes a new party build ID**: players on different builds can't join each other; the
  notes say "update together".
- **Privacy**: player logs hold names and IP addresses. Nothing from them goes into commits, docs or notes;
  examples use `203.0.113.x`. Packages pass the privacy layer and carry no game-derived files (eboot.elf,
  boot-linked.bin, saves).

## 4. Porting visy's co-op

visy's tree maps onto `engine/`. Each batch since the last merge point is applied with `git apply --3way
--directory=engine`, slice by slice; each slice is committed only after its proof (the layers its files
need, plus `native` always). visy's tests come with his code, and his tests passing in our tree is part of
the proof. The label (`visy vX+<commit>` in `tools/package-seamless.ps1` and `BB_ID_CONTENT`) names the
last visy commit merged as a whole; hand-ported pieces are named in the notes.

After a batch, `python tools/visy-port-check.py <last merge point> <visy commit>` checks that every hunk
visy changed in the range is in our tree: identical file, or his patch reverse-applies onto ours. It lists
the rest with visy's added lines. Each one is either our glue on purpose (his party menu rows live in our
`bbport_game_menu_pages.cpp`, not `bbport_overlay.cpp`; his test targets in `gpu/cmake/SeamlessTests.cmake`)
or a missed piece. There is no allowlist on purpose: new rows land in exactly those files.

What visy has not run live is not claimed as tested here either: it goes on the playtest list.

## 5. Player reports

1. Keep the files private, outside the repo (`work/player_logs/<date>/<short-name>/` is git-ignored), with a
   `README.txt`: what was reported, build and role (host / guest), first findings with log line numbers.
2. Skim first: role, build (`visy vX+...` and the party build ID), area, the lines around the event. First
   checks: `party networking on (host|guest)`, `Party: roster`, `cooperators`, `Guest fault`, `STOP:`,
   `uncaught C++ exception`, `GPU memory:`, `device lost`.
3. Classify: co-op side (ours or visy's party code: fix or report to visy), or engine / GPU side (one-line
   verdict, Lantern's code). The Launcher's Logs button and Check my connection give the player's logs with
   IPs hidden.
4. Severity: S1 blocks play or loses progress, S2 wrong but playable, then features and polish.
5. Reply with a workaround if one exists and what evidence would help (both players' logs).
6. The fix comes with a native test or a game run that reproduces the report (a permanent co-op row: section 2).

## 6. A release

1. Freeze: everything planned is merged, or moved to the next version. Nothing half-merged.
2. `cmake out/gpu` (re-hashes the party build ID), then `python tools/qa.py run --level release` on the
   final commit (its `privacy` row fails here, there is no package yet: step 3 runs it). Triage every failure:
   regression (fix, rerun), flake (rerun once, write it down), stale check (fix the check). To keep the co-op rows
   (up to ~20 min) off the critical path: once the release build and the `smoke` layer are done, start
   `python tools/qa.py run --level release --only coop` in the background and do
   steps 3-5 meanwhile; the release waits only for its PASS. It runs `join` and every row whose code changed since the last tag.
3. Package into a **fresh** folder (`tools/package-seamless.ps1 ... -Release`), never one a game ran from;
   rerun the `world` and `privacy` layers on it (`--only world,privacy --package <dir>`): the release level
   without `--package` proved the tree's generator, this proves the package's.
4. `tools/release.ps1 -Package <dir> -Notes <notes> -DryRun`.
5. Notes in player language (Added / Changed / Fixed / Known issues / Not played live yet),
   with "Update together" first when the party build ID changed.
6. Pre-release to testers first (`python tools/gofile-upload.py <zip>` prints the download page for the
   Discord post); publishing (tag, push, GitHub release) is a separate, explicit decision.
7. One numbered visible checklist for the batch, after the headless layers are green.
