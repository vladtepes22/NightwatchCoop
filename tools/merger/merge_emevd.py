"""64-bit EVD. Resolve events by ID, constructors by a three-way merge of their instructions and other events' fixed
instruction slots by position."""
import struct
from collections import Counter, defaultdict
from difflib import SequenceMatcher

from common import MergeError

# Header field and stride in physical table order. Parameters precede linked
# files even when their original offsets coincide.
_TABLES = ((16, 48), (32, 32), (48, 1), (64, 32), (112, 1), (80, 32), (96, 8), (128, 1))
_NONE = 0xffffffff
# The events the game runs by itself at a map load: they only set things up and start the other events, whose order
# does not matter beyond what _Constructor checks. Any other event waits and reacts, and is not taken apart.
_CONSTRUCTORS = (0, 50)
_START = (2000, 0)  # slot, event ID, arguments
_LABEL = 1014
# Byte 0 of a skip is the number of lines after it that it passes over; byte 0 of a goto is N of its label 1014[N].
_SKIPS = {(1000, 1), (1000, 3), (1000, 5), (1003, 1), (1003, 3), (1003, 5), (1003, 7), (1003, 9), (1003, 11),
          (1003, 14), (1005, 1)}
_GOTOS = {(1000, 101), (1000, 103), (1000, 105), (1003, 12), (1003, 15), (1003, 101), (1003, 103), (1003, 105),
          (1003, 107), (1003, 109), (1005, 101)}


def _slice(data, pos, size):
    if pos < 0 or size < 0 or pos + size > len(data):
        raise MergeError("EVD reference outside its table")
    return data[pos:pos + size]


def read_events(data):
    if len(data) < 144 or data[:8] != b"EVD\0\0\xff\0\0" or struct.unpack_from("<I", data, 12)[0] != len(data):
        raise MergeError("unsupported EVD header or length")
    end = 144
    tables = []
    for field, stride in _TABLES:
        count, pos = struct.unpack_from("<QQ", data, field)
        if pos < end:
            raise MergeError("overlapping EVD tables")
        tables.append(_slice(data, pos, count * stride))
        end = pos + count * stride
    events, instructions, unknown, layers, args, params, linked, strings = tables
    if unknown or end != len(data):
        raise MergeError("unsupported EVD extra data")
    result = {}
    for key, count, first, n, start, flags in struct.iter_unpack("<6Q", events):
        if key in result or (count and first % 32) or (n and start % 32):
            raise MergeError("duplicate event or misaligned EVD table")
        lines = []
        raw = _slice(instructions, first, count * 32) if count else b""
        for bank, op, length, off, layer in struct.iter_unpack("<iiQqq", raw):
            if layer not in (-1, _NONE) and (layer < 0 or layer % 32 or layer >= len(layers)):
                raise MergeError("invalid event layer")
            layer = _NONE if layer == -1 else layer
            lines.append((bank, op, _slice(args, off, length) if length else b"", layer))
        bindings = _slice(params, start, n * 32) if n else b""
        for index, dest, source, width, pad in struct.iter_unpack("<QQQII", bindings):
            if index >= count or dest + width > len(lines[index][2]):
                raise MergeError("invalid event parameter target")
        result[key] = (flags, tuple(lines), bindings)
    return (data[:12], layers, linked, strings), result


def write_events(meta, events):
    prefix, layers, linked, strings = meta
    rows, instructions, args, params = (bytearray() for _ in range(4))
    for key, (flags, lines, bindings) in events.items():
        rows.extend(struct.pack("<6Q", key, len(lines), len(instructions) if lines else _NONE,
                                len(bindings) // 32, len(params) if bindings else _NONE, flags))
        for bank, op, payload, layer in lines:
            instructions.extend(struct.pack("<iiQqq", bank, op, len(payload), len(args) if payload else _NONE, layer))
            args.extend(payload)
        params.extend(bindings)
    args.extend(bytes(-len(args) % 16))
    out = bytearray(prefix + bytes(132))
    for (field, stride), table in zip(_TABLES, (rows, instructions, b"", layers, args, params, linked, strings)):
        struct.pack_into("<QQ", out, field, len(table) // stride, len(out))
        out.extend(table)
    struct.pack_into("<I", out, 12, len(out))
    return bytes(out)


class _Unsafe(Exception):
    """These constructors cannot be combined without changing what a line does: one mod's event is taken whole."""


class _Line:
    """A line of the combined event. `pos`: its index in every version that has it (0 = the game). `span`: the game's
    lines it stands for (first, end), an empty range for an added line."""
    __slots__ = ("line", "pos", "span")

    def __init__(self, line, pos, span):
        self.line, self.pos, self.span = line, pos, span


def _reads(line):
    """The condition group an instruction reads."""
    return line[2][2:3] if line[:2] in ((0, 0), (1000, 1), (1000, 101)) else b""


def _jumps(lines):
    """{index of a skip or goto: index of the first line it does not pass over}. An instruction that ends, restarts or
    holds up the event, or is unknown, has a reach this does not model: _Unsafe (no constructor of the game has one)."""
    out = {}
    for i, line in enumerate(lines):
        bank, op, args, _ = line
        if 0 in _reads(line) or bank < 1000 and args[:1] == b"\0":  # the main group: the event waits
            raise _Unsafe
        if (bank, op) in _SKIPS and args:
            out[i] = i + 1 + args[0]
        elif (bank, op) in _GOTOS and args:
            ends = [j for j, other in enumerate(lines) if other[:2] == (_LABEL, args[0])]
            if len(ends) != 1 or ends[0] < i:
                raise _Unsafe
            out[i] = ends[0]
        elif not (0 <= bank < 1000 and args or bank == _LABEL or bank > 2000
                  or (bank, op) == _START and len(args) >= 8):
            raise _Unsafe
    return out


def _align(base, lines):
    """A version against the game's lines: ({game index: its index} of the lines in their place, kept or edited under
    the same instruction; {game index: (first, end)} of the lines added before it; {first: (end, first, end)} of the
    game's ranges replaced by other instructions or deleted)."""
    place, added, replaced = {}, {}, {}
    for _, i, j, k, m in SequenceMatcher(None, base, lines, False).get_opcodes():
        if j - i == m - k and all(a[:2] == b[:2] for a, b in zip(base[i:j], lines[k:m])):
            place.update(zip(range(i, j), range(k, m)))
        elif i == j:
            added[i] = k, m
        else:
            replaced[i] = j, k, m
    return place, added, replaced


class _Constructor:
    """Three-way merge of a constructor's instruction list. versions[0] is the game's, the mods follow in merge order.
    Edits and insertions at different places all stay. `lost` collects (place, {version: what it did}, winner)."""

    def __init__(self, versions):
        self.versions = versions
        self.base = versions[0]
        self.jumps = [_jumps(lines) for lines in versions]
        self.parts = [_align(self.base, lines) for lines in versions]
        self.lost = []
        self.beaten = set()  # versions with an edit that lost to a later mod's
        self.out = []
        self._weave(self._edits())
        self._drop_twins()
        self._check()

    def _owners(self, entry):
        return {v for v, i in entry.pos.items() if self.versions[v][i] == entry.line}

    def _new(self, entry):
        return 0 not in entry.pos or entry.line != self.base[entry.pos[0]]

    def _edits(self):
        """{game index: line} of the edits in place. Lines a mod edited side by side belong together (a condition and
        the skip that reads it, a skip and its line); nothing hangs on a start call before it. Where two mods disagree,
        the later one's whole run counts."""
        runs = []
        for v, (place, _, _) in enumerate(self.parts):
            last = None
            for p in sorted(p for p, i in place.items() if self.versions[v][i] != self.base[p]):
                if last == p - 1 and self.base[last][:2] != _START:
                    runs[-1][1] = p + 1
                else:
                    runs.append([p, p + 1, {v}])
                last = p
        regions = []
        for first, end, who in sorted(runs, key=lambda run: run[:2]):
            if regions and first < regions[-1][1]:
                regions[-1][1] = max(end, regions[-1][1])
                regions[-1][2] |= who
            else:
                regions.append([first, end, who])
        out = {}
        for first, end, who in regions:
            if any(p not in self.parts[v][0] for v in who for p in range(first, end)):
                raise _Unsafe
            texts = {v: [self.versions[v][self.parts[v][0][p]] for p in range(first, end)] for v in who}
            clash = False
            for n, p in enumerate(range(first, end)):
                values = {texts[v][n] for v in who} - {self.base[p]}
                clash |= len(values) > 1
                out[p] = values.pop() if values else self.base[p]
            if clash:
                winner = max(who)
                out.update(zip(range(first, end), texts[winner]))
                place = "instruction %s (%s)" % (first if end == first + 1 else "%d-%d" % (first, end - 1), ", ".join(
                    "start call of event %d slot %d" % struct.unpack_from("<ii", line[2])[::-1] if line[:2] == _START
                    else "%d[%02d]" % line[:2] for line in self.base[first:end]))
                self.lost.append((place, dict.fromkeys(sorted(who), "edits"), winner))
                self.beaten |= who - {winner}
        return out

    def _weave(self, edits):
        p, end = 0, len(self.base)
        while True:
            self.out += self._added(p)
            if p == end:
                return
            who = [v for v, part in enumerate(self.parts) if p in part[2]]
            if not who:
                self.out.append(_Line(edits.get(p, self.base[p]), {v: part[0][p] for v, part in enumerate(self.parts)},
                                      (p, p + 1)))
                p += 1
                continue
            stop, k, m = self.parts[who[0]][2][p]
            body = self.versions[who[0]][k:m]
            for v, (place, added, replaced) in enumerate(self.parts):
                if v in who:
                    if replaced[p][0] != stop or self.versions[v][replaced[p][1]:replaced[p][2]] != body:
                        raise _Unsafe
                elif any(q not in place or self.versions[v][place[q]] != self.base[q] or q > p and q in added
                         for q in range(p, stop)):
                    raise _Unsafe
            self.out += [_Line(line, {v: self.parts[v][2][p][1] + n for v in who}, (p, stop))
                         for n, line in enumerate(body)]
            p = stop

    def _added(self, p):
        """The lines added before game line p: the mods' blocks in merge order, what they share once."""
        out = []
        for v, (_, added, _) in enumerate(self.parts):
            if p not in added:
                continue
            block = [_Line(self.versions[v][i], {v: i}, (p, p)) for i in range(*added[p])]
            joined = []
            for tag, i, j, k, m in SequenceMatcher(None, [e.line for e in out], [e.line for e in block],
                                                   False).get_opcodes():
                if tag == "equal":
                    for entry, same in zip(out[i:j], block[k:m]):
                        entry.pos.update(same.pos)
                    joined += out[i:j]
                else:
                    joined += out[i:j] + block[k:m]
            out = joined
        return out

    def _drop_twins(self):
        """Two mods start one (slot, event) or act on one target (first argument) with one instruction. The later mod's
        stays when neither depends on a condition and the other is a plain addition."""
        twins = defaultdict(list)
        for entry in self.out:
            if entry.line[0] >= 2000 and self._new(entry):
                twins[entry.line[:2], entry.line[2][:8 if entry.line[:2] == _START else 4]].append(entry)
        for (op, _), entries in twins.items():
            owners = [self._owners(entry) for entry in entries]
            if set.intersection(*owners):
                continue
            winner = max(set.union(*owners))
            kept = [entry.line for entry, who in zip(entries, owners) if winner in who]
            told = {}
            for entry, who in zip(entries, owners):
                if any(j < entry.pos[v] < end for v in who for j, end in self.jumps[v].items()):
                    raise _Unsafe
                if winner not in who:
                    if entry.span[0] != entry.span[1] or op != _START and entry.line not in kept:
                        raise _Unsafe
                    self.out.remove(entry)
                    if entry.line not in kept:
                        told.update(dict.fromkeys(who, entry.line))
            if told:
                told[winner] = kept[-1]
                slot, event = struct.unpack_from("<ii", kept[-1][2])
                self.lost.append(("start call of event %d slot %d" % (event, slot), {
                    v: "starts it with (%s)" % ", ".join(map(str, struct.unpack_from("<%di" % (len(line[2]) // 4 - 2),
                                                                                    line[2], 8)))
                    for v, line in sorted(told.items())}, winner))

    def _contexts(self, lines, seen):
        """What decides whether each line runs, as a number that is equal for equal reasons: the jumps that pass over
        it, the conditions those read, and what decides whether these run."""
        jumps = _jumps(lines)
        out, state = [], []
        for i, line in enumerate(lines):
            over = tuple(state[j] for j, end in jumps.items() if j < i < end)
            tests = tuple(state[j] for j in range(i) if _reads(line) and lines[j][0] < 1000
                          and lines[j][2][:1] == _reads(line))
            out.append(seen.setdefault(over, len(seen)))
            state.append(seen.setdefault((line, over, tests), len(seen)))
        return out

    def _check(self):
        """Every line runs for the reasons it has in the mods that changed them, or else in the game."""
        lines = tuple(entry.line for entry in self.out)
        seen = {}
        reasons = [self._contexts(version, seen) for version in self.versions]
        for entry, reason in zip(self.out, self._contexts(lines, seen)):
            had = {v: reasons[v][p] for v, p in entry.pos.items()}
            changed = {v: why for v, why in had.items() if why != had.get(0)}
            wanted = {why for v, why in changed.items() if 0 not in had or v not in self.beaten}
            if wanted != {reason} and (wanted or reason not in had.values()):
                raise _Unsafe
        for i, end in _jumps(lines).items():
            entry = self.out[i]
            if end > len(lines) and all(self.jumps[v][entry.pos[v]] <= len(self.versions[v])
                                        for v in self._owners(entry)):
                raise _Unsafe
        # No line may appear or vanish that every version has as often (two mods moved it).
        counts = [Counter(version) for version in self.versions]
        merged = Counter(lines)
        for line in {*merged, *self.base}:
            had = {count[line] for count in counts}
            if len(had) == 1 and merged[line] not in had:
                raise _Unsafe
        self.lines = lines


def _combine(key, original, changes, report):
    winner = changes[-1][1]
    if all(v == winner for _, v in changes):
        return winner
    if original and all(v and v[0] == original[0] and v[2] == original[2] for _, v in changes):
        lines = original[1]
        if key in _CONSTRUCTORS:
            if not original[2]:  # a parameter binding names its line by index
                try:
                    merged = _Constructor([lines] + [v[1] for _, v in changes])
                except _Unsafe:
                    pass
                else:
                    for place, did, wins in merged.lost:
                        report.conflict("event %d %s" % (key, place),
                                        [(changes[v - 1][0], text) for v, text in did.items()], changes[wins - 1][0])
                    return original[0], merged.lines, original[2]
        elif all(len(v[1]) == len(lines) for _, v in changes):
            slots = [[(m, v[1][i]) for m, v in changes if v[1][i] != old] for i, old in enumerate(lines)]
            clashes = [i for i, edits in enumerate(slots) if len({line for _, line in edits}) > 1]
            # Where the mods disagree and one put another instruction, its lines may have moved (one taken out, one
            # added): a line of the other mod would land in the wrong place, so the event is one mod's as a whole.
            if all(line[:2] == lines[i][:2] for i in clashes for _, line in slots[i]):
                for i in clashes:
                    report.conflict("event %d instruction %d" % (key, i), [(m, "edits") for m, _ in slots[i]],
                                    slots[i][-1][0])
                out = tuple(edits[-1][1] if edits else old for old, edits in zip(lines, slots))
                return original[0], out, original[2]
    report.conflict("event %d" % key, [(m, "changes" if v else "deletes") for m, v in changes], changes[-1][0])
    return winner


def _started(events):
    """The IDs of the events that a file's own start calls run."""
    return {struct.unpack_from("<i", line[2], 4)[0] for _, lines, _ in events.values() for line in lines
            if line[:2] == _START and len(line[2]) >= 8}


def merge_emevd(vanilla, mods, report):
    if vanilla is None:
        raise MergeError("no original event file")
    meta, base = read_events(vanilla)
    changes = defaultdict(list)
    starts = {}
    for mod, data in mods:
        header, events = read_events(data)
        starts[mod] = _started(events)
        if header != meta:
            raise MergeError("different EVD version, layers, links or strings")
        for key in dict.fromkeys((*base, *events)):
            if events.get(key) != base.get(key):
                changes[key].append((mod, events.get(key)))
    merged = base.copy()
    for key, edits in changes.items():
        event = _combine(key, base.get(key), edits, report)
        if event is None:
            del merged[key]
        else:
            merged[key] = event
    # One mod edits an event, another no longer starts it: the edit is in the file and never runs.
    for key in sorted(changes.keys() & merged.keys() & _started(base) - _started(merged)):
        edits = [(mod, "changes") for mod, event in changes[key] if event and key in starts[mod]]
        stops = [(mod, "does not start it") for mod, _ in mods if key not in starts[mod]]
        if edits and stops:
            report.conflict("event %d" % key, edits + stops, stops[-1][0])
    output = write_events(meta, merged)
    if read_events(output) != (meta, merged):
        raise MergeError("event read-back mismatch")
    return output, len(changes)
