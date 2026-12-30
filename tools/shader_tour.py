"""Fill the shader cache by a hidden tour of the whole game, for the shipped shader catalog.

The game plays itself (visy's world warper, BB_WORLD_WARPER: every lamp and respawn point, camera, weapons, one of each
enemy kind, cutscenes, times of day), without a window but with its draws recorded (BB_HEADLESS_DRAWS=1), on a copy of a
save, from an empty cache. This script starts it, ends it when it hangs, starts it again where it stopped (the
warper's progress file) and at the end joins the cache with the shipped catalog and counts what is new. Nothing outside
--work is written.

  python -I tools/shader_tour.py --package <NightwatchCoop folder> --save <...\\user\\savedata> --work <folder>
      [--tour tour,bosses] [--set upscaler=dlss] [--env NAME=VALUE] [--yield-to SomeGame.exe] [--count-only]

--package is only copied (once). Another settings run: the same --work with --set and --again, which starts a new tour
into the same cache. When another Nightwatch game or a --yield-to program runs, the tour ends its own game and stops;
the same command goes on later. With --wait it waits for that program's end and goes on by itself.
"""
import argparse
import csv
import ctypes
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path, PureWindowsPath

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves the script's folder out
import catalog_intake
from area_check import GAME, game_env, game_pids
from smoke_common import LogFollower, crash_lines, stuck_games

STATE = 'world_warper_state.txt'
WARPER = 'World warper: '
RESTART = 'a fresh game after {} places'
SAME_PLACE = 3  # starts in a row that end at the same place with none finished: stop (the warper leaves out a place of its
# tour after two, but not one of the time-of-day pass)


def set_ini(path, items):
    """key=value lines replaced in place, new keys added at the end."""
    lines = path.read_text(encoding='utf-8').splitlines()
    for item in items:
        key, sep, _ = item.partition('=')
        if not sep or not key:
            raise SystemExit(f'--set needs key=value: {item}')
        at = next((i for i, line in enumerate(lines) if line.partition('=')[0] == key), None)
        if at is None:
            lines.append(item)
        else:
            lines[at] = item
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')


def prepare(a):
    """The run's own copy of the package without its catalog (so the cache starts empty), the save and the settings."""
    root = a.work / 'NightwatchCoop'
    if not (root / 'engine').is_dir():
        shutil.copytree(a.package, root, ignore=shutil.ignore_patterns('shader-catalog', 'Nightwatch Co-op.exe', 'user',
                                                                       'randomizer', 'map-generator', 'merger', 'logs'))
    save = root / 'user' / 'savedata'
    if not save.exists():
        shutil.copytree(a.save, save)
    set_ini(root / 'bbport.ini', ['fullscreen=0', 'online_enabled=0', *a.set])
    return root


def cache_counts(cache):
    """(pipelines, shaders) in a cache folder."""
    names = [p.suffix for p in cache.iterdir()] if cache.is_dir() else []
    return names.count('.key'), names.count('.meta')


def finished_places(state):
    """The progress file's lines that end a place (done, skip, time of day, cutscene), and whether the tour is over."""
    lines = state.read_text(encoding='utf-8', errors='replace').splitlines() if state.exists() else []
    return sum(line.split(' ')[0] in ('done', 'skip', 'tod', 'remook') for line in lines), 'finished' in lines


def rest_point(state):
    """(places and steps outside one that are over, no place is under way): when a game can be ended without loss. A cutscene
    counts only in the pass after the tour: before that it is a part of its place."""
    count, under_way = 0, False
    for line in state.read_text(encoding='utf-8', errors='replace').splitlines() if state.exists() else []:
        word = line.split(' ')[0]
        if word == 'start':
            under_way = True
        elif word in ('done', 'skip', 'tod') or (word == 'remook' and not under_way):
            count, under_way = count + 1, False
    return count, not under_way


def forget_start(state):
    """Takes back a place's start when this script ended the game there: the warper gives a place up after two starts."""
    text = state.read_text(encoding='utf-8', errors='replace') if state.exists() else ''
    head, sep, last = text.rstrip('\n').rpartition('\n')
    if last.startswith('start '):
        state.write_text(head + sep, encoding='utf-8', newline='\n')


def tree_bytes(folder):
    return sum(p.stat().st_size for p in folder.rglob('*') if p.is_file())


def program_of(pid):
    """The path of a process's exe, '' when Windows does not say."""
    k32 = ctypes.WinDLL('kernel32')
    k32.OpenProcess.restype = ctypes.c_void_p
    handle = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return ''
    text, size = ctypes.create_unicode_buffer(1024), ctypes.c_ulong(1024)
    ok = k32.QueryFullProcessImageNameW(ctypes.c_void_p(handle), 0, text, ctypes.byref(size))
    k32.CloseHandle(ctypes.c_void_p(handle))
    return text.value if ok else ''


class Watch:
    """When a run has to be ended from outside. step(new log text, now) returns why, or None."""

    def __init__(self, now, quiet_seconds, place_seconds):
        self.quiet_seconds, self.place_seconds = quiet_seconds, place_seconds
        self.moved_at = self.place_at = now
        self.place = 'the start'
        self.crashes = []
        self.crashed_at = None
        self.fps = []  # the engine's 'Load: N FPS' lines since the warp to this place

    def step(self, text, now):
        for line in text.splitlines():
            if m := re.match(r'Load: ([\d.]+) FPS', line):
                self.fps.append(float(m[1]))
            if WARPER in line and 'curve:' not in line:
                self.moved_at = now
                if 'warping to ' in line:
                    self.place, self.place_at = line.split('warping to ', 1)[1], now
                    self.fps = []
        self.crashes += crash_lines(text)
        if self.crashes and self.crashed_at is None:
            self.crashed_at = now
        if self.crashed_at is not None and now - self.crashed_at > 20:
            return f'crashed at {self.place}: {self.crashes[0]}'
        if now - self.moved_at > self.quiet_seconds:
            return f'no progress for {self.quiet_seconds} s at {self.place}'
        if now - self.place_at > self.place_seconds:
            return f'over {self.place_seconds} s at {self.place}'
        return None


def in_the_way(a):
    """Another Nightwatch game (not from this tour's folder), or a --yield-to program, that runs now."""
    def own(pid):  # as paths, not text: MSYS2's Python writes --work with forward slashes
        return PureWindowsPath(program_of(pid)).is_relative_to(PureWindowsPath(a.work))
    # The second look: a game of ours that ended between the list and the question has no path either.
    if any(not own(pid) and pid in game_pids() for pid in game_pids()):
        return 'another Nightwatch game'
    return next((name for name in a.yield_to if game_pids(name.lower())), None)


def disk_trouble(a):
    """Why the tour has to stop for the disk, or None."""
    free, used = shutil.disk_usage(a.work).free / 2**30, tree_bytes(a.work) / 2**30
    if free < a.min_free_gb:
        return f'disk: only {free:.1f} GB free (--min-free-gb {a.min_free_gb})'
    if used > a.max_gb:
        return f'disk: the tour uses {used:.1f} GB (--max-gb {a.max_gb})'
    return None


def one_run(a, root, number):
    """One game, to its end or until it has to be ended. Returns (why it ended, the last place, the tour is over)."""
    log = a.work / 'logs' / f'run-{number:02}.log'
    log.parent.mkdir(exist_ok=True)
    state, cache = root / 'user' / STATE, root / 'user' / 'cache' / catalog_intake.GAME
    extra = dict(item.split('=', 1) for item in a.env)
    env = game_env(root, log, '', {'BB_HEADLESS': '1', 'BB_HEADLESS_DRAWS': '1', 'BB_AUDIO': 'none', 'BB_FPS': '60',
                                   'BB_WORLD_WARPER': a.tour, 'BB_WORLD_WARPER_STATE': str(state), **extra})
    del env['BB_AREA_CHECK'], env['BB_FPS_LIMIT']
    follow = LogFollower(log)
    with log.with_suffix('.start.txt').open('w') as out:
        game = subprocess.Popen([str(root / 'engine' / 'out' / 'bb-start.exe'), '--game-dir', a.game],
                                cwd=root / 'engine', env=env, stdout=out, stderr=out,
                                creationflags=subprocess.CREATE_NO_WINDOW)
    watch = Watch(time.monotonic(), a.quiet_seconds, a.place_seconds)
    why, places, over, disk_at = None, finished_places(state)[0], False, 0
    rested = rest_point(state)[0]
    try:
        while game.poll() is None and why is None:
            time.sleep(2)
            text = follow.poll()
            place, fps = watch.place, watch.fps  # step() starts a new list at the next warp
            why = watch.step(text, time.monotonic())
            over |= WARPER + 'done:' in text  # a cutscenes-only tour writes no "finished"
            for line in text.splitlines():
                if WARPER in line and re.search(r'\[\d+/\d+\]|time of day \S+.* \d+/\d+|cutscene|FAILED|skipped|coverage', line):
                    print(line[:230], flush=True)
            now_done = finished_places(state)[0]
            if now_done != places:
                places = now_done
                with (a.work / 'places.csv').open('a', newline='') as f:
                    csv.writer(f).writerow([time.strftime('%H:%M:%S'), number, place, *cache_counts(cache),
                                            statistics.median(fps) if fps else ''])
                count, safe = rest_point(state)
                if why is None and a.places_per_run and count - rested >= a.places_per_run and safe:
                    why = RESTART.format(count - rested)
            if why is None and (blocker := in_the_way(a)):
                why = f'made room for {blocker}'
            if why is None and time.monotonic() - disk_at > 60:
                disk_at, why = time.monotonic(), disk_trouble(a)
    finally:
        if game.poll() is None:  # only this script's own tree
            subprocess.run(['taskkill', '/PID', str(game.pid), '/T', '/F'], capture_output=True)
        game.wait(60)
    rest = follow.poll()
    watch.crashes += crash_lines(rest)
    over |= WARPER + 'done:' in rest
    if why is None:
        why = f'exit {game.returncode}'
        if watch.crashes or game.returncode or not over:
            why += f' at {watch.place}' + (f': {watch.crashes[0]}' if watch.crashes else '')
    return why, watch.place, over


def compare(a, root):
    """The cache against the shipped catalog of its GPU vendor, joined with it in --work\\catalog. Joined by the shader lab
    (--seed-cache), not by file name: a permutation's number is only its order in one cache, so the same name is another
    shader in another cache, and the pipeline keys have to follow the new numbers."""
    lab = a.lab or root / 'engine' / 'out' / 'bb-shader-lab.exe'
    cache, tour, joined = root / 'user' / 'cache' / catalog_intake.GAME, a.work / 'tour-catalog', a.work / 'catalog'
    base = a.work / 'joined-cache' / catalog_intake.GAME
    for folder in (tour, joined, base.parent):
        shutil.rmtree(folder, ignore_errors=True)
    ok, line = catalog_intake.export(lab, cache, tour)
    print(f'Tour: {line}')
    vendor = catalog_intake.vendor_of(tour)
    if not ok or not vendor:
        print('Nothing to compare: the cache was not exported' if not ok else 'GPU vendor unknown (no .vkcache)')
        return 1
    shutil.copytree(a.package / 'engine' / 'shader-catalog', joined)
    target = catalog_intake.shipped_catalogs(joined).get(vendor)
    if target is None:
        print(f'No shipped catalog for vendor {vendor:04X}: the tour stands alone in {tour}')
        return 0
    base.mkdir(parents=True)
    shutil.copyfile(cache / 'profile.bin', base / 'profile.bin')
    shutil.copyfile(cache.with_suffix('.vkcache'), base.with_suffix('.vkcache'))  # tells the lab the GPU's vendor
    for name, source in (('Shipped', target), ('Tour into shipped', tour)):
        done = subprocess.run([str(lab), '--seed-cache', str(source), str(base), a.game,
                               str(root / 'engine' / 'out' / 'eboot.elf')], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors='replace')
        lines = [l for l in done.stdout.splitlines() if l.startswith(('Shader catalog:', 'Shader cache:'))]
        print('\n'.join(f'{name}: {l}' for l in lines) or f'{name}: exit {done.returncode}', flush=True)
        if done.returncode:
            print(f'{name}: seeding failed, exit {done.returncode}')
            return 1
    gpu = (target / 'gpu.txt').read_bytes()
    shutil.rmtree(target)
    ok, line = catalog_intake.export(lab, base, target)
    print(f'Joined: {line}')
    if not ok:
        return 1
    (target / 'gpu.txt').write_bytes(gpu)
    catalog_intake.write_files_list(target)
    ok, line = catalog_intake.check(lab, target)
    print(f'{target}: {line}')
    return 0 if ok else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--package', type=Path, required=True, help='An unpacked package (read only).')
    p.add_argument('--save', type=Path, required=True, help='A savedata folder with a character (read only).')
    p.add_argument('--work', type=Path, required=True)
    p.add_argument('--game', default=GAME)
    p.add_argument('--tour', default='tour', help='BB_WORLD_WARPER: world_warper_rules.h has the options.')
    p.add_argument('--set', action='append', default=[], metavar='KEY=VALUE', help='A bbport.ini setting (repeatable).')
    p.add_argument('--env', action='append', default=[], metavar='NAME=VALUE')
    p.add_argument('--yield-to', action='append', default=[], metavar='EXE', help='Never run beside this program.')
    p.add_argument('--quiet-seconds', type=int, default=330, help='No word from the tour for so long: hung (a load may take 240).')
    p.add_argument('--place-seconds', type=int, default=900, help='The most time for one place (its cutscenes included).')
    p.add_argument('--max-runs', type=int, default=30)
    p.add_argument('--places-per-run', type=int, default=12,
                   help='A fresh game after so many places (a long run gets slow: its video memory fills up); 0: never.')
    p.add_argument('--max-gb', type=float, default=4, help='The most --work may take.')
    p.add_argument('--min-free-gb', type=float, default=12, help='Stop when the disk has less.')
    p.add_argument('--wait', action='store_true', help='Wait for a program in the way and go on by itself.')
    p.add_argument('--again', action='store_true', help='A new tour into the cache of the last one.')
    p.add_argument('--lab', type=Path, help='Another bb-shader-lab.exe for the comparison (default: the package\'s).')
    p.add_argument('--count-only', action='store_true')
    a = p.parse_args()
    a.work = a.work.resolve()
    root = prepare(a)
    state = root / 'user' / STATE
    if a.count_only:
        return compare(a, root)
    if a.again and state.exists():
        state.replace(state.with_name(f'{state.stem}-{time.strftime("%m%d-%H%M%S")}.txt'))
    stuck_at, same, over = None, 0, finished_places(state)[1]
    number = len(list((a.work / 'logs').glob('run-*.log')))
    started = time.monotonic()
    for _ in range(0 if over else a.max_runs):
        if stop := disk_trouble(a):
            print(f'Stopped: {stop}')
            break
        if blocker := in_the_way(a):
            print(f'{time.strftime("%H:%M")} {"waiting" if a.wait else "stopped"}: {blocker} runs', flush=True)
            if not a.wait:
                break
            while in_the_way(a):
                time.sleep(20)
            time.sleep(30)
        number += 1
        before = finished_places(state)[0]
        t0 = time.monotonic()
        why, place, done = one_run(a, root, number)
        if why.startswith(('made room', 'disk:', RESTART.partition('{')[0])):
            forget_start(state)
        places, finished = finished_places(state)
        over = done or finished
        pipelines, shaders = cache_counts(root / 'user' / 'cache' / catalog_intake.GAME)
        print(f'Run {number}: {why}; {places - before} places in {(time.monotonic() - t0) / 60:.1f} min; '
              f'cache {pipelines} pipelines, {shaders} shaders', flush=True)
        for line in stuck_games():
            print(line, flush=True)
        if over or why.startswith('disk:'):
            break
        if why.startswith('made room'):
            continue
        same = same + 1 if place == stuck_at and places == before else 1
        stuck_at = place
        if same == SAME_PLACE:
            print(f'Stopped: {SAME_PLACE} starts in a row ended at {place}.')
            break
    print(f'Tour {"finished" if over else "NOT finished"} after {(time.monotonic() - started) / 60:.0f} min')
    return compare(a, root)


if __name__ == '__main__':
    sys.exit(main())
