"""Area check: a hands-off GPU benchmark of the game, and an A/B of engine variants with it.

The engine does the playing (BB_AREA_CHECK, engine/gpu/shim/area_check.h): it continues the save, travels to each
place's lamp, stands the player at the place's view, switches off the enemies around it, resets the camera, waits out a
settle and logs each measured window with QPC times. This script starts the game for each run, captures with
PresentMon (frames as presented, GPU busy) and nvidia-smi (clock, power, temperature), cuts every place's window out
of the capture and reports per place: the median over the runs and the spread (min..max), and each variant's change
against the first. A change smaller than the runs' own spread is marked as noise.

  python -I tools/area_check.py run --root <bench copy> --save <savedata folder> [--places all] [--runs 2]
      [--variant base] [--variant nocrumbs:BB_BREADCRUMBS=0] [--gpu-clock 1500] [--cooldown 90]
  python -I tools/area_check.py report <run folder>

--root    an install copy (engine\\out\\bb-start.exe, bbport.ini, user\\): never the user's own install.
--save    a savedata folder (as user\\savedata: 1\\CUSA00207\\SPRJ0005...) with a character; copied over
          <root>\\user\\savedata before every run, so every run starts from the same save (the check sets event flags
          and moves the last lamp). The root's own savedata is kept once in <root>\\user\\savedata.before-area-check.
--variant NAME[:ENV=VALUE;ENV=VALUE]  one per variant; runs alternate A B, then B A (drift cancels out).
--gpu-clock MHz  lock the GPU clock for the session (nvidia-smi -lgc, needs an elevated prompt): a laptop's power
          and heat limits otherwise move the numbers between runs. Reset at the end (-rgc).

Results: <out>\\<yyyymmdd-HHMMSS>\\ with one folder per run (presentmon.csv, gpu.csv, game.log), results.json and
report.md. The first run of a session warms the shader cache when the cache is cold: run once without counting it
(--warmup) after a new engine build.
"""
import argparse
import csv
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

GAME = r'C:\Games\CUSA03173'
GAME_PROC = 'bb-probe.exe'
DEFAULT_PRESENTMON = Path(r'C:\project-artifacts\BloodborneSeamless\compare-yt\tools\presentmon\PresentMon-2.6.0-x64.exe')
DEFAULT_OUT = Path(r'C:\project-artifacts\BloodborneSeamless\area-check')
SESSION = 'nightwatch_area_check'

WINDOW = re.compile(r'\[area-check\] window (\S+) pass (\d+) begin_qpc_ms ([\d.]+) end_qpc_ms ([\d.]+) frames (\d+) '
                    r'fps ([\d.]+) p50_ms ([\d.]+) p99_ms ([\d.]+) low1_fps ([\d.]+) low01_fps ([\d.]+) max_ms ([\d.]+) '
                    r'valid (\d) reason (\S+)')
SKIP = re.compile(r'\[area-check\] skip (\S+) pass (\d+): (.*)')


def clean_env():
    env = dict(os.environ)
    for k in list(env):
        if k.startswith(('BB_', 'LANTERN_', 'SHADPS4_')):
            env.pop(k)
    return env


def game_env(root, log, spec, extra):
    """The bench start (tools: the same switches as the 29 Nov bench's user_capture.py): uncapped, V-Sync off,
    fullscreen, the launcher's engine defaults; the root's bbport.ini holds the graphics settings."""
    env = clean_env()
    env.update({
        'BB_PREBUILT': '1', 'BB_DATA_DIR': str(root), 'BB_CONFIG': str(root / 'bbport.ini'), 'BB_GAME_DIR': GAME,
        'BB_USER_DIR': str(root / 'user'), 'BB_GPU_USER_DIR': str(root / 'user'),
        'BB_MODS_DIR': str(root / 'mods'), 'BB_MODS_CONFIG': str(root / 'mods.json'), 'BB_MODS_ENABLED': '0',
        'BB_PATCHES_DIR': str(root / 'patches'), 'BB_PATCHES_CONFIG': str(root / 'patches.json'),
        'BB_FPS': 'uncap', 'BB_FPS_LIMIT': '0', 'BB_VBLANK_HZ': '0', 'BB_PRESENT_MODE': 'Immediate',
        'BB_FULLSCREEN': '1', 'BB_DLC': '1', 'BB_BOSS_LOG': '0', 'BB_PARTY_PERF': '0',
        'BB_PRECISE_PACING': '1', 'BB_IMAGE_WRITEBACK_GC': '1', 'BB_OCCLUSION': '0', 'BB_FAST_LOADING': '1',
        'BB_HOT_PAGES': '2', 'BB_GUEST_IN_PLACE': '1', 'BB_NATIVE_CALLS': '1', 'BB_AUDIO_THREAD_PRIORITY': '0',
        'BB_LOG_FILE': str(log), 'BB_AREA_CHECK': spec,
    })
    env.update(extra)
    return env


def game_pids():
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {GAME_PROC}', '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True).stdout
    return [int(row[1]) for row in csv.reader(out.splitlines()) if len(row) > 1 and row[0].lower() == GAME_PROC]


def parse_variant(text):
    name, _, envs = text.partition(':')
    env = {}
    for pair in filter(None, envs.split(';')):
        k, _, v = pair.partition('=')
        env[k.strip()] = v.strip()
    return {'name': name, 'env': env}


def restore_save(root, save):
    target = root / 'user' / 'savedata'
    keep = root / 'user' / 'savedata.before-area-check'
    if target.exists() and not keep.exists():
        shutil.copytree(target, keep)
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(save, target)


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
                       capture_output=True, text=True)
    try:
        return int(r.stdout.split()[0])
    except (IndexError, ValueError):
        return None


def one_run(a, run_dir, variant, spec):
    run_dir.mkdir(parents=True)
    restore_save(a.root, a.save)
    subprocess.run([str(a.presentmon), '--session_name', SESSION, '--terminate_existing_session'], capture_output=True)
    pm = subprocess.Popen([str(a.presentmon), '--process_name', GAME_PROC, '--qpc_time_ms', '--no_console_stats',
                           '--session_name', SESSION, '--stop_existing_session',
                           '--output_file', str(run_dir / 'presentmon.csv')],
                          stdout=open(run_dir / 'presentmon.log', 'w'), stderr=subprocess.STDOUT)
    smi = subprocess.Popen(['nvidia-smi', '--query-gpu=timestamp,clocks.gr,utilization.gpu,power.draw,temperature.gpu,'
                            'memory.used', '--format=csv,nounits', '-lms', '1000'],
                           stdout=open(run_dir / 'gpu.csv', 'w'), stderr=subprocess.DEVNULL)
    time.sleep(2.0)
    if pm.poll() is not None:
        smi.terminate()
        sys.exit('PresentMon could not start a trace: run from an elevated prompt, or join "Performance Log Users".')
    env = game_env(a.root, run_dir / 'game.log', spec, variant['env'])
    (run_dir / 'variant.json').write_text(json.dumps(variant), encoding='utf-8', newline='\n')
    game = subprocess.Popen([str(a.root / 'engine' / 'out' / 'bb-start.exe'), '--game-dir', GAME],
                            cwd=str(a.root / 'engine'), env=env, stdout=open(run_dir / 'start.log', 'w'),
                            stderr=subprocess.STDOUT)
    t0, gone = time.monotonic(), None
    try:
        while True:
            time.sleep(2.0)
            if time.monotonic() - t0 > a.timeout:
                print(f'  timeout after {a.timeout:.0f} s: ending the game')
                break
            if game.poll() is None or game_pids():
                gone = None
            elif gone is None:
                gone = time.monotonic()
            elif time.monotonic() - gone > 8:
                break
    finally:
        for pid in game_pids():
            subprocess.run(['taskkill', '/PID', str(pid), '/T', '/F'], capture_output=True)
        if game.poll() is None:
            subprocess.run(['taskkill', '/PID', str(game.pid), '/T', '/F'], capture_output=True)
        subprocess.run([str(a.presentmon), '--session_name', SESSION, '--terminate_existing_session'],
                       capture_output=True)
        try:
            pm.wait(15)
        except subprocess.TimeoutExpired:
            pm.terminate()
        smi.terminate()
    return analyze_run(run_dir)


def pct(sorted_vals, q):
    return sorted_vals[min(len(sorted_vals) - 1, int(q * (len(sorted_vals) - 1) + 0.5))]


def low_fps(sorted_ms, frac):
    n = max(1, int(len(sorted_ms) * frac))
    return 1000.0 / (sum(sorted_ms[-n:]) / n)


def analyze_run(run_dir):
    """Each window of the game log, with PresentMon's frames in it (CPUStartQPCTimeInMs inside the window)."""
    log = (run_dir / 'game.log').read_text(encoding='utf-8', errors='replace') if (run_dir / 'game.log').exists() else ''
    windows = [m.groups() for m in WINDOW.finditer(log)]
    rows = []
    pm_path = run_dir / 'presentmon.csv'
    if pm_path.exists():
        with open(pm_path, encoding='utf-8-sig', newline='') as f:
            for r in csv.DictReader(f):
                if r.get('Application', '').lower() != GAME_PROC:
                    continue
                try:
                    rows.append((float(r['CPUStartQPCTimeInMs']), float(r['MsBetweenPresents']),
                                 float(r['MsGPUBusy'] or 0)))
                except (KeyError, ValueError):
                    continue
    rows.sort()
    out = {'finished': '[area-check] finished' in log, 'windows': [],
           'skips': [list(m.groups()) for m in SKIP.finditer(log)]}
    for (place, npass, b, e, frames, fps, p50, p99, l1, l01, mx, valid, reason) in windows:
        b, e = float(b), float(e)
        sel = [r for r in rows if b <= r[0] < e]
        w = {'place': place, 'pass': int(npass), 'valid': valid == '1', 'reason': reason,
             'engine': {'frames': int(frames), 'fps': float(fps), 'p50_ms': float(p50), 'p99_ms': float(p99),
                        'low1_fps': float(l1), 'low01_fps': float(l01), 'max_ms': float(mx)}}
        if len(sel) > 20:
            ms = sorted(r[1] for r in sel)
            busy = [r[2] for r in sel]
            span = sum(r[1] for r in sel)
            w['presented'] = {'frames': len(sel), 'fps': round(1000.0 * len(sel) / span, 2),
                              'p50_ms': round(pct(ms, 0.5), 3), 'p99_ms': round(pct(ms, 0.99), 3),
                              'low1_fps': round(low_fps(ms, 0.01), 2), 'low01_fps': round(low_fps(ms, 0.001), 2),
                              'gpu_busy_ms': round(statistics.fmean(busy), 3),
                              'gpu_busy_pct': round(100.0 * sum(busy) / span, 1)}
        out['windows'].append(w)
    (run_dir / 'run.json').write_text(json.dumps(out, indent=1), encoding='utf-8', newline='\n')
    return out


def metric(w):
    """The window's number to compare: presented fps (PresentMon), else the engine's own."""
    return (w.get('presented') or w['engine'])['fps']


def report(session_dir):
    runs = []
    for d in sorted(p for p in session_dir.iterdir() if p.is_dir()):
        if not (d / 'variant.json').exists():
            continue
        if d.name.startswith('warmup'):
            continue
        variant = json.loads((d / 'variant.json').read_text(encoding='utf-8'))['name']
        res = json.loads((d / 'run.json').read_text(encoding='utf-8')) if (d / 'run.json').exists() else analyze_run(d)
        runs.append((variant, d.name, res))
    variants = list(dict.fromkeys(v for v, _, _ in runs))
    places = list(dict.fromkeys(w['place'] for _, _, r in runs for w in r['windows']))
    table = {}
    for v in variants:
        for p in places:
            vals = [metric(w) for vv, _, r in runs if vv == v for w in r['windows'] if w['place'] == p and w['valid']]
            busy = [w['presented']['gpu_busy_ms'] for vv, _, r in runs if vv == v for w in r['windows']
                    if w['place'] == p and w['valid'] and 'presented' in w]
            lows = [(w.get('presented') or w['engine'])['low1_fps'] for vv, _, r in runs if vv == v
                    for w in r['windows'] if w['place'] == p and w['valid']]
            table[(v, p)] = {'fps': vals, 'gpu_busy_ms': busy, 'low1': lows}
    lines = [f'# Area check {session_dir.name}', '',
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
                geo[v].append(med[v])
                cells.append(f"{med[v]:.1f} [{min(t['fps']):.1f}..{max(t['fps']):.1f}]")
            else:
                cells.append('no valid window')
            cells.append(f"{statistics.median(t['gpu_busy_ms']):.2f}" if t['gpu_busy_ms'] else '-')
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
    if all(geo[v] and len(geo[v]) == len(geo[variants[0]]) for v in variants):
        g = {v: statistics.geometric_mean(geo[v]) for v in variants}
        lines += ['', 'Geometric mean over the places: ' + ', '.join(f'{v} {g[v]:.1f} FPS' for v in variants) +
                  ('; ' + ', '.join(f'{v} {((g[v] / g[variants[0]]) - 1) * 100:+.1f}%' for v in variants[1:])
                   if len(variants) > 1 else '')]
    bad = [(name, w['place'], w['reason']) for _, name, r in runs for w in r['windows'] if not w['valid']]
    skips = [(name, s[0], s[2]) for _, name, r in runs for s in r['skips']]
    unfinished = [name for _, name, r in runs if not r['finished']]
    if bad or skips or unfinished:
        lines += ['', '## Left out']
        lines += [f'- {n}: {p} window not counted ({why})' for n, p, why in bad]
        lines += [f'- {n}: {p} skipped ({why})' for n, p, why in skips]
        lines += [f'- {n}: the run did not finish (crash or timeout)' for n in unfinished]
    text = '\n'.join(lines) + '\n'
    (session_dir / 'report.md').write_text(text, encoding='utf-8', newline='\n')
    summary = {f'{v}|{p}': t for (v, p), t in table.items()}
    (session_dir / 'results.json').write_text(json.dumps(summary, indent=1), encoding='utf-8', newline='\n')
    print(text)


def run(a):
    a.root = a.root.resolve()
    a.save = a.save.resolve()
    if not (a.root / 'engine' / 'out' / 'bb-start.exe').exists():
        sys.exit(f'{a.root}: no engine\\out\\bb-start.exe')
    if not (a.save / '1').is_dir():
        sys.exit(f'{a.save}: not a savedata folder (expected 1\\CUSA00207\\...)')
    if a.root.resolve() == Path(r'C:\Games\NightwatchCoop').resolve():
        sys.exit('Never run the area check in the user\'s own install: use a bench copy.')
    if game_pids():
        sys.exit('A game is already running: close it first.')
    variants = [parse_variant(v) for v in (a.variant or ['base'])]
    spec = f'{a.places},settle={a.settle:g},window={a.window:g}'
    session = a.out / time.strftime('%Y%m%d-%H%M%S')
    session.mkdir(parents=True)
    (session / 'session.json').write_text(json.dumps({'root': str(a.root), 'save': str(a.save), 'spec': spec,
                                                      'variants': variants, 'runs': a.runs,
                                                      'gpu_clock': a.gpu_clock}, indent=1),
                                          encoding='utf-8', newline='\n')
    print(f'Area check: {spec}; variants {", ".join(v["name"] for v in variants)}; {a.runs} run(s) each -> {session}')
    locked = gpu_clock(a.gpu_clock) if a.gpu_clock else False
    try:
        order = []
        if a.warmup:
            order.append(('warmup', variants[0]))
        for r in range(a.runs):
            seq = variants if r % 2 == 0 else variants[::-1]
            order += [(f'{len(order) + 1:02d}-{v["name"]}', v) for v in seq]
        for i, (name, v) in enumerate(order):
            if i > 0 and a.cooldown > 0:
                limit = time.monotonic() + a.cooldown
                while time.monotonic() < limit:
                    time.sleep(5)
                print(f'  cooled {a.cooldown:.0f} s, GPU {gpu_temp()} C')
            print(f'[{i + 1}/{len(order)}] {name} ({v["env"] or "no extra switches"})')
            res = one_run(a, session / name, v, spec)
            ok = sum(1 for w in res['windows'] if w['valid'])
            print(f'  {ok} of {len(res["windows"])} windows counted, {len(res["skips"])} skipped, '
                  f'{"finished" if res["finished"] else "NOT finished"}')
    finally:
        if locked:
            gpu_clock(0)
    report(session)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('--root', type=Path, required=True)
    r.add_argument('--save', type=Path, required=True)
    r.add_argument('--places', default='all', help='all, or place ids joined with + (area_check_rules.h)')
    r.add_argument('--settle', type=float, default=15.0)
    r.add_argument('--window', type=float, default=20.0)
    r.add_argument('--runs', type=int, default=2, help='runs per variant')
    r.add_argument('--variant', action='append', help='NAME[:ENV=VALUE;ENV=VALUE]; the first is the base')
    r.add_argument('--warmup', action='store_true', help='one uncounted run first (a cold shader cache)')
    r.add_argument('--cooldown', type=float, default=90.0, help='seconds between runs')
    r.add_argument('--gpu-clock', type=int, default=0, help='lock the GPU clock (MHz) for the session')
    r.add_argument('--timeout', type=float, default=1800.0, help='seconds before a run is ended')
    r.add_argument('--presentmon', type=Path, default=DEFAULT_PRESENTMON)
    r.add_argument('--out', type=Path, default=DEFAULT_OUT)
    p = sub.add_parser('report')
    p.add_argument('session', type=Path)
    a = ap.parse_args()
    if a.cmd == 'run':
        run(a)
    else:
        report(a.session)


if __name__ == '__main__':
    main()
