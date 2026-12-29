"""Shared pieces of the mod merger: the randomizer's container module, the per-file report and value formatting."""
import concurrent.futures
import os
import struct
import sys
import zlib

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
# containers.py (DCX / BND4 / PARAM / FMG, byte-exact) is the randomizer's: imported, never changed from here. In the
# repo it sits in tools\randomizer; in a package the merger is <package>\merger\source and the randomizer
# <package>\randomizer\source.
for _candidate in (os.path.join(_HERE, "..", "randomizer"), os.path.join(_HERE, "..", "..", "randomizer", "source")):
    if os.path.isfile(os.path.join(_candidate, "containers.py")):
        _candidate = os.path.normpath(_candidate)
        if _candidate not in sys.path:
            sys.path.insert(1, _candidate)
        break

import containers  # noqa: E402  (after the path set-up above)


class MergeError(Exception):
    """A file of a mergeable type that cannot be merged after all (unreadable, unsupported variant): the caller falls
    back to the later mod's whole file and says why."""


STORED = 0  # for a file that is read again in the same merge
PACKED = 4  # the result: 1 to 5 % larger than the game's level 9, in a sixth of the time or less


CHUNK = 4 << 20


def _compress(payload, level):
    """One zlib stream. A large file is packed in chunks side by side (zlib runs outside Python's lock): each starts with
    the 32 KB before it as its dictionary and ends on a byte, so the chunks join into one ordinary stream."""
    if level == STORED or len(payload) < 2 * CHUNK:
        return zlib.compress(payload, level)
    view = memoryview(payload)

    def pack(at):
        packer = zlib.compressobj(level, zlib.DEFLATED, -15, zdict=view[max(0, at - 0x8000):at]) if at else \
            zlib.compressobj(level, zlib.DEFLATED, -15)
        return packer.compress(view[at:at + CHUNK]) + packer.flush(
            zlib.Z_FINISH if at + CHUNK >= len(view) else zlib.Z_SYNC_FLUSH)

    with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        return b"".join([b"\x78\x5e", *pool.map(pack, range(0, len(view), CHUNK)),
                         zlib.adler32(payload).to_bytes(4, "big")])


def dcx_write(payload, header, level=PACKED):
    packed = _compress(payload, level)
    head = bytearray(header)
    struct.pack_into(">II", head, 0x1c, len(payload), len(packed))
    return bytes(head) + packed


class Report:
    """The log lines of one game file, in the order they are found. Lines are collected per file so a file merged on
    another thread still writes its lines together and in a fixed order."""

    def __init__(self, label):
        self.label = label
        self.lines = []
        self.conflicts = 0
        self.lost = []  # (kind, name, mod, what is left of it) of behaviour names the result does not have (check_names.py)
        self.script = None  # the texts a behaviour script holds
        self.written = True  # False: nothing is left of the file, the result does not have it

    def conflict(self, place, values, winner):
        """`values`: [(mod, shown value)] of every mod that changed this place, in merge order."""
        shown = ", ".join("%s %s" % (mod, value) for mod, value in values)
        self.lines.append("CONFLICT %s %s: %s -> %s wins" % (self.label, place.strip(), shown, winner))
        self.conflicts += 1

    def not_merged(self, place, mods, winner, why):
        where = self.label + (" " + place.strip() if place and place.strip() else "")
        self.lines.append("NOT MERGED %s: %s -> %s wins (%s)" % (where, ", ".join(mods), winner, why))

    def info(self, text):
        self.lines.append("INFO %s: %s" % (self.label, text))


def show_text(text, limit=60):
    """An FMG text or a name in a log line: quoted, one line, cut at `limit` characters."""
    if text is None:
        return "(no text)"
    flat = text.replace("\r", "").replace("\n", "\\n")
    if len(flat) > limit:
        flat = flat[:limit - 3] + "..."
    return '"%s"' % flat


def show_float(value):
    text = "%.7g" % value
    return text if any(c in text for c in ".enia") else text + ".0"


def plural(count, word):
    return "%d %s%s" % (count, word, "" if count == 1 else "s")
