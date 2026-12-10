#!/usr/bin/env python3
"""Co-op check: what is wrong with this PC for a party, before the game starts.

  python scripts/coop_check.py [--game GAME_DIR] [--user USER_DIR] [--json] [--compare "<line>"]

Prints one fingerprint line (give it to the other players; --compare names what differs between theirs and
yours, in the words of the join refusal) and one line per check: game files, patches against the co-op hook sites,
the party save, the party port. It reads, never writes. A check that fails says how to fix it; the player can go on
anyway (as with BB_SKIP_GAME_CHECK) except with a wrong eboot, which exits 1.

The fingerprint is what can be computed without starting the game, from the inputs the join handshake hashes:
  bbport VERSION | eboot (image sha256) | params (gameparam sha256) | patches (out/party_patch_hash.txt hash)
  | mods (out/party_mods.txt hash) | sites (patches/coop-sites.json). The hook set itself (coop::InstalledHooks) only
exists in a running game, so `sites` stands for the part of it the table knows; the handshake still decides.
Standard library only; save files are untrusted input (run with python -I).
"""
import argparse
import hashlib
import json
import os
import socket
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(Path(__file__).resolve().parent) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parent))

OK, WARN, FAIL, SKIP = 'ok', 'warn', 'fail', 'skip'
FIELDS = ('build', 'eboot', 'params', 'patches', 'mods', 'sites')
PARAMS = Path('dvdroot_ps4/param/gameparam/gameparam.parambnd.dcx')
BACKUP_MAX_AGE_DAYS = 14


def check(id_, status, what, fix=''):
    return {'id': id_, 'status': status, 'what': what, 'fix': fix}


# ---- the fingerprint -----------------------------------------------------------------------------------------------

def _identity_hash(path):
    """The `hash X` line of out/party_patch_hash.txt / party_mods.txt; 'none' without the file."""
    try:
        for line in Path(path).read_text(encoding='utf-8').splitlines():
            if line.startswith('hash '):
                return line.split(None, 1)[1].strip()
    except OSError:
        pass
    return 'none'


def _file_sha256(path):
    try:
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()
    except OSError:
        return 'none'


def _text_sha256(path):
    """SHA-256 of a text file with CRLF read as LF: a checkout with another line ending is the same table."""
    try:
        data = Path(path).read_bytes()
    except OSError:
        return 'none'
    return hashlib.sha256(data.replace(b'\r\n', b'\n')).hexdigest()


def fingerprint(game, out_dir, root=ROOT, image_hash=None):
    """{'build','eboot','params','patches','mods','sites'}: full values ('none' when not known)."""
    root = Path(root)
    try:
        build = (root / 'VERSION').read_text(encoding='utf-8').strip() or 'none'
    except OSError:
        build = 'none'
    if image_hash is None:
        try:
            import game_check
            image_hash = game_check.image_sha256(game)
        except Exception:  # an unreadable eboot is reported by its own check
            image_hash = 'none'
    return {
        'build': build,
        'eboot': image_hash,
        'params': _file_sha256(Path(game) / PARAMS) if game else 'none',
        'patches': _identity_hash(Path(out_dir) / 'party_patch_hash.txt'),
        'mods': _identity_hash(Path(out_dir) / 'party_mods.txt'),
        'sites': _text_sha256(root / 'patches/coop-sites.json'),
    }


def fingerprint_line(fp):
    parts = [f"bbport {fp['build']}"] + [f"{k} {fp[k] if k == 'build' else fp[k][:12]}" for k in FIELDS[1:]]
    return ' | '.join(parts)


def parse_line(line):
    """The fingerprint dict of a line made by fingerprint_line (values may be 12-character prefixes); None if not one."""
    out = {}
    for part in line.split('|'):
        words = part.strip().split(None, 1)
        if len(words) != 2:
            return None
        key = 'build' if words[0] == 'bbport' else words[0]
        if key not in FIELDS:
            return None
        out[key] = words[1].strip()
    return out if set(out) == set(FIELDS) else None


# Said like the join refusal (docs/party/version_check.md).
DIFFERS = {
    'build': 'bbport build differs (theirs {b}, yours {a}): install the same bbport release',
    'eboot': 'another game version or dump (theirs {b}, yours {a}): the port needs 1.09',
    'params': 'game params differ (theirs {b}, yours {a}): use the same game dump (1.09)',
    'patches': 'gameplay patches differ (theirs {b}, yours {a}): turn on the same patches (launcher Patches tab)',
    'mods': 'gameplay mods differ (theirs {b}, yours {a}): enable the same mods (launcher Mods tab)',
    'sites': 'the co-op hook site table differs (theirs {b}, yours {a}): use the same bbport build',
}


def compare(mine, theirs):
    """[text] for every part of the two fingerprints (dicts, prefixes allowed) that differs; [] when they match."""
    out = []
    for k in FIELDS:
        a, b = mine[k], theirs[k]
        n = min(len(a), len(b)) if k != 'build' else None
        same = a == b if n is None else a[:n] == b[:n]
        if not same:
            out.append(DIFFERS[k].format(a=a[:12] if k != 'build' else a, b=b[:12] if k != 'build' else b))
    return out


# ---- the checks ----------------------------------------------------------------------------------------------------

def check_game(game, problem=None, explain=None):
    """The 1.09 executable and the files (game_check.problem). A wrong eboot is the one failure that stops."""
    if not game:
        return check('game', WARN, 'no game folder given', 'pass --game GAME_DIR (the folder with eboot.bin)')
    if problem is None or explain is None:
        import game_check
        problem, explain = game_check.problem, game_check.explain
    try:
        found = problem(str(game))
    except Exception as e:  # unreadable folder
        return check('game', FAIL, f'the game folder cannot be read: {e}', 'check the folder and its permissions')
    if not found:
        return check('game', OK, 'Bloodborne 1.09, files intact')
    kind, title, version = found
    stops = kind in ('wrong_eboot', 'patched_eboot', 'unreadable')
    return check('game', FAIL if stops else WARN, explain(kind, title, version), 'see scripts/game_check.py')


def _enabled_patch_names(out_dir):
    names = []
    try:
        for line in (Path(out_dir) / 'party_patch_hash.txt').read_text(encoding='utf-8').splitlines():
            if line.startswith('patch '):
                names.append(line[6:].strip())
            elif line.startswith('# cosmetic '):
                names.append(line[11:].strip())
    except OSError:
        pass
    return names


def check_patches(out_dir, xml=None, report=None):
    """The enabled patches against the required co-op hook sites (patches.coop_site_report)."""
    xml = Path(xml) if xml else ROOT / 'patches/Bloodborne.xml'
    names = _enabled_patch_names(out_dir)
    if not names:
        return check('patches', SKIP, 'no patch list yet (out/party_patch_hash.txt is written when the game is prepared)')
    if report is None:
        import patches
        report = patches.coop_site_report
    try:
        hit = report(str(xml), names)
    except Exception as e:
        return check('patches', WARN, f'the patch check could not run: {e}')
    if not hit:
        return check('patches', OK, f'{len(names)} enabled patches leave the co-op hooks alone')
    text = '; '.join(f'"{n}" writes over {", ".join(sites)}' for n, sites in hit)
    return check('patches', WARN, f'a patch writes over a co-op hook: {text}',
                 'turn that patch off in the launcher Patches tab: the co-op feature named will not work with it on')


def check_save(user_dir, now=None, decode=None):
    """The party save (user\\savedata_party): present, readable, not caught mid-write; the newest backup's age."""
    if not user_dir:
        return check('save', SKIP, 'no user folder given (--user USER_DIR)')
    party = Path(user_dir) / 'savedata_party'
    if not party.is_dir() or not any(p.is_file() for p in party.rglob('*')):
        return check('save', WARN, 'there is no party save yet', 'it is made the first time you host or join; nothing to fix')
    tmp = [p for p in party.rglob('*.bbtmp')]
    if tmp:
        return check('save', WARN, f'a save write was interrupted ({tmp[0].name} is left over)',
                     'start the game once: it finishes or discards it. Restore a backup from user\\save_backups if the slot is lost')
    if decode is None:
        sys.path.insert(0, str(ROOT / 'tools/party'))
        import save_decode
        decode = save_decode.Save.read
    slots = sorted(p for p in party.rglob('userdata*') if p.is_file())
    if not slots:
        return check('save', WARN, 'the party save folder has no character slot', 'start a new party game')
    bad = []
    for p in slots:
        try:
            decode(str(p))
        except Exception as e:
            bad.append(f'{p.name} ({type(e).__name__})')
    if bad:
        return check('save', FAIL, f'a party save cannot be read: {", ".join(bad)}',
                     'do not start the party with it: restore user\\save_backups (README.txt there) or Undo last party session')
    now = time.time() if now is None else now
    backups = Path(user_dir) / 'save_backups'
    newest = max((p.stat().st_mtime for p in backups.rglob('*') if p.is_file()), default=None) if backups.is_dir() else None
    if newest is None:
        return check('save', WARN, f'{len(slots)} party save slot(s) read fine, but there is no backup yet',
                     'the game makes one before each party session')
    age = (now - newest) / 86400
    if age > BACKUP_MAX_AGE_DAYS:
        return check('save', WARN, f'{len(slots)} slot(s) read fine; the newest backup is {int(age)} days old',
                     'a party session makes a new one')
    return check('save', OK, f'{len(slots)} party save slot(s) read fine; newest backup {int(age)} day(s) old')


def check_network(port=9307, bind=None):
    """The party port can be bound on TCP and UDP (a host still running would hold it)."""
    problems = []
    for kind, label in ((socket.SOCK_STREAM, 'TCP'), (socket.SOCK_DGRAM, 'UDP')):
        s = socket.socket(socket.AF_INET, kind)
        try:
            (bind or (lambda sock, p: sock.bind(('0.0.0.0', p))))(s, port)
        except OSError as e:
            problems.append(f'{label} {port}: {e.strerror or e}')
        finally:
            s.close()
    if problems:
        return check('network', WARN, 'the party port is in use or blocked: ' + '; '.join(problems),
                     'close the other game or program using it, or set another port (BB_PARTY_PORT) on every PC')
    return check('network', OK, f'party port {port} can be opened (TCP and UDP)')


def run(game=None, user=None, out_dir=None, port=None, root=ROOT):
    out_dir = Path(out_dir) if out_dir else Path(root) / 'out'
    port = int(port or os.environ.get('BB_PARTY_PORT') or 9307)
    return {
        'fingerprint': fingerprint(game, out_dir, root) if game else fingerprint(None, out_dir, root, image_hash='none'),
        'checks': [check_game(game), check_patches(out_dir), check_save(user), check_network(port)],
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description='Co-op check: what is wrong with this PC for a party.')
    ap.add_argument('--game', default=os.environ.get('BB_GAME_DIR'))
    ap.add_argument('--user', default=os.environ.get('BB_USER_DIR'))
    ap.add_argument('--out', default=None, help='the out folder (default: <repo>/out)')
    ap.add_argument('--port', default=None)
    ap.add_argument('--json', action='store_true')
    ap.add_argument('--compare', metavar='LINE', help="another player's fingerprint line")
    a = ap.parse_args(argv)
    result = run(a.game, a.user, a.out, a.port)
    line = fingerprint_line(result['fingerprint'])
    differs = None
    if a.compare:
        theirs = parse_line(a.compare)
        if theirs is None:
            print('--compare: that is not a fingerprint line (copy the whole line, with the | marks)', file=sys.stderr)
            return 2
        differs = compare(result['fingerprint'], theirs)
    if a.json:
        out = {'fingerprint': result['fingerprint'], 'line': line, 'checks': result['checks']}
        if differs is not None:
            out['differs'] = differs
        print(json.dumps(out, indent=2))
    else:
        print(f'fingerprint: {line}')
        if differs is not None:
            print('same as theirs' if not differs else 'differs from theirs:')
            for d in differs:
                print('  - ' + d)
        for c in result['checks']:
            print(f"[{c['status'].upper():4}] {c['id']}: {c['what']}")
            if c['fix'] and c['status'] in (WARN, FAIL):
                print(f"       fix: {c['fix']}")
    stop = any(c['id'] == 'game' and c['status'] == FAIL for c in result['checks'])
    return 1 if stop else 0


if __name__ == '__main__':
    sys.exit(main())
