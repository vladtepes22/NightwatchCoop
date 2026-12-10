"""Run every native unit test program (CMake targets named *-test) found in the build directory.

`python -m pytest tests` used to ignore them, so a failing C++ test went unnoticed. Build them first:
  python scripts/run_party_tests.py --all   (builds and runs them all)   or
  python tools/agent/build.py out/gpu --target <name>-test
The build directory is out/gpu, or BB_NATIVE_TEST_DIR. Programs that are not built are not run (skipped with a
reason when none is built); a program that exits non-zero fails its test with its output.
"""
import os
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
BUILD = Path(os.environ.get("BB_NATIVE_TEST_DIR") or ROOT / "out" / "gpu")
# Need the user's own game files / tables: run by hand (scripts/run_party_tests.py --with-game-data).
NEEDS_GAME_DATA = {"party-desync-test"}
# Take arguments; their own pytest modules (tests/test_ip_masking.py, tests/test_savecommit.py) drive them.
NEEDS_ARGS = {"ipmask-test", "savecommit-test"}
EXES = sorted(p for p in BUILD.glob("*-test*") if p.is_file() and p.name.endswith(("-test", "-test.exe"))
              and p.stem not in NEEDS_GAME_DATA | NEEDS_ARGS) if BUILD.is_dir() else []


def test_native_tests_are_built():
    if not EXES:
        pytest.skip(f"no native *-test programs in {BUILD}: python scripts/run_party_tests.py --all "
                    "(or set BB_NATIVE_TEST_DIR)")


@pytest.mark.parametrize("exe", EXES, ids=[p.stem for p in EXES])
def test_native(exe):
    env = dict(os.environ)
    if os.name == "nt":  # the programs link the MinGW runtime DLLs dynamically
        env["PATH"] = os.pathsep.join([r"C:\msys64\mingw64\bin", env.get("PATH", "")])
    try:
        run = subprocess.run([str(exe)], capture_output=True, timeout=300, cwd=ROOT, env=env)
    except subprocess.TimeoutExpired:
        pytest.fail(f"{exe.name} timed out after 300 s")
    out = (run.stdout + run.stderr).decode("utf-8", "replace")
    assert run.returncode == 0, f"{exe.name} exit {run.returncode}\n{out[-3000:]}"
