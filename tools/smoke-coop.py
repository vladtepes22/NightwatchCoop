"""Bounded, headless, muted game instances (a host and one to four guests) with isolated copies of smoke-test saves."""
import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

from artifacts import artifact_root
from smoke_common import CRASH_RX

REPO = Path(__file__).resolve().parent.parent
ARTIFACTS = artifact_root()


WORKER = REPO / 'tools' / 'online-worker'
WATCHER = REPO / 'launcher' / 'windows' / 'SeamlessTests' / 'bin' / 'Debug' / 'net8.0-windows' / 'SeamlessTests.exe'


def start_worker(port, artifacts):
    """A row with "online": true: the local Worker (wrangler dev, state under the run's artifacts) for the launchers'
    online services beside the games. Returns (process, server address)."""
    if not (WORKER / 'node_modules').is_dir():
        raise RuntimeError('Online row: run "npm ci" in tools/online-worker first.')
    if not WATCHER.exists():
        raise RuntimeError('Online row: build the launcher tests first (dotnet build launcher/windows/SeamlessTests).')
    log = (artifacts / 'worker.log').open('w', encoding='utf-8')
    # BB_QA_INSPECTOR_PORT: the Worker's debugger port (wrangler's default is shared by every run on the PC)
    inspector = ['--inspector-port', os.environ['BB_QA_INSPECTOR_PORT']] if os.environ.get('BB_QA_INSPECTOR_PORT') else []
    worker = subprocess.Popen(['npx.cmd', 'wrangler', 'dev', '--var', 'NW_DEV:1', '--port', str(port), '--ip', '127.0.0.1',
                               '--persist-to', str(artifacts / 'worker-state')] + inspector,
                              cwd=WORKER, stdout=log, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)
    server = f'http://127.0.0.1:{port}'
    import urllib.request
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline and worker.poll() is None:
        try:
            with urllib.request.urlopen(server + '/v1/info', timeout=2) as answer:
                if b'"versions":[1' in answer.read():
                    return worker, server
        except OSError:
            time.sleep(1)
    subprocess.run(['taskkill', '/PID', str(worker.pid), '/T', '/F'], capture_output=True)
    raise RuntimeError('Online row: the local Worker did not start (worker.log).')


RELAY = REPO / 'tools' / 'relay-server'


def start_relay(port, artifacts):
    """A row with "relay": true: a local relay of last resort (tools/relay-server, Node 24) under the test-only key of
    its vectors, and a host and a guest token for one random party. Returns (process, address, host token, guest token)."""
    vectors = json.loads((RELAY / 'test' / 'vectors.json').read_text(encoding='utf-8'))
    log = (artifacts / 'relay.log').open('w', encoding='utf-8')
    env = dict(os.environ, NW_RELAY_PUBKEY=vectors['pub'], NW_RELAY_PORT=str(port), NW_RELAY_BIND='127.0.0.1',
               NW_RELAY_STATS_S='10')
    relay = subprocess.Popen(['node', str(RELAY / 'server.js')], env=env, cwd=RELAY, stdout=log, stderr=log,
                             creationflags=subprocess.CREATE_NO_WINDOW)
    party = os.urandom(16).hex()

    def token(role):
        return subprocess.run(['node', str(RELAY / 'scripts' / 'token.mjs'), vectors['seed'], role, party, '3600'],
                              capture_output=True, text=True, check=True, cwd=RELAY).stdout.strip()
    tokens = token('host'), token('guest')
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline and relay.poll() is None:
        if 'listening' in (artifacts / 'relay.log').read_text(encoding='utf-8', errors='replace'):
            return relay, f'127.0.0.1:{port}', tokens[0], tokens[1]
        time.sleep(0.3)
    subprocess.run(['taskkill', '/PID', str(relay.pid), '/T', '/F'], capture_output=True)
    raise RuntimeError('Relay row: the local relay server did not start (relay.log).')


def read_status(path):
    try:
        return json.loads(path.read_text(encoding='utf-8-sig'))
    except (OSError, ValueError):
        return {}


class StatusFile:
    """A game's party_status.json. A read that meets the game rewriting it fails for a moment: the last good one counts for
    up to 2 s, else that moment reads as "not joined" and the 15 s of a stable session begin again."""

    def __init__(self, path, clock=time.monotonic):
        self.path, self.clock, self.last, self.at = path, clock, {}, None

    def read(self):
        now, status = self.clock(), read_status(self.path)
        if status:
            self.last, self.at = status, now
        elif self.at is None or now - self.at > 2:
            self.last = {}
        return self.last


def joined(status, need=1):
    """In the session with at least `need` remote players connected and in the world."""
    return status.get('state') == 'joined' and sum(
        1 for member in status.get('members', [])
        if not member.get('local') and member.get('connected') and member.get('in_world')) >= need


# Roles: the host, then guest, guest2, guest3, guest4 (a party of up to five).
ROLES = ('host', 'guest', 'guest2', 'guest3', 'guest4')


def guest_roles(count):
    return ['guest'] + [f'guest{n}' for n in range(2, count + 1)]


JOIN_AFTER = 45  # seconds after the host's code: the guests may join even when the host is not in its world yet


class JoinGate:
    """When the guests may join: once the host is in its world, as when a player sends a code to friends (a cold guest
    always came that late; a warm one is at its title before the host's world is up). The guests start as soon as the
    host published its code and wait at the title for `file`, which gets the host's code then."""

    def __init__(self, code, file, host_status):
        self.code, self.file, self.host_status, self.seen_at = code, file, host_status, None

    def poll(self):
        if self.file.exists():
            return True
        if not self.code.exists():
            return False
        if self.seen_at is None:
            self.seen_at = time.monotonic()
        in_world = any(m.get('local') and m.get('in_world') for m in read_status(self.host_status).get('members', []))
        if not in_world and time.monotonic() - self.seen_at < JOIN_AFTER:
            return False
        part = self.file.with_suffix('.part')
        shutil.copyfile(self.code, part)
        part.replace(self.file)
        print('The guests may join: ' + ('the host is in its world.' if in_world else
                                         f'the host is not in its world {JOIN_AFTER} s after its code.'), flush=True)
        return True


def due_kills(kills, logs):
    """A row's "kill": {role: [ROLE, REGEX]}: the roles whose game ends now, its processes killed (a crash, a power cut),
    as ROLE's log shows REGEX."""
    return [seed for seed, (role, line) in kills.items() if re.search(line, logs.get(role, ''))]


def take_game(games, children, seed):
    """The game of `seed`, out of the run: from here on the run (its end, its verdict) is the other games'."""
    child = games.pop(seed)
    children.remove(child)
    return child


def exited_games(games):
    """The roles whose game ended by itself; one the row killed is not among `games` any more."""
    return [seed for seed, child in games.items() if child.poll() is not None]


def load_scenario(name, path=None):
    """A named row from tools/qa_scenarios.json (or `path`): per-role director steps, the log lines each role must
    show (in order) and optional extra environment switches for both games."""
    scenarios = json.loads((path or REPO / 'tools' / 'qa_scenarios.json').read_text(encoding='utf-8'))
    if name not in scenarios:
        raise SystemExit(f'Unknown scenario {name}; known: {", ".join(sorted(scenarios))}')
    return scenarios[name]


def check_expects(expects, text):
    """Each (role, regex) must match that role's log after the previous match of the same role. A third element
    "anywhere" matches the whole log and leaves the order alone (a line logged at start-up, racing the party's lines)."""
    results, cursor = [], {}
    for role, pattern, *flags in expects:
        anywhere = 'anywhere' in flags
        found = re.compile(pattern).search(text.get(role, ''), 0 if anywhere else cursor.get(role, 0))
        if found:
            if not anywhere:
                cursor[role] = found.end()
            line_start = text[role].rfind('\n', 0, found.start()) + 1
            line = text[role][line_start:text[role].find('\n', found.end())].strip()
        results.append({'role': role, 'expect': pattern, 'passed': bool(found), 'line': line[:200] if found else None,
                         'at': found.end() if found else None})
    return results


def check_forbids(forbids, text):
    """Each (role, regex) must match nowhere in that role's log ('any' = every log)."""
    results = []
    for role, pattern in forbids:
        logs = [log for seed, log in text.items() if role in ('any', seed)]
        found = next((m for m in (re.search(pattern, log) for log in logs) if m), None)
        line = None
        if found:
            log = found.string
            line = log[log.rfind('\n', 0, found.start()) + 1:log.find('\n', found.end())].strip()
        results.append({'role': role, 'forbid': pattern, 'passed': not found, 'line': line[:200] if line else None})
    return results


# The party's own story lines (state changes, director steps), without the per-packet net trace, the perf
# tables and the periodic dumps (B2 status, remote chrs, title polling) that make up most of a session log.
STORY_RX = re.compile(r'^\[coop\] Party(?! perf| B2: (?:status|remote chrs)| seamless: talk NPC| ?: \[[\d:.]+\] title: FROM)|^Boot: ')


def last_distinct(lines, count):
    """The last `count` distinct lines (time stamps ignored), in order, a repeated one marked (xN): periodic
    dumps such as the roster would otherwise fill the note."""
    seen, kept = {}, []
    for line in reversed(lines):
        key = re.sub(r'\[\d\d:\d\d:\d\d\.\d+\] ', '', line)
        if key in seen:
            seen[key] += 1
        elif len(kept) < count:
            seen[key] = 1
            kept.append(key)
    return [l + (f' (x{seen[l]})' if seen[l] > 1 else '') for l in reversed(kept)]


def failure_note(rows, text, crashes, joined_seconds, harness, ended='', tail=12):
    """A short note an agent reads instead of the session logs (each ~450 KB): per role, the first expect
    it never showed, the last line that did match, the party lines after that point and its crash lines."""
    note = [f'run ended: {ended}'] if ended else []
    if joined_seconds < 15:
        note.append(f'joined only {joined_seconds:.0f} s (needs 15)')
    for role, log in text.items():
        missing = next((r for r in rows if r['role'] == role and not r['passed']), None)
        crash = [l.strip()[:200] for l in log.splitlines() if re.search(CRASH_RX, l)]
        if not (missing or crash or joined_seconds < 15):
            continue
        note.append(f'== {role}' + (f' ({crashes.get(role, 0)} crash lines)' if crash else ''))
        if not log:
            note += ['  empty session log; harness output:'] + ['  ' + l[:200] for l in harness.get(role, '').splitlines()[-5:]]
            continue
        start = 0
        if missing:
            matched = [r for r in rows[:rows.index(missing)] if r['role'] == role and r['passed']]
            start = matched[-1]['at'] if matched else 0
            note += [f'  missing: {missing["expect"]}', f'  last match: {matched[-1]["line"] if matched else "(none)"}']
        story = [l.strip()[:200] for l in log[start:].splitlines() if STORY_RX.match(l)]
        note += [f'  party lines after it (last {tail} distinct of {len(story)}):'] + ['    ' + l for l in last_distinct(story, tail)]
        note += ['  crash: ' + l for l in crash[:5]]
    return note


CRASH_BYTES_RX = re.compile(CRASH_RX.encode())


def read_logs(paths):
    return {seed: path.read_text(encoding='utf-8', errors='replace') if path.exists() else ''
            for seed, path in paths.items()}


def parse_expect(value):
    role, sep, pattern = value.partition(':')
    if not sep or role not in ROLES:
        raise argparse.ArgumentTypeError('--expect takes ROLE:REGEX, ROLE one of ' + ', '.join(ROLES))
    return role, pattern


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--label', required=True)
    parser.add_argument('--probe', type=Path)
    parser.add_argument('--seconds', type=int)
    parser.add_argument('--steps', default='', help='Director chain for both games (BB_PARTY_DIRECTOR_TEST).')
    parser.add_argument('--host-steps', help='Director chain for the host only (overrides --steps).')
    parser.add_argument('--guest-steps', help='Director chain for the guest only (overrides --steps).')
    parser.add_argument('--expect', type=parse_expect, action='append', default=[],
                        help='host:REGEX or guest:REGEX that role\'s log must show, in order; repeatable.')
    parser.add_argument('--scenario', help='A named row from tools/qa_scenarios.json (steps, expects, seconds).')
    parser.add_argument('--require-boundary', action='store_true')
    parser.add_argument('--seed-host', default='host', help='Existing smoke-game save fixture name.')
    parser.add_argument('--seed-guest', default='guest', help='Existing smoke-game save fixture name.')
    parser.add_argument('--game', help='Game folder (CUSA03173), passed to smoke-game.py.')
    parser.add_argument('--mods', type=Path, help='Mods for every game, passed to smoke-game.py.')
    parser.add_argument('--scenarios', type=Path, help='Scenario file instead of tools/qa_scenarios.json.')
    parser.add_argument('--port-base', type=int, default=int(os.environ.get('BB_QA_PORT_BASE', '47912')),
                        help='The host port; guests take the next ones (another run or game on the PC: another base; '
                             'qa.py runs take BB_QA_PORT_BASE). An online row\'s Worker listens on the base + 50.')
    parser.add_argument('--host-mods', help='Mods for the host only (a folder, or "none"); overrides --mods.')
    parser.add_argument('--guest-mods', help='Mods for every guest (a folder, or "none"); overrides --mods.')
    parser.add_argument('--env', action='append', default=[], metavar='NAME=VALUE', help='Extra switch for every game.')
    parser.add_argument('--host-engine', type=Path, help='Engine folder for the host (smoke-game --engine).')
    parser.add_argument('--guest-engine', type=Path, action='append', default=[],
                        help='Engine folder per guest, in order (games with mods need one each: a start removes '
                             'every other mod-game-* overlay in its out folder, even a running game one).')
    parser.add_argument('--host-env', action='append', default=[], metavar='NAME=VALUE')
    parser.add_argument('--guest-env', action='append', default=[], metavar='NAME=VALUE')
    parser.add_argument('--cold', action='store_true', help='No game starts from the warm cache (smoke-game --cold).')
    parser.add_argument('--guest-start-after', type=float, default=0,
                        help='Start the guests this many seconds after the host published its code (a late join).')
    parser.add_argument('--host-fps', help='Frame-rate preset of the host (smoke-game --fps).')
    parser.add_argument('--guest-fps', help='Frame-rate preset of every guest (smoke-game --fps).')
    parser.add_argument('--no-join', action='store_true', help='The run proves a refusal: nobody may join.')
    parser.add_argument('--guests', type=int, choices=[1, 2, 3, 4],
                        help='Guests to run (default: the scenario\'s "guests", else 1); all copy --seed-guest.')
    args = parser.parse_args()
    scenario = load_scenario(args.scenario, args.scenarios) if args.scenario else {}
    def pairs(items):
        out = {}
        for item in items:
            name, sep, value = item.partition('=')
            if not sep or not name:
                parser.error(f'NAME=VALUE expected: {item}')
            out[name] = value
        return out
    guests = guest_roles(args.guests or scenario.get('guests', 1))
    steps = {'host': args.host_steps if args.host_steps is not None else scenario.get('host', args.steps),
             'guest': args.guest_steps if args.guest_steps is not None else scenario.get('guest', args.steps)}
    for role in guests[1:]:  # extra guests: their own row key, else no director chain
        steps[role] = scenario.get(role, '')
    expects = [tuple(e) for e in scenario.get('expect', [])] + args.expect
    forbids = [tuple(e) for e in scenario.get('forbid', [])]
    no_join = scenario.get('no_join', False) or args.no_join  # the row proves a refusal: nobody may join
    args.seconds = args.seconds or scenario.get('seconds', 240)
    run = f'coop-{args.label}-{datetime.now():%Y%m%d-%H%M%S}'
    artifacts = ARTIFACTS / run
    artifacts.mkdir(parents=True)
    code = artifacts / 'host-code.txt'
    join_code = artifacts / 'join-code.txt'  # what the guests read (JoinGate)
    children = []
    helpers = []  # an online row's Worker and the launchers' online services beside the games
    logs = []
    states = {}
    offsets = {}
    evidence = []
    env = dict(os.environ, BB_PARTY_AUTOCONTINUE='1', BB_PARTY_PERF='1', BB_PARTY_PERF_SECONDS='5',
               BB_PARTY_TEST_INVINCIBLE='1', BB_PARTY_CODE_WAIT='180')
    env.update(scenario.get('env', {}))  # a row's own switches (e.g. a progress clear for a boss fight)
    env.update(pairs(args.env))
    try:
        online = None
        relay = None
        relay_killed = False
        kill_after = scenario.get('relay_kill_after_join')  # seconds of a joined session, then the relay dies
        if scenario.get('relay'):
            relay, relay_addr, host_token, guest_token = start_relay(args.port_base + 60, artifacts)
            helpers.append(relay)
            print(f'Local relay of last resort: {relay_addr}', flush=True)
            env.update(BB_PARTY_SERVER_RELAY='1', BB_PARTY_RELAY_ADDR=relay_addr)
        # "relay_invader": true (with "relay"): the guest invades a party with a password by its plain address, as after
        # the launcher's invade request: a one-off relay secret, which the host's game gets as the launcher's
        # "relay_invader" command once it is registered with the relay.
        invader_key = os.urandom(32).hex() if relay and scenario.get('relay_invader') else None
        invader_sent = False
        if scenario.get('online'):
            worker, online = start_worker(args.port_base + 50, artifacts)
            helpers.append(worker)
            print(f'Local Worker for the online services: {online}', flush=True)
        # "guest_port_same": true: every guest asks for the host's party port, as a second game on a player's PC does
        # (every install has the default port): its game finds the port taken and moves to the next one.
        same_port = scenario.get('guest_port_same', False)
        players = [('host', 'host', args.port_base)] + [('join', seed, args.port_base + (0 if same_port else 1 + i))
                                                       for i, seed in enumerate(guests)]
        for role, seed, port in players:
            name = f'{run}-{seed}'
            user = REPO / 'work' / f'smoke-{name}' / 'user'
            fixture_name = args.seed_host if role == 'host' else args.seed_guest
            source = REPO / 'work' / f'smoke-{fixture_name}' / 'user'
            if not (source / 'savedata_party').is_dir():
                raise RuntimeError(f'Create the isolated {seed} character with smoke-game.py first.')
            user.mkdir(parents=True)
            shutil.copytree(source / 'savedata_party', user / 'savedata_party')
            for fixture in ['party_prologue.txt', 'party_rot.txt']:
                if (source / fixture).exists():
                    shutil.copy2(source / fixture, user / fixture)
            states[seed] = user / 'party_status.json'
            if role == 'host':
                gate = JoinGate(code, join_code, states[seed])
            native_log = ARTIFACTS / f'smoke-{name}' / 'session.log'
            offsets[seed] = native_log
            output = (artifacts / f'{seed}-harness.log').open('w', encoding='utf-8')
            logs.append(output)
            command = [sys.executable, '-u', str(REPO / 'tools/smoke-game.py'), '--name', name,
                       '--role', role, '--port', str(port), '--code-file', str(code if role == 'host' else join_code),
                       # This harness ends every game at once (its own deadline below); a game's own deadline is only
                       # a safety net. With it at args.seconds the host, started first, stopped first, and the guests'
                       # last lines read "the host left" as if the link had broken.
                       '--seconds', str(args.seconds + 180 + int(args.guest_start_after)),
                       '--party-max', str(scenario.get('guest_party_max', len(players)) if role != 'host' else len(players)),
                       '--party-name', 'HostSmoke' if role == 'host' else 'GuestSmoke' + seed[len('guest'):]]
            if args.game:
                command += ['--game', args.game]
            if args.cold:
                command += ['--cold']
            if scenario.get('lan'):  # the PC's own LAN address, not the loopback test mode
                command += ['--lan']
            mods = args.mods
            own = args.host_mods if role == 'host' else args.guest_mods
            if own is not None:
                mods = None if own.lower() == 'none' else Path(own)
            if mods:
                command += ['--mods', str(mods.resolve())]
            fps = args.host_fps if role == 'host' else args.guest_fps
            if fps:
                command += ['--fps', fps]
            if args.probe:
                command += ['--probe', str(args.probe.resolve())]
            if role == 'host' and args.host_engine:
                command += ['--engine', str(args.host_engine.resolve())]
            elif role != 'host' and guests.index(seed) < len(args.guest_engine):
                command += ['--engine', str(args.guest_engine[guests.index(seed)].resolve())]
            child_env = dict(env, BB_PAD_FILE=str(artifacts / f'{seed}-pad.txt'), BB_PARTY_DIRECTOR_TEST=steps[seed])
            if relay:
                child_env['BB_PARTY_RELAY_TOKEN'] = host_token if role == 'host' else guest_token
            if invader_key and role != 'host':
                child_env.update(BB_PARTY_INVADE='1', BB_PARTY_PASSWORD='', BB_PARTY_CODE=f'127.0.0.1:{args.port_base}',
                                 BB_PARTY_RELAY_KEY=invader_key)
            child_env.update(scenario.get(f'{seed}_env', {}))  # one game's own switches (visy's ienv)
            child_env.update(pairs(args.host_env if role == 'host' else args.guest_env))
            # "{artifacts}" in a row's value: this run's evidence folder (a file both games share, e.g. a guest code file)
            child_env = {k: v.replace('{artifacts}', str(artifacts)) if isinstance(v, str) else v for k, v in child_env.items()}
            if role != 'host' and child_env.get('BB_PARTY_CODE'):
                # A guest with the host's address does not read the code file: it starts once the guests may join.
                while not gate.poll() and children[0].poll() is None:
                    time.sleep(0.1)
            if role != 'host' and seed == guests[0] and args.guest_start_after > 0:
                print(f'Late join: the guest starts in {args.guest_start_after:.0f} s.', flush=True)
                time.sleep(args.guest_start_after)
            child = subprocess.Popen(command, env=child_env, cwd=REPO, stdout=output, stderr=output,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
            children.append(child)
            if online:
                # The launcher's online service beside this game: hello / sealed guest codes / relay candidates.
                watch_log = (artifacts / f'{seed}-online.log').open('w', encoding='utf-8')
                logs.append(watch_log)
                helpers.append(subprocess.Popen(
                    [str(WATCHER), '--online-watch', online, 'host' if role == 'host' else 'join', str(user),
                     str(artifacts / f'{seed}-online-config'), str(code), str(args.seconds + 200)],
                    stdout=watch_log, stderr=watch_log, cwd=REPO, creationflags=subprocess.CREATE_NO_WINDOW))
            if role == 'host':
                deadline = time.monotonic() + 90
                while not code.exists() and child.poll() is None and time.monotonic() < deadline:
                    time.sleep(0.1)
                if not code.exists():
                    raise RuntimeError('The host did not publish a connection code.')
            elif seed != guests[-1]:
                # The next guest waits for this one's party tick: starts share engine/out (patches.bin).
                deadline = time.monotonic() + 90
                while not states[seed].exists() and child.poll() is None and time.monotonic() < deadline:
                    gate.poll()
                    time.sleep(0.1)
        print(f'{len(players)} headless, muted instances running; evidence: {artifacts}', flush=True)
        games = dict(zip([seed for _, seed, _ in players], children))
        kills = dict(scenario.get('kill', {}))
        was_joined = False
        stable_joined_at = None
        stable_seconds = 0
        boundary_at = None
        joined_after_boundary_at = None
        joined_after_boundary_seconds = 0
        positions = {seed: 0 for seed in offsets}
        stopped_early = False
        crash_at = None  # a crash line fails the row: stop a few seconds later instead of at the deadline
        statuses = {seed: StatusFile(path) for seed, path in states.items()}
        gone_at = None  # so does a game that exited by itself (no row lets one)
        next_expect_check = 0
        deadline = time.monotonic() + args.seconds + 20
        while time.monotonic() < deadline and any(child.poll() is None for child in children):
            gate.poll()
            for seed, path in offsets.items():
                if path.exists():
                    with path.open('rb') as native:
                        native.seek(positions[seed])
                        chunk = native.read()
                        positions[seed] = native.tell()
                    if boundary_at is None and re.search(rb'K3: stage-record change with a session[^\n]*, [1-4] member chr', chunk):
                        boundary_at = time.monotonic()
                        print('Streaming stage boundary observed with the session active.', flush=True)
                    if crash_at is None and CRASH_BYTES_RX.search(chunk):
                        crash_at = time.monotonic()
                        print(f'Crash line in the {seed} log: ending the run in 5 s.', flush=True)
            if crash_at is not None and time.monotonic() - crash_at >= 5:
                break
            for seed in due_kills(kills, read_logs(offsets)) if kills else ():
                del kills[seed]
                child = take_game(games, children, seed)
                subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'], capture_output=True)
                child.wait(timeout=30)
                print(f'The game of the {seed} killed, as the row says.', flush=True)
            gone = exited_games(games)
            if gone_at is None and gone:
                gone_at = time.monotonic()
                print(f'The game of the {", ".join(gone)} exited: ending the run in 5 s.', flush=True)
            if gone_at is not None and time.monotonic() - gone_at >= 5:
                break
            snapshot = {seed: status.read() for seed, status in statuses.items()}
            if invader_key and not invader_sent and snapshot['host'].get('relay') == 'registered':
                command = {'v': 2, 'q': os.urandom(8).hex(), 'cmds': [{'seq': 1, 'action': 'relay_invader', 'key': invader_key}]}
                temp = states['host'].with_name('party_command.json.tmp')
                temp.write_text(json.dumps(command), encoding='utf-8', newline='\n')
                temp.replace(states['host'].with_name('party_command.json'))
                invader_sent = True
                print("The host's game got the invader's one-off relay secret (relay_invader).", flush=True)
            # The host must see every guest; a guest needs the host (guest-to-guest shows in the logs).
            both_joined = all(joined(status, len(guests) if seed == 'host' else 1) for seed, status in snapshot.items())
            if both_joined != was_joined:
                evidence.append({'time': datetime.now().isoformat(), 'joined': both_joined, **snapshot})
                print(f'Every instance in the same multiplayer session: {both_joined}', flush=True)
                was_joined = both_joined
            if both_joined:
                if stable_joined_at is None:
                    stable_joined_at = time.monotonic()
                stable_seconds = max(stable_seconds, time.monotonic() - stable_joined_at)
                if relay and kill_after and not relay_killed and stable_seconds >= kill_after:
                    subprocess.run(['taskkill', '/PID', str(relay.pid), '/T', '/F'], capture_output=True)
                    relay_killed = True
                    print(f'The relay of last resort killed after {stable_seconds:.0f} s of a joined session.', flush=True)
                if boundary_at is not None:
                    if joined_after_boundary_at is None:
                        joined_after_boundary_at = time.monotonic()
                    joined_after_boundary_seconds = max(joined_after_boundary_seconds, time.monotonic() - joined_after_boundary_at)
            else:
                stable_joined_at = None
                joined_after_boundary_at = None
            # A scenario ends as soon as every expected line is there (no idle time to the deadline).
            if expects and (stable_seconds >= 15 or no_join) and not args.require_boundary and time.monotonic() >= next_expect_check:
                next_expect_check = time.monotonic() + 1
                if all(r['passed'] for r in check_expects(expects, read_logs(offsets))):
                    print('Every expected line seen: ending the run.', flush=True)
                    stopped_early = True
                    break
            time.sleep(0.2)
        at_deadline = all(child.poll() is None for child in children)  # the run's end, not a game's exit
        if stopped_early or crash_at is not None or gone_at is not None or at_deadline:
            for child in children:
                subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'], capture_output=True)
        exits = [child.wait(timeout=30) for child in children]
        text = read_logs(offsets)
        boundary = any(re.search(r'K3: stage-record change with a session[^\n]*, [1-4] member chr', log) for log in text.values())
        cleared = {seed: log.count('stale map hit cleared') for seed, log in text.items()}
        rows = check_expects(expects, text)
        for row in rows:
            print(f"{'PASS' if row['passed'] else 'FAIL'} {row['role']}: {row['expect']}", flush=True)
        forbid_rows = check_forbids(forbids, text)
        for row in forbid_rows:
            print(f"{'PASS' if row['passed'] else 'FAIL'} {row['role']}: never {row['forbid']}"
                  + (f" (seen: {row['line']})" if row['line'] else ''), flush=True)
        crashes = {seed: len(re.findall(CRASH_RX, log))
                   for seed, log in text.items()}
        success = ((stopped_early or at_deadline or all(code == 0 for code in exits)) and (stable_seconds == 0 if no_join else stable_seconds >= 15) and
                   all(r['passed'] for r in rows + forbid_rows) and not any(crashes.values()) and
                   (not args.require_boundary or boundary and joined_after_boundary_seconds >= 15))
        result = {'passed': success, 'scenario': args.scenario, 'steps': steps, 'expects': rows, 'forbids': forbid_rows,
                  'crash_lines': crashes, 'stopped_early': stopped_early, 'stopped_on_crash': crash_at is not None,
                  'exits': exits, 'longest_continuous_join_seconds': stable_seconds,
                  'boundary_observed': boundary, 'stale_collision_clear_reports': cleared,
                  'longest_join_after_boundary_seconds': joined_after_boundary_seconds,
                  'logs': {seed: str(path) for seed, path in offsets.items()}, 'sessions': evidence}
        (artifacts / 'result.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        # One verdict line; the details stay in result.json, and a failure gets a short note (failure.txt).
        print(f"{'PASS' if success else 'FAIL'} {args.scenario or args.label}: rows {sum(r['passed'] for r in rows)}/{len(rows)}, "
              f"joined {stable_seconds:.0f} s, crash lines {sum(crashes.values())}, exits {exits}", flush=True)
        if not success:
            for log in logs:
                log.flush()
            harness = {seed: (artifacts / f'{seed}-harness.log').read_text(encoding='utf-8', errors='replace')
                       for seed in offsets}
            ended = ('a crash line (stopped 5 s later)' if crash_at is not None else
                     f'the {args.seconds} s deadline: the harness stopped every game, so a last link line is that stop'
                     if at_deadline else f'a game exited by itself (exits {exits})')
            note = failure_note(rows, text, crashes, stable_seconds, harness, ended)
            note += [f"{r['role']}: forbidden line seen: {r['line']}" for r in forbid_rows if not r['passed']]
            (artifacts / 'failure.txt').write_text('\n'.join(note) + '\n', encoding='utf-8', newline='\n')
            print('\n'.join(note), flush=True)
        return 0 if success else 1
    finally:
        for child in children + helpers:
            if child.poll() is None:
                subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'], capture_output=True)
                child.wait(timeout=30)
        for output in logs:
            output.close()


if __name__ == '__main__':
    sys.exit(main())
