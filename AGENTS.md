# Local integration testing

- Launch Bloodborne only with `BB_HEADLESS=1` and `BB_AUDIO=none`, unless the user orders a visible run.
- Use `tools/smoke-game.py` for bounded game checks. It verifies hidden presentation and the silent audio backend.
- Keep test saves separate from the user's existing installations. Store captures, dumps and large traces under `C:\project-artifacts\BloodborneSeamless` (`tools/artifacts.py`; `BB_ARTIFACT_ROOT` overrides it). Without that folder they go to `work/artifacts` in the tree (git-ignored).
- Commands run in PowerShell or Git Bash, with Windows paths for Windows programs; the engine builds in MSYS2's CLANG64 shell (`build.sh`). Preserve the CLANG64 toolchain recorded in the existing build tree.

# Agent memory

- For Discord messaging, read [memory/discord.md](memory/discord.md) for the verified channel IDs and short tool workflow.

# QA gate (every agent, every change)

- Read [QA_TESTING.md](QA_TESTING.md) once. Before committing, run `python tools/qa.py plan --level change` and then `run` (CLANG64 Python: `C:\msys64\clang64\bin\python.exe`). Paste its `work/qa/<run>/report.md` table into your report, plus what stayed unproven.
- Co-op behaviour change: prove it once in a game (director steps per role + the log lines each role must show, in order: a row in a scratch file, `tools/smoke-coop.py --scenarios <file> --scenario <row>`, or an existing row). It becomes a permanent row in `tools/qa_scenarios.json`, with its `covers`, only where a break would be serious and other changes could cause it; extend a row before adding one. A pass once on a timing-sensitive path is not proof: rerun it.
- Slow checks run only when code they depend on changed (`covers` of a row, `tools/qa_covers.py`); the report names what was left out, `--all` runs everything.
- Keep it cheap: read only `qa.py`'s stdout. On a FAIL its note (also `work/qa/<run>/failures.txt`) names the failed tests or the missing co-op line with the party lines before it; open a session log only for a line the note quotes, by line range. Flake check: `--repeat 3`, not a hand-written loop.
- Randomizer (`tools/randomizer`, the launcher's `Core/Randomizer.cs` and its tests): the generator and the launcher change in one commit, and the `world` layer the plan names must pass (`python tools/qa.py run --only world`, ~25 s: a world made from the tree through the launcher, no window, no game run). A generator change also needs `generator` (~15 min). Both read the game's files (`--game` / `BB_QA_GAME`).
- Layers by path: engine tests run through pytest (`engine/tests`), the tools' Python tests (`tools`), the online Worker (`worker`: `npm test` in `tools/online-worker`) and the relay server (`relay`: `npm test` in `tools/relay-server`, node >= 24). A change runs ctest without the `gpu` label; merge and release run every layer above and every native test. A new native test needs `add_test` and `add_dependencies(seamless-tests ...)`, or the configure fails.
- Release: `python tools/qa.py run --level release --package <fresh package dir>` from a `subst` drive mapped to the tree. Headless layers draw nothing: anything visual goes on one numbered checklist for the user.
