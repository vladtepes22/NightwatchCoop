"""Area check: a hands-off GPU benchmark of the game, and an A/B of engine variants with it.

Nightwatch (--product nw): the engine does the playing (BB_AREA_CHECK, engine/gpu/shim/area_check.h): it continues
the save, travels to each place's lamp, stands the player at the place's view, switches off the enemies around it,
resets the camera, waits out a settle and logs each measured window with QPC times.

bbhost (--product bbhost): bbhost's own probe plugin does the playing (its tools/mapval_plugin.c, built as a Windows
DLL: --probe), driven by the same places, views, settle and window as ours (the place list is read from
engine/gpu/shim/area_check_rules.h); the run presses through the title with bbhost's test requests
(BBHOST_TEST_REQUESTS "menutap confirm") and cuts the windows by the probe's marks.

Both: this script starts the game for each run, captures with PresentMon (frames as presented, GPU busy) and
nvidia-smi (clock, power, temperature), cuts every place's window out of the capture and reports per place: the
median over the runs and the spread (min..max), and each variant's change against the first. A change smaller than
the runs' own spread is marked as noise.

  python -I tools/area_check.py run --root <bench copy> --save <savedata folder> [--places all] [--runs 2]
      [--variant base] [--variant nocrumbs:BB_BREADCRUMBS=0] [--gpu-clock 1500] [--cooldown 90]
  python -I tools/area_check.py run --product bbhost --root <bbhost bench folder> --bbhost <bbhost.exe>
      --probe <mapval.dll> --save <savedata folder> [--config bench.toml] [--options <bbhost-options-*.toml>]
  python -I tools/area_check.py report <session folder> [<session folder>...]   (several: one table, e.g. both engines)

--root    nw: an install copy (engine\\out\\bb-start.exe, bbport.ini, user\\), never the user's own install.
          bbhost: a bench folder with the config (--config, default bench.toml) whose [paths] data is the data folder.
--save    a savedata folder (as user\\savedata: 1\\CUSA00207\\SPRJ0005...) with a character, the same for both
          engines; copied over the game's save before every run (nw: <root>\\user\\savedata; bbhost:
          <data>\\saves\\SPRJ0005), so every run starts from the same save. The game's own save is kept once beside it
          (*.before-area-check).
--variant NAME[:ENV=VALUE;ENV=VALUE]  one per variant; runs alternate A B, then B A (drift cancels out).
--settle S  the wait at a place before its window (15), the same for every counted run.
--quiet 1   end the settle early, once streaming, compiles and the frame time have been quiet for 3 s (--settle at the
          latest). Off by default: one-off slow frames about 10 s after an arrival then fall into the window and lower
          its 1% and 0.1% lows (3 to 17% in the 22 Dec sessions). The uncounted --warmup run always does it, where the
          engine can. A report refuses runs that settled by different rules (--mixed-settle: show them all the same).
--cooldown S  the longest pause between runs (90): it ends once the GPU is as cool as when the first run started.
--gpu-clock MHz  lock the GPU clock for the session (nvidia-smi -lgc, needs an elevated prompt): a laptop's power
          and heat limits otherwise move the numbers between runs. Reset at the end (-rgc).

Results: <out>\\<yyyymmdd-HHMMSS>\\ with one folder per run (presentmon.csv, gpu.csv, game.log), results.json and
report.md. The first run of a session warms the shader cache when the cache is cold: run once without counting it
(--warmup) after a new engine build.
"""
import argparse
import csv
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

GAME = r'C:\Games\CUSA03173'
GAME_PROC = 'bb-probe.exe'
BBHOST_PROC = 'bbhost.exe'
REPO = Path(__file__).resolve().parents[1]
RULES = REPO / 'engine' / 'gpu' / 'shim' / 'area_check_rules.h'
DEFAULT_PRESENTMON = Path(r'C:\project-artifacts\BloodborneSeamless\compare-yt\tools\presentmon\PresentMon-2.6.0-x64.exe')
DEFAULT_OUT = Path(r'C:\project-artifacts\BloodborneSeamless\area-check')
SESSION = 'nightwatch_area_check'

WINDOW = re.compile(r'\[area-check\] window (\S+) pass (\d+) begin_qpc_ms ([\d.]+) end_qpc_ms ([\d.]+) frames (\d+) '
                    r'fps ([\d.]+) p50_ms ([\d.]+) p99_ms ([\d.]+) low1_fps ([\d.]+) low01_fps ([\d.]+) max_ms ([\d.]+) '
                    r'valid (\d) reason (\S+)')
SETTLED = re.compile(r'\[area-check\] settled (\S+) in ([\d.]+) s: (.*)')
SKIP = re.compile(r'\[area-check\] skip (\S+) pass (\d+): (.*)')

# bbhost's probe (tools/mapval_plugin.c at v0.2.35) and host lines.
MAPVAL_MARK = re.compile(r'mapval mark (\S+?):(\w+) ([\d.]+) ([0-9a-f]+) (\S+) (\S+) (\S+) yaw (\S+)'
                         r'(?: hp (-?\d+) loading (\d))?')
MAPVAL_TRAVEL_FAILED = re.compile(r'mapval travel-failed (\S+) ([\d.]+)')
MAPVAL_DONE = 'mapval tour-done'
BBHOST_WORLD = re.compile(r'\] world: the first in-game frame')

QUIET_SECONDS = 3  # --quiet 1 and the warm-up run
STAY_ACROSS, STAY_UP, VIEW_REACH, QUIET = 3.0, 5.0, 3.0, 40.0  # as area_check_rules.h


def load_places(path=RULES):
    """kPlaces from area_check_rules.h: the one place list both engines run."""
    text = path.read_text(encoding='utf-8')
    body = text[text.index('kPlaces[] = {'):text.index('};', text.index('kPlaces[] = {'))]
    num = r'(-?[\d.]+)f?'
    row = re.compile(r'\{"([^"]+)",\s*"([^"]*)",\s*(\d+),\s*(true|false),\s*(true|false),\s*(true|false),\s*'
                     + r',\s*'.join([num] * 4) + r',\s*\{(\d+),\s*(\d+)\}\}', re.S)
    places = []
    for m in row.finditer(body):
        pid, name, rp, dlc, has_view, fog, x, y, z, deg, f1, f2 = m.groups()
        places.append({'id': pid, 'name': name, 'return_point': int(rp), 'dlc': dlc == 'true',
                       'has_view': has_view == 'true', 'fog': fog == 'true',
                       'pos': (float(x), float(y), float(z)), 'deg': float(deg),
                       'flags': [int(f) for f in (f1, f2) if int(f)]})
    if not places:
        raise ValueError(f'{path}: no places read')
    return places


def place_view(p):
    """x, y, z, yaw (radians) as View() in area_check_rules.h (bbhost's Area.view()), or None."""
    if not p['has_view']:
        return None
    t = math.radians(p['deg'])
    x, y, z = p['pos']
    if p['fog']:
        return (x + math.sin(t) * 1.0, y + 0.05, z + math.cos(t) * 1.0, t)
    return (x, y, z, t)


def place_block(p):
    """The map block of a ReturnPointParam row, as bbhost's travel step takes it (m24_01_00_00 -> 18010000)."""
    rp = p['return_point']
    return '%08x' % ((rp // 100000) << 24 | (rp // 10000 % 10) << 16)


def pick_places(spec, places):
    if spec in ('all', '1', 'on'):
        return list(places)
    by_id = {p['id']: p for p in places}
    out = []
    for pid in filter(None, spec.split('+')):
        if pid not in by_id:
            raise ValueError(f'unknown place {pid!r}')
        out.append(by_id[pid])
    return out


def bbhost_tour(places, settle, window, passes=1):
    """bbhost's probe tour (its area_check.py perf pass, without the frame dumps and extra looks): travel, warp to
    the view, quiet 40 m, camera, settle, quiet again, the measured window between two marks."""
    lines = [f'# Nightwatch area check for bbhost: {len(places)} places x {passes}']
    for _ in range(passes):
        for p in places:
            if p['return_point']:  # 0: no travel, the save's own spot
                lines.append(' '.join([f"travel {p['return_point']} {place_block(p)} {p['id']}"] + [str(f) for f in p['flags']]))
            v = place_view(p)
            if v:
                lines.append('warp %s:view %.3f %.3f %.3f %.4f 1.0' % (p['id'], *v))
            lines.append(f'quiet {QUIET:.0f}')
            lines.append('camera')
            lines.append(f"mark {p['id']}:arrived")
            lines.append(f'hold {settle:.1f}')
            lines.append('flips 60')
            lines.append(f'quiet {QUIET:.0f}')
            lines.append(f"mark {p['id']}:measure")
            lines.append(f'hold {window:.1f}')
            lines.append(f"mark {p['id']}:measured")
            lines.append(f"mark {p['id']}:end")
    lines.append('wait 2')
    return '\n'.join(lines) + '\n'


def clean_env():
    env = dict(os.environ)
    for k in list(env):
        if k.startswith(('BB_', 'BBHOST_', 'LANTERN_', 'SHADPS4_')):
            env.pop(k)
    return env


def game_env(root, log, spec, extra):
    """The bench start (tools: the same switches as the 29 Nov bench's user_capture.py): uncapped, V-Sync off,
    windowed (as the bbhost run: the same window and present path for both), the launcher's engine defaults; the
    root's bbport.ini holds the graphics settings."""
    env = clean_env()
    env.update({
        'BB_PREBUILT': '1', 'BB_DATA_DIR': str(root), 'BB_CONFIG': str(root / 'bbport.ini'), 'BB_GAME_DIR': GAME,
        'BB_USER_DIR': str(root / 'user'), 'BB_GPU_USER_DIR': str(root / 'user'),
        'BB_MODS_DIR': str(root / 'mods'), 'BB_MODS_CONFIG': str(root / 'mods.json'), 'BB_MODS_ENABLED': '0',
        'BB_PATCHES_DIR': str(root / 'patches'), 'BB_PATCHES_CONFIG': str(root / 'patches.json'),
        'BB_FPS': 'uncap', 'BB_FPS_LIMIT': '0', 'BB_VBLANK_HZ': '0', 'BB_PRESENT_MODE': 'Immediate',
        'BB_FULLSCREEN': '0', 'BB_DLC': '1', 'BB_BOSS_LOG': '0', 'BB_PARTY_PERF': '0',
        'BB_PRECISE_PACING': '1', 'BB_IMAGE_WRITEBACK_GC': '1', 'BB_OCCLUSION': '0', 'BB_FAST_LOADING': '1',
        'BB_HOT_PAGES': '2', 'BB_GUEST_IN_PLACE': '1', 'BB_NATIVE_CALLS': '1', 'BB_AUDIO_THREAD_PRIORITY': '0',
        'BB_LOG_FILE': str(log), 'BB_AREA_CHECK': spec,
        'BB_BACKGROUND_FPS': '0',  # no 30 FPS limit when the window loses focus
        'BB_REFLEX': 'off',  # bbhost has no Reflex: off, so both engines queue frames the same way
    })
    env.update(extra)
    return env


def game_pids(proc=GAME_PROC):
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {proc}', '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True, errors="replace").stdout
    pids = [int(row[1]) for row in csv.reader(out.splitlines()) if len(row) > 1 and row[0].lower() == proc]
    return [pid for pid in pids if process_alive(pid)]


def process_alive(pid):
    """False for a process that has exited but is still listed (3 Dec: a game whose last thread hung in the
    kernel at exit stayed in tasklist for hours, unkillable, and blocked every later run)."""
    import ctypes
    k32 = ctypes.windll.kernel32
    handle = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return True  # not ours to judge: count it
    code = ctypes.c_ulong()
    ok = k32.GetExitCodeProcess(ctypes.c_void_p(handle), ctypes.byref(code))
    k32.CloseHandle(ctypes.c_void_p(handle))
    return not ok or code.value == 259  # STILL_ACTIVE


def parse_variant(text):
    name, _, envs = text.partition(':')
    env = {}
    for pair in filter(None, envs.split(';')):
        k, _, v = pair.partition('=')
        env[k.strip()] = v.strip()
    return {'name': name, 'env': env}


def replace_dir(target, source, keep):
    """`target` becomes a copy of `source`; the first time, `target` as it was is kept as `keep`."""
    if target.exists() and not keep.exists():
        shutil.copytree(target, keep)
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(source, target)


def restore_save(root, save):
    replace_dir(root / 'user' / 'savedata', save, root / 'user' / 'savedata.before-area-check')


def restore_bbhost_save(data, save):
    """Our savedata's character files into bbhost's <data>\\saves\\SPRJ0005 (the same PS4 save files; its own
    sce_param.bin and icon0.png kept)."""
    target = data / 'saves' / 'SPRJ0005'
    keep = data / 'saves' / 'SPRJ0005.before-area-check'
    if target.exists() and not keep.exists():
        shutil.copytree(target, keep)
    src = save / '1' / 'CUSA00207' / 'SPRJ0005'
    target.mkdir(parents=True, exist_ok=True)
    for f in target.iterdir():
        if f.is_file() and (f.name.startswith(('userdata', 'backup'))):
            f.unlink()
    for f in src.iterdir():
        if f.is_file() and re.fullmatch(r'(userdata|backup)\d{4}', f.name):
            shutil.copy2(f, target / f.name)


def gpu_clock(mhz):
    if mhz:
        r = subprocess.run(['nvidia-smi', '-lgc', f'{mhz},{mhz}'], capture_output=True, text=True)
        ok = r.returncode == 0
        print(f'GPU clock locked at {mhz} MHz' if ok else
              f'GPU clock NOT locked (run this from an elevated prompt): {r.stdout.strip()[:160]}')
        return ok
    subprocess.run(['nvidia-smi', '-rgc'], capture_output=True)
    return True


def gpu_temp():
    r = subprocess.run(['nvidia-smi', '--query-gpu=temperature.gpu', '--format=csv,noheader,nounits'],
                       capture_output=True, text=True, errors="replace")
    try:
        return int(r.stdout.split()[0])
    except (IndexError, ValueError):
        return None


def cool_down(cap, target, temp=gpu_temp, clock=time.monotonic, sleep=time.sleep):
    """Waits until the GPU is at `target` C (two readings running), `cap` seconds at most; returns the seconds. The whole
    cap without a temperature to go by."""
    began, cool = clock(), 0
    while clock() - began < cap:
        now = temp() if target is not None else None
        cool = cool + 1 if now is not None and now <= target else 0
        if cool >= 2:
            break
        sleep(min(2.0, max(0.0, cap - (clock() - began))))
    return clock() - began


def qpc_ms():
    """QueryPerformanceCounter in ms: PresentMon's --qpc_time_ms clock."""
    import ctypes
    c, f = ctypes.c_int64(), ctypes.c_int64()
    ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(f))
    ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(c))
    return c.value * 1000.0 / f.value


class CpuLog:
    """Once a second: the game process's CPU time and the whole machine's busy time, with the QPC ms of the
    sample (cpu.csv). Windows cut from it say how many cores the engine kept busy and how loaded the machine
    was: on a laptop the game's main thread shares the power budget with every other busy core."""

    def __init__(self, path, proc):
        self.proc, self.stop_event = proc, threading.Event()
        self.file = open(path, 'w', encoding='utf-8', newline='\n')
        self.file.write('qpc_ms,process_cpu_ms,machine_busy_ms,machine_total_ms\n')
        self.thread = threading.Thread(target=self.loop, daemon=True)
        self.thread.start()

    def loop(self):
        import ctypes
        from ctypes import wintypes
        k32 = ctypes.windll.kernel32
        k32.OpenProcess.restype = wintypes.HANDLE
        ft = lambda: wintypes.FILETIME()
        val = lambda f: (f.dwHighDateTime << 32 | f.dwLowDateTime) / 1e4  # 100 ns -> ms
        handle = None
        while not self.stop_event.wait(1.0):
            if handle is None:
                pids = game_pids(self.proc)
                if pids:
                    handle = k32.OpenProcess(0x1000, False, pids[0])  # PROCESS_QUERY_LIMITED_INFORMATION
                if not handle:
                    handle = None
                    continue
            c, e, kern, user = ft(), ft(), ft(), ft()
            if not k32.GetProcessTimes(handle, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kern), ctypes.byref(user)):
                k32.CloseHandle(handle)
                handle = None
                continue
            idle, skern, suser = ft(), ft(), ft()
            k32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(skern), ctypes.byref(suser))
            total = val(skern) + val(suser)  # system kernel time includes idle
            self.file.write(f'{qpc_ms():.1f},{val(kern) + val(user):.1f},{total - val(idle):.1f},{total:.1f}\n')
            self.file.flush()
        if handle:
            k32.CloseHandle(handle)

    def stop(self):
        self.stop_event.set()
        self.thread.join(5)
        self.file.close()


def cpu_window(run_dir, b, e):
    """(engine cores, machine busy %) between QPC ms b and e from cpu.csv, or None."""
    f = run_dir / 'cpu.csv'
    if not f.exists():
        return None
    rows = []
    for row in list(csv.reader(f.read_text(encoding='utf-8').splitlines()))[1:]:
        try:
            rows.append(tuple(float(x) for x in row))
        except ValueError:
            continue
    sel = [r for r in rows if b <= r[0] <= e]
    if len(sel) < 3 or sel[-1][0] <= sel[0][0] or sel[-1][3] <= sel[0][3]:
        return None
    first, last = sel[0], sel[-1]
    return (round((last[1] - first[1]) / (last[0] - first[0]), 2),
            round(100.0 * (last[2] - first[2]) / (last[3] - first[3]), 1))


def start_capture(a, run_dir, proc):
    subprocess.run([str(a.presentmon), '--session_name', SESSION, '--terminate_existing_session'], capture_output=True)
    pm = subprocess.Popen([str(a.presentmon), '--process_name', proc, '--qpc_time_ms', '--no_console_stats',
                           '--session_name', SESSION, '--stop_existing_session',
                           '--output_file', str(run_dir / 'presentmon.csv')],
                          stdout=open(run_dir / 'presentmon.log', 'w'), stderr=subprocess.STDOUT)
    smi = subprocess.Popen(['nvidia-smi', '--query-gpu=timestamp,clocks.gr,utilization.gpu,power.draw,temperature.gpu,'
                            'memory.used', '--format=csv,nounits', '-lms', '1000'],
                           stdout=open(run_dir / 'gpu.csv', 'w'), stderr=subprocess.DEVNULL)
    # The two clocks at the same moment: bbhost's probe marks in wall-clock seconds, PresentMon in QPC ms.
    (run_dir / 'clock.json').write_text(json.dumps({'epoch_s': time.time(), 'qpc_ms': qpc_ms()}),
                                        encoding='utf-8', newline='\n')
    return pm, (smi, CpuLog(run_dir / 'cpu.csv', proc))


def check_capture(pm):
    """PresentMon ends at once when it cannot trace: the game's start (10 s and more before its first window) runs on
    meanwhile, and this stops the run."""
    if pm.poll() is not None:
        sys.exit('PresentMon could not start a trace: run from an elevated prompt, or join "Performance Log Users".')


def stop_capture(a, pm, loggers):
    smi, cpu = loggers
    cpu.stop()
    subprocess.run([str(a.presentmon), '--session_name', SESSION, '--terminate_existing_session'], capture_output=True)
    try:
        pm.wait(15)
    except subprocess.TimeoutExpired:
        pm.terminate()
    smi.terminate()


def end_game(game, proc):
    for pid in game_pids(proc):
        subprocess.run(['taskkill', '/PID', str(pid), '/T', '/F'], capture_output=True)
    if game.poll() is None:
        subprocess.run(['taskkill', '/PID', str(game.pid), '/T', '/F'], capture_output=True)


def one_run(a, run_dir, variant, spec):
    run_dir.mkdir(parents=True)
    restore_save(a.root, a.save)
    (run_dir / 'variant.json').write_text(json.dumps({**variant, 'proc': GAME_PROC}), encoding='utf-8', newline='\n')
    pm, smi = start_capture(a, run_dir, GAME_PROC)
    env = game_env(a.root, run_dir / 'game.log', spec, variant['env'])
    game = subprocess.Popen([str(a.root / 'engine' / 'out' / 'bb-start.exe'), '--game-dir', GAME],
                            cwd=str(a.root / 'engine'), env=env, stdout=open(run_dir / 'start.log', 'w'),
                            stderr=subprocess.STDOUT)
    t0 = time.monotonic()
    try:
        # bb-start waits for its bb-probe and passes its exit code on: both gone is the end.
        while game.poll() is None or game_pids():
            check_capture(pm)
            if time.monotonic() - t0 > a.timeout:
                print(f'  timeout after {a.timeout:.0f} s: ending the game')
                break
            time.sleep(0.25)
    finally:
        end_game(game, GAME_PROC)
        stop_capture(a, pm, smi)
    return analyze_run(run_dir)


def bbhost_config(a, run_dir):
    """The bench config with this run's additions: the probe's plugin folder is the data folder's; the DLC on for
    its places; bbhost's sample and visitor plugins off (as its own area check runs)."""
    text = a.config.read_text(encoding='utf-8')
    m = re.search(r'^data\s*=\s*"([^"]+)"', text, re.M)
    if not m:
        sys.exit(f'{a.config}: no data = "..." under [paths]')
    data = Path(m.group(1))
    extra = ['', '# tools/area_check.py: this run only.', '[plugins]', 'hello = false', 'join_modded_worlds = false',
             '', '[patches]', 'old-hunters = true', '']
    if re.search(r'^\[(plugins|patches)\]', text, re.M):
        sys.exit(f'{a.config}: has its own [plugins] or [patches]: remove them for the bench (the run adds its own)')
    cfg = run_dir / 'cfg'
    cfg.mkdir()
    (cfg / 'bbhost.toml').write_text(text.rstrip('\n') + '\n' + '\n'.join(extra), encoding='utf-8', newline='\n')
    return data, cfg / 'bbhost.toml'


def one_run_bbhost(a, run_dir, variant, places):
    run_dir.mkdir(parents=True)
    data, config = bbhost_config(a, run_dir)
    restore_bbhost_save(data, a.save)
    (data / 'plugins').mkdir(exist_ok=True)
    shutil.copy2(a.probe, data / 'plugins' / 'mapval.dll')
    requests = run_dir / 'requests'
    requests.mkdir()
    (run_dir / 'build').mkdir()   # bbhost writes some switches' output relative to its working folder
    (run_dir / 'tour.txt').write_text(bbhost_tour(places, a.settle, a.window, a.passes), encoding='utf-8',
                                      newline='\n')
    (run_dir / 'variant.json').write_text(json.dumps({**variant, 'proc': BBHOST_PROC}), encoding='utf-8',
                                          newline='\n')
    env = clean_env()
    env.update({
        'BBHOST_NP_SIGNED_OUT': '1', 'BBHOST_SETUP_WINDOW': '0', 'BBHOST_SKIP_INTRO': '1', 'BBHOST_FRAME_STATS': '1',
        'BBHOST_TEST_WARP': '1', 'BBHOST_TEST_REQUESTS': str(requests),
        'BBHOST_MAPVAL_TOUR': str(run_dir / 'tour.txt'), 'BBHOST_MAPVAL_START': '5',
        'BBHOST_MAPVAL_DUMPS': str(run_dir / 'frames'),
    })
    # Its options as the bench's, windowed (as the Nightwatch run), in a copy: the game rewrites its options file.
    opts = a.options.read_text(encoding='utf-8') if a.options else '[options]\nversion = "7"\n'
    opts = re.sub(r'^window_mode\s*=.*$', 'window_mode = "Windowed"', opts, flags=re.M)
    if 'window_mode' not in opts:
        opts = opts.replace('[options]\n', '[options]\nwindow_mode = "Windowed"\n', 1)
    (run_dir / 'cfg' / 'bbhost-options.toml').write_text(opts, encoding='utf-8', newline='\n')
    env['BBHOST_OPTIONS_PATH'] = str(run_dir / 'cfg' / 'bbhost-options.toml')
    env.update(variant['env'])
    pm, smi = start_capture(a, run_dir, BBHOST_PROC)
    log_path = run_dir / 'game.log'
    game = subprocess.Popen([str(a.bbhost), '--config', str(config)], cwd=str(run_dir), env=env,
                            stdout=open(log_path, 'wb'), stderr=subprocess.STDOUT)
    t0 = time.monotonic()
    next_tap, taps, world, done_at = t0 + 5.0, 0, False, None
    try:
        while game.poll() is None:
            time.sleep(0.5)
            check_capture(pm)
            now = time.monotonic()
            if now - t0 > a.timeout:
                print(f'  timeout after {a.timeout:.0f} s: ending the game')
                break
            text = log_path.read_text(encoding='utf-8', errors='replace')
            if not world and BBHOST_WORLD.search(text):
                world = True
                print('  world reached')
            if not world and now >= next_tap:
                taps += 1
                # bbhost's own area check's title press: a request file the host reads (menutap confirm, held 1.5 s)
                tmp = requests / f'title-{taps:03d}.tmp'
                tmp.write_text('menutap confirm 1500\n', encoding='utf-8', newline='\n')
                os.replace(tmp, requests / f'title-{taps:03d}.req')
                next_tap = now + 2.0
            if not world and now - t0 > 300:
                print('  the world was not reached in 300 s')
                break
            if done_at is None and MAPVAL_DONE in text:
                done_at = now
            if done_at is not None and now - done_at > 3:
                break
    finally:
        end_game(game, BBHOST_PROC)
        stop_capture(a, pm, smi)
    return analyze_run(run_dir)


def pct(sorted_vals, q):
    return sorted_vals[min(len(sorted_vals) - 1, int(q * (len(sorted_vals) - 1) + 0.5))]


def low_fps(sorted_ms, frac):
    n = max(1, int(len(sorted_ms) * frac))
    return 1000.0 / (sum(sorted_ms[-n:]) / n)


def bbhost_windows(log, run_dir, places):
    """The windows of a bbhost run: its probe's measure / measured marks (wall-clock s) in QPC ms, each checked as
    ours are: at the view at the start (3 m), no loading at either mark, and stayed (3 m across, 5 m up)."""
    clock = json.loads((run_dir / 'clock.json').read_text(encoding='utf-8')) if (run_dir / 'clock.json').exists() \
        else {'epoch_s': 0.0, 'qpc_ms': 0.0}
    to_qpc = lambda t: (float(t) - clock['epoch_s']) * 1000.0 + clock['qpc_ms']  # noqa: E731
    by_id = {p['id']: p for p in places}
    starts, wins, passes = {}, [], {}
    for m in MAPVAL_MARK.finditer(log):
        place, kind, t, _, x, y, z, _, _, loading = m.groups()
        pos = (float(x), float(y), float(z))
        if kind == 'measure':
            starts[place] = (to_qpc(t), pos, loading == '1')
        elif kind == 'measured' and place in starts:
            b, p0, load0 = starts.pop(place)
            reason = None
            p = by_id.get(place)
            v = place_view(p) if p else None
            if v and math.dist(p0, v[:3]) > VIEW_REACH:
                reason = 'not-at-view'
            elif load0 or loading == '1':
                reason = 'loading'
            elif math.hypot(pos[0] - p0[0], pos[2] - p0[2]) > STAY_ACROSS or abs(pos[1] - p0[1]) > STAY_UP:
                reason = 'moved'
            passes[place] = passes.get(place, 0) + 1
            wins.append((place, passes[place], b, to_qpc(t), reason is None, reason or '-', None))
    skips = [[m.group(1), '1', 'the travel failed'] for m in MAPVAL_TRAVEL_FAILED.finditer(log)]
    return wins, skips, MAPVAL_DONE in log


def quiet_supported(root):
    """Whether this root's engine knows the area check's quiet= item (an older one refuses to start with it)."""
    return b'[area-check] ' in (data := (root / 'engine' / 'out' / 'bb-probe.exe').read_bytes()) and b'settled %s in' in data


def area_spec(a, places, quiet, supported):
    """BB_AREA_CHECK for a run. quiet= is always named to an engine that knows it: its default changed once."""
    spec = f"{'+'.join(p['id'] for p in places)},settle={a.settle:g},window={a.window:g},passes={a.passes}"
    return spec + (f',quiet={QUIET_SECONDS if quiet else 0}' if supported else '')


def settle_rule(result):
    """'quiet' or 'fixed': how a run's settles ended (only the quiet rule logs them)."""
    return 'quiet' if result.get('settles') else 'fixed'


def analyze_run(run_dir):
    """Each window of the game log, with PresentMon's frames in it (CPUStartQPCTimeInMs inside the window)."""
    log = (run_dir / 'game.log').read_text(encoding='utf-8', errors='replace') if (run_dir / 'game.log').exists() else ''
    meta = json.loads((run_dir / 'variant.json').read_text(encoding='utf-8')) if (run_dir / 'variant.json').exists() \
        else {}
    proc = meta.get('proc', GAME_PROC)
    if proc == BBHOST_PROC:
        wins, skips, finished = bbhost_windows(log, run_dir, load_places())
        settles = []
    else:
        wins = []
        for (place, npass, b, e, frames, fps, p50, p99, l1, l01, mx, valid, reason) in (m.groups() for m in
                                                                                         WINDOW.finditer(log)):
            wins.append((place, int(npass), float(b), float(e), valid == '1', reason,
                         {'frames': int(frames), 'fps': float(fps), 'p50_ms': float(p50), 'p99_ms': float(p99),
                          'low1_fps': float(l1), 'low01_fps': float(l01), 'max_ms': float(mx)}))
        skips = [list(m.groups()) for m in SKIP.finditer(log)]
        finished = '[area-check] finished' in log
        settles = [[place, float(seconds), why] for place, seconds, why in SETTLED.findall(log)]
    rows = []
    pm_path = run_dir / 'presentmon.csv'
    if pm_path.exists():
        with open(pm_path, encoding='utf-8-sig', newline='') as f:
            for r in csv.DictReader(f):
                if r.get('Application', '').lower() != proc:
                    continue
                try:
                    rows.append((float(r['CPUStartQPCTimeInMs']), float(r['MsBetweenPresents']),
                                 float(r['MsGPUBusy'] or 0)))
                except (KeyError, ValueError):
                    continue
    rows.sort()
    out = {'finished': finished, 'windows': [], 'skips': skips, 'settles': settles}
    for place, npass, b, e, valid, reason, engine in wins:
        sel = [r for r in rows if b <= r[0] < e]
        w = {'place': place, 'pass': npass, 'valid': valid, 'reason': reason, 'engine': engine}
        if len(sel) > 20:
            ms = sorted(r[1] for r in sel)
            busy = [r[2] for r in sel]
            span = sum(r[1] for r in sel)
            w['presented'] = {'frames': len(sel), 'fps': round(1000.0 * len(sel) / span, 2),
                              'p50_ms': round(pct(ms, 0.5), 3), 'p99_ms': round(pct(ms, 0.99), 3),
                              'low1_fps': round(low_fps(ms, 0.01), 2), 'low01_fps': round(low_fps(ms, 0.001), 2),
                              'gpu_busy_ms': round(statistics.fmean(busy), 3),
                              'gpu_busy_pct': round(100.0 * sum(busy) / span, 1)}
        elif engine is None:
            w['valid'], w['reason'] = False, 'no-frames-captured'
        cpu = cpu_window(run_dir, b, e)
        if cpu:
            w['cpu'] = {'cores': cpu[0], 'machine_pct': cpu[1]}
        out['windows'].append(w)
    (run_dir / 'run.json').write_text(json.dumps(out, indent=1), encoding='utf-8', newline='\n')
    return out


def stats(w):
    """The window's numbers to compare: as presented (PresentMon), else the engine's own."""
    return w.get('presented') or w['engine']


def video_memory(run_dir):
    """(median, peak) MiB of nvidia-smi's memory.used over the run's busy samples (utilization over 50%),
    or None without gpu.csv."""
    f = run_dir / 'gpu.csv'
    if not f.exists():
        return None
    used = []
    for row in list(csv.reader(f.read_text(encoding='utf-8', errors='replace').splitlines()))[1:]:
        try:
            if len(row) > 5 and int(row[2]) > 50:
                used.append(int(row[5]))
        except ValueError:
            continue
    return (statistics.median(used), max(used)) if used else None


def report(sessions, mixed_settle=False):
    """One table over the runs of one or more sessions (e.g. a Nightwatch and a bbhost session). Refuses runs that settled
    by different rules, unless `mixed_settle`."""
    sessions = [sessions] if isinstance(sessions, Path) else list(sessions)
    runs = []
    dirs = {}
    for session_dir in sessions:
        for d in sorted(p for p in session_dir.iterdir() if p.is_dir()):
            if not (d / 'variant.json').exists() or d.name.startswith('warmup'):
                continue
            variant = json.loads((d / 'variant.json').read_text(encoding='utf-8'))['name']
            res = json.loads((d / 'run.json').read_text(encoding='utf-8')) if (d / 'run.json').exists() \
                else analyze_run(d)
            name = d.name if len(sessions) == 1 else f'{session_dir.name}/{d.name}'
            runs.append((variant, name, res))
            dirs[name] = d
    rules = {}
    for _, name, r in runs:
        if r['windows']:
            rules.setdefault(settle_rule(r), []).append(name)
    if len(rules) > 1 and not mixed_settle:
        sys.exit('No report: these runs settled by different rules, which shifts the 1% and 0.1% lows (quiet: '
                 f'{", ".join(rules["quiet"])}; fixed: {", ".join(rules["fixed"])}). Run one side again with the other '
                 'side\'s --quiet, or give --mixed-settle to see the table all the same.')
    out_dir = sessions[0]
    variants = list(dict.fromkeys(v for v, _, _ in runs))
    places = list(dict.fromkeys(w['place'] for _, _, r in runs for w in r['windows']))
    table = {}
    for v in variants:
        for p in places:
            ws = [w for vv, _, r in runs if vv == v for w in r['windows'] if w['place'] == p and w['valid']]
            table[(v, p)] = {'fps': [stats(w)['fps'] for w in ws],
                             'gpu_busy_ms': [w['presented']['gpu_busy_ms'] for w in ws if 'presented' in w],
                             'low1': [stats(w)['low1_fps'] for w in ws],
                             'cores': [w['cpu']['cores'] for w in ws if 'cpu' in w],
                             'machine_pct': [w['cpu']['machine_pct'] for w in ws if 'cpu' in w]}
    title = ' + '.join(s.name for s in sessions)
    lines = [f'# Area check {title}', '',
             f'Runs: ' + ', '.join(f'{v} {sum(1 for vv, _, _ in runs if vv == v)}' for v in variants) +
             '. Numbers: presented FPS (PresentMon) in each place\'s window, median over the runs, '
             '[min..max]; GPU busy = ms of GPU work per frame. A change inside the base\'s own spread is noise.', '']
    head = '| Place | ' + ' | '.join(f'{v} FPS | {v} GPU ms' for v in variants)
    if len(variants) > 1:
        head += ' | ' + ' | '.join(f'{v} vs {variants[0]}' for v in variants[1:])
    lines += [head + ' |', '|' + '---|' * (1 + 2 * len(variants) + max(0, len(variants) - 1))]
    geo = {v: [] for v in variants}
    for p in places:
        cells = [p]
        med = {}
        for v in variants:
            t = table[(v, p)]
            if t['fps']:
                med[v] = statistics.median(t['fps'])
                cells.append(f"{med[v]:.1f} [{min(t['fps']):.1f}..{max(t['fps']):.1f}]")
            else:
                cells.append('no valid window')
            cells.append(f"{statistics.median(t['gpu_busy_ms']):.2f}" if t['gpu_busy_ms'] else '-')
        if all(v in med for v in variants):
            for v in variants:
                geo[v].append(med[v])
        for v in variants[1:]:
            if v in med and variants[0] in med:
                base = table[(variants[0], p)]['fps']
                spread = (max(base) - min(base)) / med[variants[0]] * 100 if len(base) > 1 else float('nan')
                d = (med[v] / med[variants[0]] - 1) * 100
                noise = len(base) > 1 and abs(d) <= spread
                cells.append(f"{d:+.1f}%{' (noise)' if noise else ''}")
            else:
                cells.append('-')
        lines.append('| ' + ' | '.join(cells) + ' |')
    if geo[variants[0]]:
        g = {v: statistics.geometric_mean(geo[v]) for v in variants}
        lines += ['', f'Geometric mean over the {len(geo[variants[0]])} places every variant measured: ' +
                  ', '.join(f'{v} {g[v]:.1f} FPS' for v in variants) +
                  ('; ' + ', '.join(f'{v} {((g[v] / g[variants[0]]) - 1) * 100:+.1f}%' for v in variants[1:])
                   if len(variants) > 1 else '')]
    mem = {v: [m for vv, name, _ in runs if vv == v for m in [video_memory(dirs[name])] if m] for v in variants}
    if any(mem.values()):
        lines += ['', 'Video memory in use (nvidia-smi memory.used while the GPU is busy, the whole card), median '
                  'over the runs of each run\'s median and peak: ' +
                  ', '.join(f"{v} {statistics.median(m[0] for m in mem[v]) / 1024:.2f} GB "
                            f"(peak {statistics.median(m[1] for m in mem[v]) / 1024:.2f})"
                            for v in variants if mem[v])]
    if any(table[(v, p)]['cores'] for v in variants for p in places):
        lines += ['', 'CPU in the windows (cpu.csv): cores the game process kept busy / whole machine busy, '
                  'median over the runs', '', '| Place | ' + ' | '.join(variants) + ' |',
                  '|' + '---|' * (1 + len(variants))]
        for p in places:
            cells = [p]
            for v in variants:
                t = table[(v, p)]
                cells.append(f"{statistics.median(t['cores']):.2f} / {statistics.median(t['machine_pct']):.0f}%"
                             if t['cores'] else '-')
            lines.append('| ' + ' | '.join(cells) + ' |')
    timed = [x for _, _, r in runs for x in r.get('settles', [])]
    if timed:
        capped = sorted({f'{p} ({why})' for p, _, why in timed if why.startswith('cap')})
        lines += ['', f'Settle before a window: {statistics.median(s for _, s, _ in timed):.1f} s median, '
                  f'{max(s for _, s, _ in timed):.1f} s longest' +
                  (f'; the whole settle at {", ".join(capped)}' if capped else '') + '.']
    if len(rules) > 1:
        lines += ['', f'NOT the same settle on both sides (--mixed-settle): {", ".join(rules["fixed"])} waited the whole '
                  'settle, the others ended it early. Do not compare the lows.']
    bad = [(name, w['place'], w['reason']) for _, name, r in runs for w in r['windows'] if not w['valid']]
    skips = [(name, s[0], s[2]) for _, name, r in runs for s in r['skips']]
    unfinished = [name for _, name, r in runs if not r['finished']]
    if bad or skips or unfinished:
        lines += ['', '## Left out']
        lines += [f'- {n}: {p} window not counted ({why})' for n, p, why in bad]
        lines += [f'- {n}: {p} skipped ({why})' for n, p, why in skips]
        lines += [f'- {n}: the run did not finish (crash or timeout)' for n in unfinished]
    text = '\n'.join(lines) + '\n'
    (out_dir / 'report.md').write_text(text, encoding='utf-8', newline='\n')
    summary = {f'{v}|{p}': t for (v, p), t in table.items()}
    (out_dir / 'results.json').write_text(json.dumps(summary, indent=1), encoding='utf-8', newline='\n')
    print(text)


def run(a):
    a.root = a.root.resolve()
    a.save = a.save.resolve()
    if not (a.save / '1' / 'CUSA00207' / 'SPRJ0005').is_dir():
        sys.exit(f'{a.save}: not a savedata folder (expected 1\\CUSA00207\\SPRJ0005)')
    if a.root == Path(r'C:\Games\NightwatchCoop').resolve():
        sys.exit('Never run the area check in the user\'s own install: use a bench copy.')
    places = pick_places(a.places, load_places())
    if a.product == 'bbhost':
        a.config = (a.root / a.config) if not Path(a.config).is_absolute() else Path(a.config)
        if not a.bbhost or not a.bbhost.exists():
            sys.exit('--bbhost: the bbhost.exe to run')
        if not a.probe or not a.probe.exists():
            sys.exit('--probe: bbhost\'s mapval probe built as a Windows DLL')
        if not a.config.exists():
            sys.exit(f'{a.config}: no such config')
        proc = BBHOST_PROC
    else:
        if not (a.root / 'engine' / 'out' / 'bb-start.exe').exists():
            sys.exit(f'{a.root}: no engine\\out\\bb-start.exe')
        proc = GAME_PROC
    if game_pids(proc):
        sys.exit('A game is already running: close it first.')
    variants = [parse_variant(v) for v in (a.variant or ['bbhost' if a.product == 'bbhost' else 'base'])]
    supported = a.product == 'nw' and quiet_supported(a.root)
    if a.quiet and not supported:
        sys.exit('--quiet 1: this engine always waits the whole settle.')
    spec = area_spec(a, places, a.quiet, supported)
    session = a.out / (a.session or time.strftime('%Y%m%d-%H%M%S'))
    session.mkdir(parents=True)
    (session / 'session.json').write_text(json.dumps({'product': a.product, 'root': str(a.root), 'save': str(a.save),
                                                      'spec': spec, 'variants': variants, 'runs': a.runs,
                                                      'gpu_clock': a.gpu_clock}, indent=1),
                                          encoding='utf-8', newline='\n')
    print(f'Area check ({a.product}): {len(places)} places, settle {a.settle:g} s, window {a.window:g} s; '
          f'variants {", ".join(v["name"] for v in variants)}; {a.runs} run(s) each -> {session}')
    locked = gpu_clock(a.gpu_clock) if a.gpu_clock else False
    try:
        order = []
        if a.warmup:
            order.append(('warmup', variants[0]))
        for r in range(a.runs):
            seq = variants if r % 2 == 0 else variants[::-1]
            order += [(f'{len(order) + 1:02d}-{v["name"]}', v) for v in seq]
        first_temp = gpu_temp()
        for i, (name, v) in enumerate(order):
            if i > 0 and a.cooldown > 0:
                waited = cool_down(a.cooldown, first_temp)
                print(f'  cooled {waited:.0f} s, GPU {gpu_temp()} C (the first run started at {first_temp} C)')
            print(f'[{i + 1}/{len(order)}] {name} ({v["env"] or "no extra switches"})')
            if a.product == 'bbhost':
                res = one_run_bbhost(a, session / name, v, places)
            else:
                res = one_run(a, session / name, v, area_spec(a, places, True, supported) if name == 'warmup' else spec)
            ok = sum(1 for w in res['windows'] if w['valid'])
            print(f'  {ok} of {len(res["windows"])} windows counted, {len(res["skips"])} skipped, '
                  f'{"finished" if res["finished"] else "NOT finished"}')
    finally:
        if locked:
            gpu_clock(0)
    report(session, a.mixed_settle)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('--product', choices=['nw', 'bbhost'], default='nw')
    r.add_argument('--root', type=Path, required=True)
    r.add_argument('--save', type=Path, required=True)
    r.add_argument('--places', default='all', help='all, or place ids joined with + (area_check_rules.h)')
    r.add_argument('--settle', type=float, default=15.0, help='the wait before a window (s)')
    r.add_argument('--quiet', type=int, choices=[0, 1], default=0,
                   help='1: end a settle early once the place is quiet (shifts the lows; the warm-up run always does)')
    r.add_argument('--mixed-settle', action='store_true', help='report runs that settled by different rules too')
    r.add_argument('--window', type=float, default=20.0)
    r.add_argument('--passes', type=int, default=1, help='the place list this many times in one run')
    r.add_argument('--runs', type=int, default=2, help='runs per variant')
    r.add_argument('--variant', action='append', help='NAME[:ENV=VALUE;ENV=VALUE]; the first is the base')
    r.add_argument('--warmup', action='store_true', help='one uncounted run first (a cold shader cache)')
    r.add_argument('--cooldown', type=float, default=90.0, help='the longest pause between runs (s)')
    r.add_argument('--gpu-clock', type=int, default=0, help='lock the GPU clock (MHz) for the session')
    r.add_argument('--timeout', type=float, default=1800.0, help='seconds before a run is ended')
    r.add_argument('--presentmon', type=Path, default=DEFAULT_PRESENTMON)
    r.add_argument('--out', type=Path, default=DEFAULT_OUT)
    r.add_argument('--session', help='the session folder name (default: the date and time)')
    r.add_argument('--bbhost', type=Path, help='bbhost: its bbhost.exe')
    r.add_argument('--probe', type=Path, help='bbhost: its mapval probe built as a Windows DLL')
    r.add_argument('--config', default='bench.toml', help='bbhost: the bench config (relative to --root)')
    r.add_argument('--options', type=Path, help='bbhost: its options file (BBHOST_OPTIONS_PATH)')
    p = sub.add_parser('report')
    p.add_argument('sessions', type=Path, nargs='+')
    p.add_argument('--mixed-settle', action='store_true', help='report runs that settled by different rules too')
    a = ap.parse_args()
    if a.cmd == 'run':
        run(a)
    else:
        report(a.sessions, a.mixed_settle)


if __name__ == '__main__':
    main()
