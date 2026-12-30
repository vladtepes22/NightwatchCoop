"""What the headless game runs share (smoke-game.py, smoke-coop.py, qa.py): the crash lines, a log reader that follows a
running game, and the warm cache that spares every run the work it would only repeat.

The warm cache (<artifacts>/warm-cache/<key>): what a start makes from the game's files and keeps in its data folder: the
prepared menu, mirror and effect files (engine-assets), the party tables (party_tables.txt) and the shader cache. A run's
data folder is new, so without it every run makes them again (about 25 s). The key is the engine's programs, the game folder
and the mods, so another build, game or mod never gets these files: its first run starts cold and fills its own entry. Inside
an entry the engine still checks everything by its own keys (the assets' hashes, the tables' input key, the shader cache's
identity). Files are copied, never linked: a run cannot change the entry it started from.
"""
import csv
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import time

from area_check import process_alive
from artifacts import MACHINE, artifact_root

# The engine's own fault / stop lines (probe.c, runtime_kernel.c), Vulkan errors and visy's common smoke
# negatives (smoke_party.py check_common: Session lost, boot stall); not the party's
# benign "host gone ... its crash restart" notice, nor the optional trace of a caught C++ exception
# ("C++ exception, thread N", BB_LOG_CXX_EXCEPTIONS from smoke-game.py; as tools/log_digest.py).
CRASH_RX = (r'(?i)(?:guest|host) fault|uncaught C\+\+ exception|VK_ERROR|STOP: guest raised|assertion failed|EXCEPTION_ACCESS|'
            r'fatal error|Session lost|\[WATCHDOG\] Boot stalled')

PROGRAMS = ('bb-start.exe', 'bb-engine-assets.exe', 'bb-probe.exe')
KEEP = 6  # entries: one per engine build, about 30 MB each


def listed_games():
    """[(pid, MB)] of every bb-probe.exe Windows lists."""
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq bb-probe.exe', '/FO', 'CSV', '/NH'],
                         capture_output=True, encoding='oem', errors='replace').stdout  # localized "no tasks" line
    return [(int(row[1]), int(re.sub(r'\D', '', row[4]) or 0) // 1024) for row in csv.reader(out.splitlines())
            if len(row) > 4 and row[0].lower() == 'bb-probe.exe']


def stuck_games(listed=listed_games, alive=process_alive, wait=time.sleep):
    """A plain sentence for every game that has exited but that Windows still lists: its last thread hangs in the kernel,
    nothing can end it, and it keeps its memory. A game on its way out is listed for some seconds too: only one
    that stays for 15 s is named."""
    for _ in range(30):
        gone = [(pid, mb) for pid, mb in listed() if not alive(pid)]
        if not gone:
            return []
        wait(0.5)
    return [f'A game that has exited is stuck (bb-probe.exe, pid {pid}): it cannot be ended and holds {mb / 1024:.1f} GB '
            'of memory until the PC is restarted.' for pid, mb in gone]


class LogFollower:
    """A growing log from `offset` on: poll() returns the whole lines written since the last call."""

    def __init__(self, path, offset=0):
        self.path, self.at, self.rest = Path(path), offset, b''

    def poll(self):
        try:
            with self.path.open('rb') as f:
                f.seek(self.at)
                data = f.read()
        except OSError:
            return ''
        self.at += len(data)
        whole, newline, self.rest = (self.rest + data).rpartition(b'\n')
        return (whole + newline).decode('utf-8', 'replace')


def tree_stamp(root):
    """Every file under `root` as 'path size mtime' lines ('' for None or no folder)."""
    if root is None:
        return ''
    root = Path(root)
    return '\n'.join(f'{p.relative_to(root).as_posix()} {p.stat().st_size} {p.stat().st_mtime_ns}'
                     for p in sorted(root.rglob('*')) if p.is_file()) if root.is_dir() else ''


def warm_key(out, probe, game, mods):
    """The entry for these programs (`out`: the engine's out folder; `probe`: the bb-probe.exe that runs), game and mods."""
    digest = hashlib.sha256()
    for path in [Path(out) / name for name in PROGRAMS[:2]] + [Path(probe)]:
        digest.update(hashlib.sha256(path.read_bytes()).digest() if path.exists() else b'none')
    game = Path(game)
    digest.update(str(game.resolve()).lower().encode())
    for name in ('eboot.bin', 'sce_sys/param.sfo'):
        path = game / name
        digest.update(f'{name} {path.stat().st_size} {path.stat().st_mtime_ns}'.encode() if path.exists() else b'none')
    digest.update(tree_stamp(mods).encode())
    return digest.hexdigest()[:24]


def warm_entry(key):
    """One cache for every run on the PC: BB_ARTIFACT_ROOT, a job's own evidence folder, would start each job cold."""
    return (MACHINE if MACHINE.is_dir() else artifact_root()) / 'warm-cache' / key


# What an entry holds -> where it lives under a run's data folder.
PARTS = {'engine-assets': 'engine-assets', 'party_tables.txt': 'user/party_tables.txt', 'cache': 'user/cache'}


def _copy(source, target):
    """`source` (a file or a folder) to `target`, whole or not at all."""
    part = target.with_name(f'{target.name}.{os.getpid()}.part')
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        if source.is_dir():
            shutil.copytree(source, part)
        else:
            shutil.copy2(source, part)
        os.rename(part, target)
        return True
    except OSError:  # another run was first, or the entry is being pruned: this start makes the part itself
        shutil.rmtree(part, ignore_errors=True) if part.is_dir() else part.unlink(missing_ok=True)
        return False


def warm_seed(entry, data):
    """Copies the entry's parts that `data` does not have yet; returns their names."""
    seeded = [name for name, where in PARTS.items()
              if (entry / name).exists() and not (data / where).exists() and _copy(entry / name, data / where)]
    if seeded:
        os.utime(entry)
    return seeded


def warm_keep(entry, data, parts):
    """Keeps `parts` of a run's data folder for the next runs, where the entry has none; returns their names."""
    kept = [name for name in parts
            if (data / PARTS[name]).exists() and not (entry / name).exists() and _copy(data / PARTS[name], entry / name)]
    if kept:
        entries = sorted((p for p in entry.parent.iterdir() if p.is_dir()), key=lambda p: p.stat().st_mtime, reverse=True)
        for old in entries[KEEP:]:
            shutil.rmtree(old, ignore_errors=True)
    return kept


def crash_lines(text):
    return [line.strip()[:200] for line in text.splitlines() if re.search(CRASH_RX, line)]
