"""Nightwatch QA gate: runs the test layers a change needs and prints one PASS / FAIL table.

    python tools/qa.py plan  --level change            # what a change needs, from the touched files
    python tools/qa.py run   --level change            # ... and run it
    python tools/qa.py run   --level merge             # native + Python + launcher checks + a world from the tree
    python tools/qa.py run   --level release --package <dir>   # + full build, smoke, co-op rows, privacy
    python tools/qa.py run   --only native,launcher    # named layers
    python tools/qa.py run   --level release --all     # also what did not change since the last release tag

Slow checks run only when something they depend on changed (tools/qa_covers.py): each co-op row but `join`, the generator, world
and worker layers and native's gpu tests, against the newest release tag (merge, release) or the diff base (change). The
report names what was left out. Named layers (--only) and rows (--scenario) always run.

Layers (QA_TESTING.md has the why of each):
  build     cmake out/gpu + build.sh (LTO default; re-hashes the party build ID)
  native    ninja seamless-tests + ctest -j8 (change level: ctest -LE gpu; the gpu-labelled tests run at merge and release)
  python    engine/tests through pytest (CLANG64 Python 3.12): unittest classes and plain pytest functions alike
  tools     tools/ Python tests through pytest: area_check, catalog_build, recipe_catalog, tools/merger/tests (the merger's game
            round trip reads the game, --game; skips without it)
  worker    tools/online-worker: npm test (vitest in the Workers pool + the protocol vectors); npm ci first when
            node_modules is missing. Never deploys, never starts wrangler dev
  relay     tools/relay-server: npm test (node --test; needs node >= 24)
  launcher  dotnet SeamlessTests, LocalizationChecks, DisplayChecks
  smoke     tools/smoke-game.py: one headless, muted new game (party tick, new-game progression, no crash line); it ends
            20 s after the last proof. The release level starts it cold, as a player's first start, and lets it run on
            to --smoke-seconds
  coop      tools/smoke-coop.py rows from tools/qa_scenarios.json (host + guest, headless, isolated saves)
  generator tools/randomizer unit tests (needs the game's files; about 15 min)
  world     the randomizer through the launcher: a world is generated and found as a world (needs the game's files; no
            game runs). Without --package the tree's own generator (tools/randomizer, as packaged) on the Python the
            package ships; with --package that package's, which must also equal the tree's
  privacy   tools/privacy-scan.py on the package + no game-derived files in it

Every run writes work/qa/<run>/report.md, report.json and one log per layer. Exit 1 when a layer fails.
A failing layer also prints a short note (failures.txt: failed tests, first errors, a co-op row's missing
line with the party lines before it): read that, not the layer logs or the games' session logs.
Native builds run from a subst drive mapped to this tree (exes built under C:\\Users embed the user name);
`release` refuses to build without one.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.request
import zipfile

from artifacts import artifact_root
import qa_covers
from smoke_common import CRASH_RX, listed_games, process_alive, stuck_games

REPO = Path(__file__).resolve().parent.parent
BASH = Path(r'C:\msys64\usr\bin\bash.exe')
PYTHON = Path(os.environ.get('BB_QA_PYTHON', r'C:\msys64\clang64\bin\python.exe'))
LAYERS = ['build', 'native', 'python', 'tools', 'worker', 'relay', 'launcher', 'generator', 'smoke', 'coop', 'world',
          'privacy']
LEVELS = {
    'merge': ['native', 'python', 'tools', 'worker', 'relay', 'launcher', 'world'],
    'release': ['build', 'native', 'python', 'tools', 'worker', 'relay', 'launcher', 'generator', 'smoke', 'coop', 'world',
                'privacy'],
}
# The Python tests of tools/ (the generator's own tests are the generator layer).
TOOLS_TESTS = ['tools/test_area_check.py', 'tools/test_recipe_catalog.py', 'tools/test_catalog_build.py',
               'tools/merger/tests']
# Touched path -> layers; the first matching rule wins (a party-only change needs the co-op rows, not the solo
# smoke). The order of LAYERS decides the run order.
RULES = [
    (r'^engine/gpu/shim/(party|net)/', ['native', 'coop']),
    (r'^engine/(tests/.*\.(c|cc|cpp|h)$|gpu/cmake/)', ['native']),
    (r'^engine/gpu/shim/area_check_rules\.h$', ['native', 'tools', 'smoke']),  # tools/area_check.py reads its place list
    (r'^engine/(gpu|src|start)/', ['native', 'smoke']),
    (r'^engine/(scripts/|tools/|tests/.*\.py$)', ['python']),
    # The launcher's side of a world (its folder name, manifest, code, the generator's command line) and the generator
    # change together: either side alone needs a world made through both (python: the source-only checks of the pair).
    (r'^launcher/windows/(BloodborneLauncher/(Core/(Randomizer|WorldCode|Paths)|Views/RandomizerPage)|SeamlessTests/(Randomizer\w*|Program))\.cs$',
     ['python', 'launcher', 'world']),
    (r'^launcher/', ['launcher']),
    (r'^tools/randomizer/', ['python', 'generator', 'world']),
    (r'^tools/(package-seamless|release)\.ps1$', ['smoke']),
    (r'^tools/(smoke[-_]|qa|artifacts)', ['python']),
    (r'^tools/online-worker/', ['worker']),
    (r'^tools/relay-server/', ['relay']),
    (r'^tools/(merger/|(test_)?(area_check|catalog_build|recipe_catalog)\.py$)', ['tools']),
]
GAME_FILES = ('eboot.elf', 'boot-linked.bin')
GENERATOR = REPO / 'tools' / 'randomizer'


def parse_ctest(out):
    """(summary found, text) from ctest output: "100% tests passed out of 65", or "96% tests passed,
    2 tests failed out of 65" followed by the failed tests' list."""
    m = re.search(r'\d+% tests passed(?:, (\d+) tests? failed)? out of (\d+)', out)
    if not m:
        return False, 'no ctest summary'
    total, bad = int(m.group(2)), int(m.group(1) or 0)
    failed = re.findall(r'^\s*\d+ - (\S+) \(', out, re.M)
    return True, f'ctest {total - bad}/{total}' + (': ' + ', '.join(failed[:5]) if bad else '')


def parse_pytest(out):
    """(summary found, text) from pytest's last line: "3 failed, 150 passed, 19 skipped, 2 warnings, 16 errors in
    33.62s" (with or without the ==== around it)."""
    line = next((l for l in reversed(out.splitlines()) if re.search(r'\d+ (passed|failed|errors?|skipped)\b.* in [\d.]+s', l)
                 or re.search(r'no tests ran in', l)), None)
    if line is None:
        return False, 'no pytest summary'
    counts = {'errors' if kind == 'error' else kind: int(n)
              for n, kind in re.findall(r'(\d+) (passed|failed|errors?|skipped|xfailed|xpassed)\b', line)}
    total = sum(counts.values())
    parts = [f'{counts[k]} {k}' for k in ('passed', 'failed', 'errors', 'skipped', 'xfailed', 'xpassed') if counts.get(k)]
    return True, f"{total} tests: {', '.join(parts) or 'none ran'}"


def pick(out, pattern, limit=12):
    """The first `limit` lines of `out` matching `pattern`, trimmed: a failure note, not a log."""
    return [l.strip()[:200] for l in out.splitlines() if re.search(pattern, l)][:limit]


def running_games():
    """Pids of every bb-probe.exe that runs on this PC (another session's test, the user's own game). One that has exited
    but stays listed is not waited for: it never goes (smoke_common.stuck_games says so)."""
    return [str(pid) for pid, _ in listed_games() if process_alive(pid)]


def git(*args):
    return subprocess.run(['git', '-C', str(REPO), *args], capture_output=True, encoding='utf-8', errors='replace').stdout


def default_base():
    """The release line's main: fork/main here, upstream/main or origin/main in a contributor's clone."""
    for ref in ('fork/main', 'upstream/main', 'origin/main'):
        if git('rev-parse', '--verify', '--quiet', ref).strip():
            return ref
    return 'fork/main'


def touched(base):
    names = set(git('diff', '--name-only', f'{base}...HEAD').split())
    names |= set(git('diff', '--name-only', 'HEAD').split())
    names |= set(git('ls-files', '--others', '--exclude-standard').split())
    return sorted(names)


def layers_for(paths):
    wanted = set()
    for path in paths:
        for pattern, layers in RULES:
            if re.search(pattern, path):
                wanted.update(layers)
                break
    return [layer for layer in LAYERS if layer in wanted]


def generator_modules(folder=GENERATOR):
    """The generator as tools/package-seamless.ps1 ships it: the folder's own .py files (no tests), name -> bytes."""
    return {p.name: p.read_bytes() for p in sorted(Path(folder).glob('*.py')) if not p.name.startswith('_')}


def generator_difference(packaged, tree=None):
    """'' when a package's randomizer/source is this tree's generator, else what differs (a package made from another
    commit pairs this launcher with another generator: v0.3.2)."""
    tree = generator_modules() if tree is None else tree
    theirs = generator_modules(packaged)
    parts = [(label, names) for label, names in (
        ('changed', [n for n in tree if n in theirs and theirs[n] != tree[n]]),
        ('missing', [n for n in tree if n not in theirs]),
        ('extra', [n for n in theirs if n not in tree])) if names]
    return '; '.join(f"{label} {', '.join(names[:4])}{' ...' if len(names) > 4 else ''}" for label, names in parts)


def subst_drive():
    """The drive letter subst maps to this tree, e.g. 'N:' (None when there is none)."""
    out = subprocess.run(['cmd', '/c', 'subst'], capture_output=True, text=True).stdout
    for line in out.splitlines():
        m = re.match(r'^([A-Z]:)\\: => (.+)$', line.strip())
        if m and (REPO.drive.upper() == m.group(1) or Path(m.group(2)).resolve() == REPO.resolve()):
            return m.group(1)
    return None


class Run:
    def __init__(self, args):
        self.args = args
        self.name = f'{datetime.now():%Y%m%d-%H%M%S}-{args.label or args.level or "only"}'
        self.dir = REPO / 'work' / 'qa' / self.name
        self.drive = subst_drive()
        self.results = {}
        self.notes = {}
        self.left_out = {}   # slow layer (or 'gpu') -> why it does not run (qa_covers.pick_layers)
        self.scenarios = []  # the co-op rows to run
        self.skipped = {}    # the others -> why not
        self.cpu_free = threading.Event()  # native's build and parallel tests are over (its gpu tests may still run)

    def tree(self):
        """This tree as the MSYS2 shell sees it, through the subst drive when there is one."""
        if self.drive:
            return '/' + self.drive[0].lower()
        p = REPO.resolve().as_posix()
        return '/' + p[0].lower() + p[2:]

    def sh(self, layer, command, cwd=None, env=None, shell_bash=False, timeout=None):
        """Runs one step, appending its output to the layer's log; returns (exit code, output)."""
        log = self.dir / f'{layer}.log'
        full_env = dict(os.environ, **(env or {}))
        if shell_bash:
            full_env.update(MSYSTEM='CLANG64', CHERE_INVOKING='1')
            command = [str(BASH), '-lc', command]
        started = time.monotonic()
        try:
            proc = subprocess.run(command, cwd=cwd or REPO, env=full_env, capture_output=True, text=True,
                                  encoding='utf-8', errors='replace', timeout=timeout)
            code, out = proc.returncode, proc.stdout + proc.stderr
        except subprocess.TimeoutExpired as e:
            code, out = -1, f'{e.stdout or ""}{e.stderr or ""}\nTIMEOUT after {timeout} s'
        with log.open('a', encoding='utf-8') as f:
            f.write(f'$ {command if isinstance(command, str) else " ".join(map(str, command))}\n'
                    f'(exit {code}, {time.monotonic() - started:.0f} s)\n{out}\n')
        return code, out

    def done(self, layer, passed, summary, started, note=()):
        self.results[layer] = {'status': 'PASS' if passed else 'FAIL', 'summary': summary,
                               'seconds': round(time.monotonic() - started)}
        print(f"  {self.results[layer]['status']} {layer}: {summary}", flush=True)
        if not passed and note:
            self.notes[layer] = list(note)
            print('\n'.join('    ' + l for l in self.notes[layer][:30]), flush=True)
        return passed

    def game_slot(self, what):
        """Waits (up to --wait-games minutes) until no other game runs: two more ~9 GB games beside them
        starve each other and turn a run into noise. False when the PC stayed busy."""
        started = time.monotonic()
        for line in stuck_games():
            print(f'  {what}: {line}', flush=True)
        pids, told = running_games(), False
        while pids and time.monotonic() < started + self.args.wait_games * 60:
            # The previous row's games are gone a few seconds after it ends: say nothing about those.
            if not told and time.monotonic() > started + 20:
                print(f'  {what}: waiting for {len(pids)} other game(s) to exit (pids {", ".join(pids)})', flush=True)
                told = True
            time.sleep(0.5)
            pids = running_games()
        return not pids

    # Layers ---------------------------------------------------------------------------------------
    def build(self):
        t = time.monotonic()
        if not self.drive:
            return self.done('build', False, f'no subst drive maps to {REPO.name}: cmd /c "subst N: <tree>" first', t)
        jobs = os.environ.get('BB_JOBS', str(max(2, (os.cpu_count() or 4) - 2)))
        code, out = self.sh('build', f'cd {self.tree()}/engine && cmake out/gpu >/dev/null && BB_JOBS={jobs} bash build.sh',
                            shell_bash=True)
        tail = [l for l in out.splitlines() if 'error' in l.lower()][:1]
        return self.done('build', code == 0, 'build.sh exit 0' if code == 0 else f'exit {code}: {tail[0][:120] if tail else "see build.log"}', t,
                         pick(out, r'(?i)error|FAILED:'))

    def native(self):
        t = time.monotonic()
        code, out = self.sh('native', f'cd {self.tree()}/engine && ninja -C out/gpu seamless-tests', shell_bash=True)
        if code != 0:
            err = next((l for l in out.splitlines() if 'error:' in l), 'see native.log')
            return self.done('native', False, f'test build failed: {err[:140]}', t, pick(out, r'error:'))
        # The gpu-labelled tests (RUN_SERIAL, real Vulkan; motion-shader-test alone takes about 10 minutes) run at
        # merge and release and with --only; a change runs the rest. They come second, one at a time on an otherwise
        # idle CPU: the side layers run beside them (execute).
        quick = self.args.level == 'change'
        summaries, passed, note = [], True, []
        left_out = self.left_out.get('gpu')
        for label in ['-LE gpu'] if quick or left_out else ['-LE gpu', '-L gpu']:
            code, out = self.sh('native', f'cd {self.tree()}/engine/out/gpu && ctest -j8 --output-on-failure {label}',
                                shell_bash=True)
            self.cpu_free.set()
            found, summary = parse_ctest(out)
            passed &= code == 0 and found
            summaries.append(summary)
            if code != 0 or not found:
                note += pick(out, r'(?i)\*\*\*Failed|\(Failed\)|\(Timeout\)|assert|FAIL|error', 20)
        summary = summaries[0] + (' (without the gpu label)' if quick else f'; gpu label: {left_out or summaries[1]}')
        return self.done('native', passed, summary, t, note)

    def pytest(self, layer, paths, cwd, env=None):
        """One pytest run over `paths` (-rfE: a FAILED / ERROR line per failing test, for the note)."""
        t = time.monotonic()
        code, out = self.sh(layer, [str(PYTHON), '-m', 'pytest', *paths, '-q', '-rfE', '-p', 'no:cacheprovider'],
                            cwd=cwd, env=env)
        found, summary = parse_pytest(out)
        return self.done(layer, code == 0 and found, summary, t,
                         pick(out, r'^(FAILED|ERROR) |No module named|^E\s+\w*(Error|Exception)', 20))

    def python(self):
        # pytest, not unittest discover: a dozen files hold plain `def test_` functions that unittest never collected
        # (166 tests until Dec 2026); pytest runs those and the unittest classes. tests/conftest.py leaves out visy's
        # native runner (test_native_tests.py: ctest runs those exes here).
        # Some tests run the test exes ninja built (savecommit-test, name-filter-test): they need the MSYS2 DLLs.
        return self.pytest('python', ['tests'], REPO / 'engine', env={'PATH': self.game_env()['PATH']})

    def tools(self):
        return self.pytest('tools', TOOLS_TESTS, REPO, env={'BB_QA_GAME': self.args.game})

    def npm_test(self, layer, folder, summary_of):
        """`npm test` in tools/<folder>: (passed, summary, note). REPO is the tree's real path (Path.resolve()
        follows a subst drive): the Worker's vitest pool fails from a subst drive."""
        npm = shutil.which('npm')
        if not npm:
            return False, 'no npm on PATH', []
        base, extra = REPO / 'tools' / folder, ''
        if (base / 'package-lock.json').exists() and not (base / 'node_modules').is_dir():
            code, out = self.sh(layer, [npm, 'ci'], cwd=base, timeout=900)
            if code != 0:
                return False, f'npm ci exit {code}', pick(out, r'(?i)\berr', 10)
            extra = ' (npm ci first)'
        code, out = self.sh(layer, [npm, 'test'], cwd=base, env={'NO_COLOR': '1', 'FORCE_COLOR': '0', 'CI': '1'},
                            timeout=1800)
        return code == 0, summary_of(out) + extra, pick(out, r'(?i)\bFAIL\b|✖|×|^not ok|AssertionError|Error:', 20)

    def worker(self):
        t = time.monotonic()

        def summary(out):
            tests = re.search(r'^\s*Tests\s+(.+?)\s*$', out, re.M)
            vectors = re.findall(r'^(\w+)\.json: (\d+) vectors, (\d+) failures', out, re.M)
            return (f"vitest {tests.group(1) if tests else '?'}; vectors "
                    + (', '.join(f'{name} {n} ({bad} failed)' for name, n, bad in vectors) or 'not checked'))

        passed, text, note = self.npm_test('worker', 'online-worker', summary)
        return self.done('worker', passed, text, t, note)

    def relay(self):
        t = time.monotonic()
        try:
            version = subprocess.run(['node', '--version'], capture_output=True, text=True).stdout.strip()
        except OSError:
            version = ''
        major = re.match(r'v(\d+)', version)
        if not major or int(major.group(1)) < 24:  # package.json engines: node --test with globs and its reporter
            return self.done('relay', False, f"needs node >= 24, this PC has {version or 'no node'}", t)

        def summary(out):
            counts = dict(re.findall(r'^\S+ (tests|pass|fail|skipped|cancelled) (\d+)\s*$', out, re.M))
            return (f"node --test {counts.get('pass', '?')}/{counts.get('tests', '?')} passed"
                    + (f", {counts['fail']} failed" if counts.get('fail', '0') != '0' else ''))

        passed, text, note = self.npm_test('relay', 'relay-server', summary)
        return self.done('relay', passed, f'{text} ({version})', t, note)

    def generator(self):
        """The world generator's own tests. They read the game (BB_GAME) and the newest installed Nocturne; a case
        whose input is missing skips, so the summary names the skips."""
        t = time.monotonic()
        code, out = self.sh('generator', [str(PYTHON), '-I', '-B', '-m', 'unittest', 'discover', '-s', 'tools/randomizer/tests'],
                            env={'BB_GAME': self.args.game})
        ran = re.search(r'Ran (\d+) tests?', out)
        verdict = re.findall(r'^(OK.*|FAILED.*)$', out, re.M)
        return self.done('generator', code == 0, f'{ran.group(1) if ran else "?"} tests, {verdict[-1] if verdict else "no verdict"}', t,
                         pick(out, r'^(FAIL|ERROR): |^\w*(Error|Exception): ', 20))

    def launcher(self):
        t = time.monotonic()
        base = REPO / 'launcher' / 'windows'
        parts, ok, note = [], True, []
        for project in ['SeamlessTests', 'tests/LocalizationChecks', 'tests/DisplayChecks']:
            code, out = self.sh('launcher', ['dotnet', 'run', '--project', project], cwd=base)
            ok &= code == 0
            if code != 0:
                note += [f'{project}:'] + pick(out, r'(?i)fail|error|missing|expected', 10)
            zh = re.search(r'zh-CN (\d+/\d+)', out)
            parts.append(f"{project.split('/')[-1]} {'ok' if code == 0 else f'exit {code}'}{f' (zh-CN {zh.group(1)})' if zh else ''}")
        # The off-screen page renders (about 15 s, no display needed): every page must lay out and draw.
        code, out = self.sh('launcher', ['dotnet', 'run', '--project', 'SeamlessTests', '--', '--render-ui',
                                         str(self.dir / 'ui-render')], cwd=base)
        ok &= code == 0
        if code != 0:
            note += ['render-ui:'] + pick(out, r'(?i)fail|error|did not|exception', 10)
        parts.append(f"page renders {'ok' if code == 0 else f'exit {code}'}")
        fw_ok, fw = self.firewall(base)
        ok &= fw_ok
        parts.append(fw)
        return self.done('launcher', ok, ', '.join(parts), t, note)

    def firewall(self, base):
        """Fix firewall issues on the real firewall: a block rule for a dummy exe goes, the allow rules come.
        Needs an elevated shell; otherwise a skip with a note (not a failure)."""
        exe, port = r'C:\NightwatchQA\firewall-check\bb-probe.exe', '47977'
        code, out = self.sh('launcher', ['dotnet', 'run', '--project', 'SeamlessTests', '--', '--firewall-script', port, exe], cwd=base)
        if code != 0:
            return False, f'firewall script exit {code}'
        script = self.dir / 'firewall-script.ps1'
        lines = out.splitlines()
        first = next((i for i, l in enumerate(lines) if l.startswith('Get-NetFirewallApplicationFilter')), None)
        if first is None:
            return False, 'firewall script: no unblock line first'
        script.write_text('\n'.join(lines[first:first + 4]) + '\n', encoding='utf-8')
        code, out = self.sh('launcher', ['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                                         str(REPO / 'tools' / 'firewall-block-check.ps1'),
                                         '-ScriptFile', str(script), '-Exe', exe, '-Port', port])
        line = (out.strip().splitlines() or ['no output'])[-1]
        if code == 2:
            return True, 'firewall block-rule check SKIPPED (not elevated)'
        return code == 0, f"firewall block-rule check {'ok' if code == 0 else 'FAILED: ' + line[:100]}"

    def smoke(self):
        t = time.monotonic()
        if not self.game_slot('smoke'):
            return self.done('smoke', False, f'not run: other games still running after {self.args.wait_games} min', t)
        name = f'qa-{self.name}'
        # The release level: a player's first start (nothing prepared) and the whole time, for what only minutes show
        # (the texture cache frees what was unused for 120 s, reports every minute).
        whole = self.args.level == 'release'
        code, out = self.sh('smoke', [str(PYTHON), str(REPO / 'tools' / 'smoke-game.py'), '--seconds', str(self.args.smoke_seconds),
                                      '--name', name, '--new-game', '--game', self.args.game]
                            + (['--cold', '--soak'] if whole else []), env=self.game_env())
        tick = 'party tick seen: True' in out
        progressed = 'New-game progression verified: True' in out
        log = artifact_root() / f'smoke-{name}' / 'session.log'
        text = log.read_text(encoding='utf-8', errors='replace') if log.exists() else ''
        crashes = len(re.findall(CRASH_RX, text)) if log.exists() else -1
        summary = f'tick {tick}, new-game progression {progressed}, crash lines {crashes} ({time.monotonic() - t:.0f} s{", cold start" if whole else ""})'
        note = pick(text, CRASH_RX, 8) + [f'harness: {l}' for l in out.strip().splitlines()[-6:]] + [f'session log: {log}']
        return self.done('smoke', code == 0 and tick and progressed and crashes == 0, summary, t, note)

    def coop(self):
        t = time.monotonic()
        parts, ok, note = [], True, []
        for scenario in self.scenarios:
            # A timing-sensitive row is judged over several runs (--repeat); the summary shows the first failure.
            # Only the first failing run's note is kept in full; later failures add their folder.
            runs = [self.coop_row(scenario) for _ in range(self.args.repeat)]
            ok &= all(passed for passed, _, _ in runs)
            failed = [(summary, lines) for passed, summary, lines in runs if not passed]
            if failed:
                note += failed[0][1] + [f'  also failed: {lines[0]}' for _, lines in failed[1:]]
            shown = failed[0][0] if failed else runs[-1][1]
            parts.append(f'{scenario} ' + (f'{len(runs) - len(failed)}/{len(runs)} runs passed, ' if len(runs) > 1 else '') + shown)
        return self.done('coop', ok, '; '.join(parts), t, note)

    def coop_row(self, scenario):
        """One smoke-coop.py run of a row: (passed, summary, note lines: its failure.txt on a failure)."""
        if not self.game_slot(f'coop {scenario}'):
            return False, f'not run: other games still running after {self.args.wait_games} min', []
        code, out = self.sh('coop', [str(PYTHON), str(REPO / 'tools' / 'smoke-coop.py'), '--label', f'qa-{scenario}',
                                     '--scenario', scenario, '--game', self.args.game], env=self.game_env())
        m = re.search(r'evidence: (.+)$', out, re.M)
        evidence = Path(m.group(1).strip()) if m else None
        result = {}
        if evidence and (evidence / 'result.json').exists():
            result = json.loads((evidence / 'result.json').read_text(encoding='utf-8'))
        rows = result.get('expects', [])
        rows += [dict(r, expect='never ' + r['forbid']) for r in result.get('forbids', [])]
        passed = code == 0 and result.get('passed') is True
        miss = next((r['role'] + ': ' + r['expect'] for r in rows if not r['passed']), '')
        note = []
        if not passed:
            failure = evidence / 'failure.txt' if evidence else None
            note = [f'{scenario} ({evidence or "no evidence folder"}):']
            note += (failure.read_text(encoding='utf-8').splitlines() if failure and failure.exists()
                     else pick(out, r'(?i)error|Traceback|FAIL', 8))
        return passed, (f"{sum(r['passed'] for r in rows)}/{len(rows)} rows, "
                        f"joined {result.get('longest_continuous_join_seconds', 0):.0f} s" + (f' [missing {miss[:80]}]' if miss else '')
                        + ('' if passed else ' FAIL')), note

    def world(self):
        """The generator and this tree's launcher must agree on what a world is (v0.3.2 shipped a generator whose folder
        names its launcher did not know: every world ended as "The generator ended without writing a world"). With
        --package the package's generator, which must be this tree's; without, the tree's generator staged as a package."""
        t = time.monotonic()
        package = self.args.package
        if not Path(self.args.game).is_dir():
            return self.done('world', False, f'no game folder {self.args.game}: give --game or set BB_QA_GAME', t)
        if package:
            mode = 'package'
            if not (package / 'randomizer' / 'source' / 'randomizer.py').exists():
                return self.done('world', False, f'no randomizer/source/randomizer.py in the package {package}', t)
            differs = generator_difference(package / 'randomizer' / 'source')
            if differs:
                return self.done('world', False, f"the package's generator is not this tree's tools/randomizer ({differs}): package again", t)
        else:
            mode = 'tree'
            package = self.dir / 'world-package'
            problem = self.stage_world_package(package)
            if problem:
                return self.done('world', False, f'tree: {problem}', t)
        mods = self.dir / 'world-mods'
        mods.mkdir(parents=True, exist_ok=True)
        code, out = self.sh('world', ['dotnet', 'run', '--project', 'SeamlessTests', '--', '--world-generate',
                                      str(package), self.args.game, str(mods)], cwd=REPO / 'launcher' / 'windows', timeout=900)
        if mode == 'tree':
            shutil.rmtree(package, ignore_errors=True)  # a copy of the tree's files and ~20 MB of Python
        made = re.search(r"^generated .*$", out, re.M)
        passed = code == 0 and 'world-generate ok' in out
        problems = pick(out, r'FAIL|Exception|error [A-Z]+\d+|TIMEOUT', 8)
        problems.append('the generator wrote: ' + (', '.join(f"'{p.name}'" for p in sorted(mods.iterdir())[:6]) or 'nothing'))
        if passed:
            shutil.rmtree(mods, ignore_errors=True)  # ~50 MB a world; a failed run keeps it
        summary = made.group(0) if made else f'exit {code}'
        if not passed and problems:
            summary += ': ' + re.sub(r'^Unhandled exception\. ', '', problems[0])[:160]
        return self.done('world', passed, f'{mode}: {summary}', t, problems)

    def stage_world_package(self, package):
        """What the launcher needs of a package to make a world, from the tree: randomizer/source as
        tools/package-seamless.ps1 fills it, and seamless/python, the embedded Python that script ships (its version
        and its archive in work/downloads; fetched from python.org once). Returns a problem's text, or None."""
        source = package / 'randomizer' / 'source'
        source.mkdir(parents=True, exist_ok=True)
        for name, data in generator_modules().items():
            (source / name).write_bytes(data)
        if not (source / 'randomizer.py').exists():
            return 'no tools/randomizer/randomizer.py'
        m = re.search(r"\$pythonVersion = '(\d+)\.(\d+)\.(\d+)'", (REPO / 'tools' / 'package-seamless.ps1').read_text(encoding='utf-8'))
        if not m:
            return 'no $pythonVersion in tools/package-seamless.ps1'
        version = '.'.join(m.groups())
        archive = REPO / 'work' / 'downloads' / f'python-{version}-embed-amd64.zip'
        if not archive.exists():
            archive.parent.mkdir(parents=True, exist_ok=True)
            part = archive.with_suffix('.part')
            try:
                with urllib.request.urlopen(f'https://www.python.org/ftp/python/{version}/{archive.name}', timeout=120) as r:
                    part.write_bytes(r.read())
            except OSError as e:
                return f'no {archive.name} in work/downloads and python.org did not give it ({e})'
            part.replace(archive)
        python = package / 'seamless' / 'python'
        with zipfile.ZipFile(archive) as z:
            z.extractall(python)
        tag = f'python{m.group(1)}{m.group(2)}'
        (python / f'{tag}._pth').write_text(f'{tag}.zip\n.\n..\\scripts\n', encoding='ascii', newline='\n')
        code, out = self.sh('world', ['powershell', '-NoProfile', '-Command',
                                      f"(Get-AuthenticodeSignature -FilePath '{python / 'python.exe'}').Status"])
        if out.strip() != 'Valid':
            return f'the embedded Python {version} has no valid signature ({out.strip()[:60] or code})'
        return None

    def privacy(self):
        t = time.monotonic()
        package = self.args.package
        if not package:
            return self.done('privacy', False, 'needs --package <package dir>', t)
        # The patterns (user name, friends' names, addresses) live outside the repo, as for tools/release.ps1.
        patterns_file = Path(os.environ.get('USERPROFILE', '~')) / '.nightwatch-privacy-patterns.txt'
        if not patterns_file.exists():
            return self.done('privacy', False, f'no patterns file {patterns_file.name} in the user profile', t)
        patterns = [p.strip() for p in patterns_file.read_text(encoding='utf-8-sig').splitlines() if p.strip()]
        code, out = self.sh('privacy', [str(PYTHON), str(REPO / 'tools' / 'privacy-scan.py'), str(package), *patterns])
        game = [str(p.relative_to(package)) for name in GAME_FILES for p in Path(package).rglob(name)]
        saves = [str(p.relative_to(package)) for p in Path(package).rglob('SPRJ0005')]
        bad = game + saves
        summary = f"scan exit {code}: {out.strip().splitlines()[0][:100] if out.strip() else 'no output'}"
        if bad:
            summary += f'; game-derived files: {", ".join(bad[:3])}'
        return self.done('privacy', code == 0 and not bad, summary, t)

    def game_env(self):
        return {'PATH': r'C:\msys64\clang64\bin;' + os.environ.get('PATH', ''), 'BB_ARTIFACT_ROOT': str(artifact_root())}

    # Driver ---------------------------------------------------------------------------------------
    def execute(self, layers):
        self.dir.mkdir(parents=True, exist_ok=True)
        head = git('log', '-1', '--format=%h %s').strip()
        print(f'QA run {self.name} on {head[:70]} (drive {self.drive or "none"}): {", ".join(layers)}', flush=True)
        started = time.monotonic()
        # The build comes first (smoke needs its exes). Then what needs no game, side by side where it can be:
        #   native + launcher       native's build and parallel tests load every core;
        #   tools, worker, relay    sockets and a workerd pool: beside each other, once those are over;
        #   world                   after launcher (one build output), beside the same three.
        # python and generator run alone after all of it: the Python tests hold timing tests (test_logdrain) that fail
        # beside a test build or the generator's tests. Then the games, one after another (a host and a guest already
        # make two), with nothing beside them.
        if 'build' in layers and not self.build():
            layers = [l for l in layers if l in ('python', 'tools', 'worker', 'relay', 'generator', 'launcher')]
        if 'native' not in layers:
            self.cpu_free.set()
        for layer in [l for l in layers if l in self.left_out]:
            self.results[layer] = {'status': 'UNCHANGED', 'summary': f'not run: {self.left_out[layer]}', 'seconds': 0}
            print(f'  UNCHANGED {layer}: not run: {self.left_out[layer]}', flush=True)

        def chain(*names):
            for layer in names:
                if layer in layers and layer not in self.left_out:
                    if layer not in ('native', 'launcher'):
                        self.cpu_free.wait()
                    getattr(self, layer)()

        def native():
            try:
                chain('native')
            finally:
                self.cpu_free.set()  # a failed test build too
        jobs = [native, lambda: chain('launcher', 'world'), lambda: chain('tools'), lambda: chain('worker', 'relay')]
        with ThreadPoolExecutor(max_workers=len(jobs)) as pool:
            for job in [pool.submit(job) for job in jobs]:
                job.result()
        chain('python')
        chain('generator')
        for layer in [l for l in layers if l in ('smoke', 'coop', 'privacy')]:
            if layer in ('smoke', 'coop') and self.results.get('native', {}).get('status') == 'FAIL':
                self.results[layer] = {'status': 'SKIP', 'summary': 'native failed', 'seconds': 0}
                print(f'  SKIP {layer}: native failed', flush=True)
                continue
            getattr(self, layer)()
        self.report(layers, head, time.monotonic() - started)
        return all(r['status'] in ('PASS', 'UNCHANGED') for r in self.results.values())

    def skipped_rows(self):
        """'bossregion, guestrest (unchanged since v0.3.4); fiverejoin (by hand only ...)'"""
        reasons = {}
        for row, why in self.skipped.items():
            reasons.setdefault(why, []).append(row)
        return '; '.join(f"{', '.join(rows)} ({why})" for why, rows in reasons.items())

    def report(self, layers, head, seconds):
        verdict = 'PASS' if all(r['status'] in ('PASS', 'UNCHANGED') for r in self.results.values()) else 'FAIL'
        data = {'run': self.name, 'commit': head, 'level': self.args.level, 'layers': layers, 'verdict': verdict,
                'seconds': round(seconds), 'results': self.results,
                'rows_not_run': self.skipped if 'coop' in layers else {},
                'dirty': bool(git('status', '--porcelain', '--untracked-files=no').strip())}
        (self.dir / 'report.json').write_text(json.dumps(data, indent=2), encoding='utf-8')
        if self.notes:
            (self.dir / 'failures.txt').write_text(''.join(f'# {layer}\n' + '\n'.join(lines) + '\n\n'
                                                           for layer, lines in self.notes.items()),
                                                   encoding='utf-8', newline='\n')
        lines = [f'# QA {self.name}: {verdict}', '', f'Commit `{head}`' + (' (uncommitted changes)' if data['dirty'] else ''),
                 f'Level {self.args.level or "-"}, {round(seconds / 60)} min', '', '| Layer | Result | Time | Summary |', '|---|---|---|---|']
        for layer in layers:
            r = self.results.get(layer, {'status': 'SKIP', 'summary': '', 'seconds': 0})
            lines.append(f"| {layer} | {r['status']} | {r['seconds']} s | {r['summary']} |")
        if 'coop' in layers and self.skipped:
            lines += ['', 'Co-op rows not run: ' + self.skipped_rows() + '.']
        if self.notes:
            lines += ['', f'Failure notes: `failures.txt` ({", ".join(self.notes)}).']
        lines += ['', 'Not covered by these layers: anything a player sees (headless runs draw nothing), real networks,',
                  'more than two players, long sessions. Those go on the visible / playtest checklist.']
        (self.dir / 'report.md').write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
        print(f'{verdict}: {self.dir / "report.md"}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('action', choices=['plan', 'run'])
    parser.add_argument('--level', choices=['change', 'merge', 'release'])
    parser.add_argument('--only', help='Comma-separated layers instead of a level.')
    parser.add_argument('--base', help='change level: diff base (default the first of fork/main, upstream/main, origin/main).')
    parser.add_argument('--scenario', help='coop rows to run (comma-separated; default: join and each row whose covered code changed).')
    parser.add_argument('--all', action='store_true', help='Run the slow layers and rows whose code did not change too.')
    parser.add_argument('--package', type=Path, help="Package folder for the world and privacy layers (world without it: the tree's generator).")
    parser.add_argument('--game', default=os.environ.get('BB_QA_GAME', r'C:\Games\CUSA03173'))
    parser.add_argument('--smoke-seconds', type=int, default=240,
                        help="smoke: its deadline (it ends once proven); at the release level its whole length.")
    parser.add_argument('--wait-games', type=int, default=30,
                        help='smoke / coop: minutes to wait for games already running on this PC (default 30).')
    parser.add_argument('--repeat', type=int, default=1, help='coop: run each row N times (timing-sensitive rows: 3).')
    parser.add_argument('--label', help='Name part of the run folder.')
    args = parser.parse_args()
    args.base = args.base or default_base()
    if not args.level and not args.only:
        parser.error('give --level or --only')
    rows = json.loads((REPO / 'tools' / 'qa_scenarios.json').read_text(encoding='utf-8'))
    # A change compares with its base; a merge, a release and named layers with the last release.
    reference = args.base if args.level == 'change' else qa_covers.release_tag(git)
    paths = touched(reference) if reference and git('rev-parse', '--verify', '--quiet', reference).strip() else None
    if paths is None:
        reference = None
    picked, skipped = qa_covers.pick_rows(rows, paths or [], reference, qa_covers.rows_at(git, reference) if reference else None,
                                          args.all)
    run = Run(args)
    if args.only:
        layers = [l for l in LAYERS if l in args.only.split(',')]
        reason = 'named layers'
    elif args.level == 'change':
        layers = layers_for(touched(args.base))
        # Code of a row outside the party's folders (the relay server, the Worker's mailbox): the rows run too.
        if reference and set(picked) - set(qa_covers.ALWAYS) and 'coop' not in layers:
            layers = [l for l in LAYERS if l in layers or l == 'coop']
        reason = f'{len(touched(args.base))} touched file(s) since {args.base}'
    else:
        layers = LEVELS[args.level]
        reason = f'{args.level} level'
        run.left_out = qa_covers.pick_layers(layers, paths or [], reference, args.all, args.package is not None)
    run.scenarios = args.scenario.split(',') if args.scenario else [name for name in rows if name in picked]
    run.skipped = {} if args.scenario else skipped
    print(f'Layers ({reason}): {", ".join(layers) or "none"}'
          + (f'; co-op rows: {", ".join(run.scenarios)}' if 'coop' in layers else '')
          + (f'; not run: {run.skipped_rows()}' if 'coop' in layers and run.skipped else ''))
    for layer, why in run.left_out.items():
        print(f"  left out: {'the gpu tests of native' if layer == 'gpu' else layer}: {why}")
    if args.action == 'plan' or not layers:
        if args.level == 'change' and args.action == 'plan':
            for path in touched(args.base)[:40]:
                print(f'  {path} -> {", ".join(layers_for([path])) or "-"}')
        if args.action == 'plan' and 'coop' in layers and not args.scenario:
            for name in run.scenarios:
                print(f'  row {name}: {picked[name]}')
        return 0
    if args.level == 'release' and not run.drive:
        print('release level: map a subst drive to this tree first (exes built under C:\\Users embed the user name)')
        return 1
    return 0 if run.execute(layers) else 1


if __name__ == '__main__':
    sys.exit(main())
