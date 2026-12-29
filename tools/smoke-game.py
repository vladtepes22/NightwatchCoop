"""Bounded local game startup with isolated saves and all captures in the artifact folder (artifacts.py).

A --new-game run ends by itself: once everything it checks is proven it stays TAIL_SECONDS more in the world and quits.
--seconds is then only its deadline; --soak keeps the game running until that deadline. A crash line or a script that gave
up ends any run 5 s later. Runs start from the warm cache (smoke_common.py); --cold starts as a player's first start does.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

from artifacts import artifact_root
from smoke_common import LogFollower, crash_lines, stuck_games, warm_entry, warm_keep, warm_key, warm_seed

REPO = Path(__file__).resolve().parent.parent
# After the last proof, in the world: longer than the slowest of the party's short timers (the desync digest, 15 s), so each
# has run at least once on the loaded world, and a crash right after a load still fails the run.
TAIL_SECONDS = 20
HEADLESS = 'Headless: hidden, unfocusable surface'
MUTED = 'Runtime: audio backend timer (silent)'
ARRIVED = ('prologue skip: done; after the warp:', 'prologue skip: already past the prologue')
GAVE_UP = 'GAVE UP'


class Verdict:
    """What the log has shown so far, and when a run may end. step(new log text, party tick seen, now) returns why the
    run ends now, or None."""

    def __init__(self, new_game, soak=False, tail=TAIL_SECONDS):
        self.new_game, self.soak, self.tail = new_game, soak, tail
        self.headless = self.muted = self.arrived = self.gave_up = False
        self.crashes = []
        self.proven_at = self.failed_at = None

    @property
    def progressed(self):
        return not self.new_game or self.arrived and not self.gave_up

    def step(self, text, ready, now):
        self.headless |= HEADLESS in text
        self.muted |= MUTED in text
        self.arrived |= any(marker in text for marker in ARRIVED)
        self.gave_up |= GAVE_UP in text
        self.crashes += crash_lines(text)
        if self.crashes or self.new_game and self.gave_up:
            if self.failed_at is None:
                self.failed_at = now
            return 'failed: ' + (self.crashes[0] if self.crashes else 'the new-game script gave up') \
                if now - self.failed_at >= 5 else None
        if self.soak or not (self.new_game and self.progressed and ready and self.headless and self.muted):
            return None
        if self.proven_at is None:
            self.proven_at = now
        return f'everything proven, then {self.tail} s in the world' if now - self.proven_at >= self.tail else None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seconds', type=int, default=60, help='The deadline (a --new-game run ends once proven).')
    parser.add_argument('--soak', action='store_true', help='Run to --seconds even when everything is proven before.')
    parser.add_argument('--cold', action='store_true', help='Do not start from the warm cache.')
    parser.add_argument('--name', default='host')
    parser.add_argument('--game', default=r'E:\games\bloodborne seamless\gamedir\CUSA03173')
    parser.add_argument('--new-game', action='store_true')
    parser.add_argument('--fps', default='60', help='Frame-rate preset (BB_FPS): 30, 60, 90 or uncap.')
    parser.add_argument('--manual-title', action='store_true')
    parser.add_argument('--role', choices=['host', 'join'], default='host')
    parser.add_argument('--port', type=int, default=47892)
    parser.add_argument('--code-file', type=Path)
    parser.add_argument('--party-name', help='Player name (default HostSmoke / GuestSmoke).')
    parser.add_argument('--party-max', type=int, default=2, help='Party size the host allows (BB_PARTY_MAX).')
    parser.add_argument('--engine', type=Path, default=REPO / 'engine')
    parser.add_argument('--probe', type=Path, help='Use a specific native binary for before/after comparisons.')
    parser.add_argument('--native-log', action='store_true', help='Exercise separate native output capture used by GUI launches.')
    parser.add_argument('--without-development-runtime', action='store_true')
    parser.add_argument('--lan', action='store_true',
                        help="Not the loopback test mode: the game uses the PC's own LAN address, as a player's games do "
                             '(Windows Firewall may ask once about the test exe).')
    parser.add_argument('--max-party-tick-ms', type=float,
                        help='Require the last three in-world 5-second party tick p99 measurements below this limit.')
    parser.add_argument('--mods', type=Path,
                        help='Load mods from this folder: one mod (it holds dvdroot_ps4) or a Mods folder (BB_MODS_DIR).')
    parser.add_argument('--env', action='append', default=[], metavar='NAME=VALUE',
                        help='Extra environment for the game, e.g. BB_DEBUG_BULLETS=1 (repeatable).')
    args = parser.parse_args()
    engine = args.engine.resolve()
    probe = args.probe.resolve() if args.probe else engine / 'out/bb-probe.exe'
    if HEADLESS.encode() not in probe.read_bytes():
        raise RuntimeError('Build the engine with headless support before running this test.')
    data = REPO / 'work' / f'smoke-{args.name}'
    artifacts = artifact_root() / f'smoke-{args.name}'
    artifacts.mkdir(parents=True, exist_ok=True)
    data.mkdir(parents=True, exist_ok=True)
    user = data / 'user'
    user.mkdir(exist_ok=True)
    config = data / 'bbport.ini'
    if not config.exists():
        config.write_text('upscaler=off\noutput_res=1280x720\nlive_resolution=0\nfullscreen=0\nskip_intro=1\nshow_fps=1\nparty_hud=1\n')
    env = dict(os.environ)
    env.update(BB_HEADLESS='1', BB_AUDIO='none', BB_PREBUILT='1', BB_DATA_DIR=str(data), BB_CONFIG=str(config), BB_USER_DIR=str(user),
               BB_GAME_DIR=args.game, BB_PROBE=str(probe),
               BB_PARTY=args.role,
               BB_PARTY_NAME=args.party_name or ('HostSmoke' if args.role == 'host' else 'GuestSmoke'),
               BB_PARTY_MAX=str(args.party_max), BB_PARTY_PORT=str(args.port),
               BB_PARTY_UPNP='0', BB_PARTY_STUN='off', BB_PARTY_LOOPBACK='1', BB_PARTY_LOCAL_IP='127.0.0.1',
               BB_PARTY_RESTART='0', BB_FULLSCREEN='0', BB_FPS=args.fps, BB_GPU_CACHE_DIR=str(user / 'gpu-cache'),
               BB_LOG_FILE=str(artifacts / 'session.log'), BB_CAPTURE_DIR=str(artifacts), BB_DUMP_DIR=str(artifacts),
               BB_FINAL_DUMP_TRIGGER=str(artifacts / 'capture.trigger'), BB_LOG_CXX_EXCEPTIONS='1', PYTHONUTF8='1')
    # A headless game counts as in the background: its 30 FPS limit, on the coarse timer a process without a window gets,
    # made 21 FPS of it. Without the limit it runs at --fps, as a player's (--env BB_BACKGROUND_FPS=30: as before).
    env.setdefault('BB_BACKGROUND_FPS', '0')
    if args.lan:
        del env['BB_PARTY_LOOPBACK'], env['BB_PARTY_LOCAL_IP']
    if args.without_development_runtime:
        env['BB_MSYS2'] = str(data / 'no-development-runtime')
        env['PATH'] = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32')
    if args.max_party_tick_ms is not None:
        if args.max_party_tick_ms <= 0:
            parser.error('--max-party-tick-ms must be positive')
        env.update(BB_PARTY_PERF='1', BB_PARTY_PERF_SECONDS='5')
    if args.native_log:
        env.pop('BB_LOG_FILE', None)
        env['BB_CRASH_DIR'] = str(artifacts)
    if args.new_game:
        env.update(BB_TEST_NEWGAME='1', BB_TEST_NAME='Smoke', BB_IME_TEXT='Smoke', BB_TEST_PROLOGUE_SKIP='1')
    if args.manual_title:
        if args.new_game:
            parser.error('--manual-title cannot be combined with --new-game')
        env.update(BB_PARTY_AUTOCONTINUE='0', BB_PARTY_RESTARTED='0')
        (user / 'party_state.json').write_text(json.dumps({'role': args.role, 'secret': '0011223344556677', 'members': []}))
    if args.code_file:
        env['BB_PARTY_CODE_FILE'] = str(args.code_file.resolve())
    # Without --mods the test's own empty mods folder is used, never the user's install.
    env['BB_MODS_DIR'] = str(args.mods.resolve() if args.mods else data / 'mods')
    for item in args.env:
        name, sep, value = item.partition('=')
        if not sep or not name:
            parser.error(f'--env needs NAME=VALUE: {item}')
        env[name] = value
    mods_dir = args.mods.resolve() if args.mods else None
    entry = warm_entry(warm_key(engine / 'out', probe, args.game, mods_dir))
    seeded = [] if args.cold else warm_seed(entry, data)
    print('Start: ' + ('cold (--cold)' if args.cold else f'warm ({", ".join(seeded)})' if seeded else
                       'nothing to take from the warm cache'), flush=True)
    status_path = user / 'party_status.json'
    status_path.unlink(missing_ok=True)
    (user / 'party_command.json').unlink(missing_ok=True)
    session_log = artifacts / ('native_session.log' if args.native_log else 'session.log')
    log_offset = session_log.stat().st_size if session_log.exists() and not args.native_log else 0
    log = (artifacts / 'launcher.log').open('w', encoding='utf-8')
    native_start = engine / 'out/bb-start.exe'
    if native_start.exists():
        # Lantern Engine 0.9.32+: the native start (boot image, mods, patches, then bb-probe).
        command = [str(native_start), '--game-dir', args.game]
    else:
        python = engine / 'tools/python/python.exe'
        command = [str(python) if python.exists() else sys.executable, '-u', str(engine / 'scripts/run_windows.py')]
    stuck = stuck_games()
    for line in stuck:
        print(line, flush=True)
    game = subprocess.Popen(command, env=env, stdout=log, stderr=log, cwd=engine, creationflags=subprocess.CREATE_NO_WINDOW)
    print(f'Launcher PID {game.pid}; isolated user {user}; log {session_log}', flush=True)
    ready = False
    follow = LogFollower(session_log, log_offset)
    # --max-party-tick-ms judges the last three 5 s windows: such a run needs its whole time.
    verdict = Verdict(args.new_game, args.soak or args.max_party_tick_ms is not None)
    started = time.monotonic()
    kept = False
    try:
        end = started + args.seconds
        while game.poll() is None and time.monotonic() < end:
            if status_path.exists() and not ready:
                ready = True
                print('Party frame tick and launcher status channel are live.', flush=True)
                print('Headless, muted test: no display presentation or audio device.', flush=True)
            if ready and not kept and (user / 'party_tables.txt').exists():
                warm_keep(entry, data, ['engine-assets', 'party_tables.txt'])
                kept = True
            why = verdict.step(follow.poll(), ready, time.monotonic())
            if why:
                print(f'Ending the run after {time.monotonic() - started:.0f} s: {why}', flush=True)
                break
            time.sleep(0.1)
        if game.poll() is None:
            (user / 'party_command.json').write_text(json.dumps({'action': 'quit'}))
            try:
                game.wait(30)  # a busy PC takes over 10 s to free a game's 8 GB
            except subprocess.TimeoutExpired:
                print('Test deadline: stopping this test process tree.', flush=True)
                subprocess.run(['taskkill', '/PID', str(game.pid), '/T', '/F'], capture_output=True)
                game.wait(30)
        print(f'Exit {game.returncode}; party tick seen: {ready}', flush=True)
        for line in stuck_games():
            if line not in stuck:
                print(line, flush=True)
        text = session_log.read_bytes()[log_offset:].decode('utf-8', 'replace') if session_log.exists() else ''
        final = Verdict(args.new_game)  # the whole log once more: the last lines and an unfinished one too
        final.step(text, ready, 0)
        headless, muted, progressed = final.headless, final.muted, final.progressed
        print(f'New-game progression verified: {progressed}' if args.new_game else 'Startup check complete.', flush=True)
        if final.crashes:
            print(f'Crash lines: {len(final.crashes)}, the first: {final.crashes[0]}', flush=True)
        if 'cannot host on TCP port' in text:
            print(f'Port {args.port} was taken, so the game never hosted: not a code fault, run it again.', flush=True)
        print(f'Silent audio backend verified: {muted}', flush=True)
        if args.mods:
            loaded = re.findall(r'^Mods: (.+: \d+ files)$', text, re.M)
            print(f'Mods loaded: {", ".join(loaded) or "none (check the Mods: lines in the log)"}', flush=True)
        manual = not args.manual_title or ('restarted after an unclean exit' in text and 'auto-continue: Cross #' not in text)
        if args.manual_title:
            print(f'Stale recovery marker leaves title under manual control: {manual}', flush=True)
        performance = True
        if args.max_party_tick_ms is not None:
            reports = re.split(r'Party perf: [\d.]+ s,', text)[1:]
            measurements = []
            for report in reports[-3:]:
                tick = re.search(r'Party perf:\s+tick\s+per frame p50\s+([\d.]+) p99\s+([\d.]+)', report)
                world = 'Party perf:   b2.work ' in report and 'Party perf:   balance ' in report
                if tick and world:
                    measurements.append((float(tick[1]), float(tick[2])))
            performance = len(measurements) == 3 and all(p99 <= args.max_party_tick_ms for _, p99 in measurements)
            print(f'Party tick p50/p99 ms (last three in-world windows): {measurements}; '
                  f'p99 <= {args.max_party_tick_ms}: {performance}', flush=True)
        passed = (headless and muted and ready and progressed and manual and performance and not final.crashes
                  and game.returncode == 0)
        if passed:
            warm_keep(entry, data, ['cache'])  # after a clean exit only: no half-written shader
        return 0 if passed else 1
    finally:
        log.close()


if __name__ == '__main__':
    sys.exit(main())
