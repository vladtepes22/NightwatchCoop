"""64-bit EVD. Resolve events by ID and fixed instruction slots by position."""
import struct
from collections import defaultdict

from common import MergeError

# Header field and stride in physical table order. Parameters precede linked
# files even when their original offsets coincide.
_TABLES = ((16, 48), (32, 32), (48, 1), (64, 32), (112, 1), (80, 32), (96, 8), (128, 1))
_NONE = 0xffffffff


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


def _initializers(lines, changes):
    """Keep insertions at their original anchors. Every old line must match,
    and each new (slot, event ID) pair must have exactly one definition."""
    existing = {line[2][:8] for line in lines if line[:2] == (2000, 0)}
    added = defaultdict(list)
    calls = {}
    for _, event in changes:
        pos = 0
        for line in event[1]:
            if pos < len(lines) and lines[pos] == line:
                pos += 1
                continue
            if line[:2] != (2000, 0) or len(line[2]) < 8:
                return None
            slot = line[2][:8]
            if slot in existing or slot in calls and calls[slot] != (pos, line):
                return None
            if slot not in calls:
                added[pos].append(line)
                calls[slot] = (pos, line)
        if pos != len(lines):
            return None
    out = []
    for pos, line in enumerate(lines):
        out.extend(added[pos])
        out.append(line)
    return tuple(out + added[len(lines)])


def _combine(key, original, changes, report):
    winner = changes[-1][1]
    if all(v == winner for _, v in changes):
        return winner
    if original and all(v and v[0] == original[0] and v[2] == original[2] for _, v in changes):
        lines = original[1]
        if key in (0, 50) and not original[2]:
            combined = _initializers(lines, changes)
            if combined is not None:
                return original[0], combined, original[2]
        if all(len(v[1]) == len(lines) for _, v in changes):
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


def merge_emevd(vanilla, mods, report):
    if vanilla is None:
        raise MergeError("no original event file")
    meta, base = read_events(vanilla)
    changes = defaultdict(list)
    for mod, data in mods:
        header, events = read_events(data)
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
    output = write_events(meta, merged)
    if read_events(output) != (meta, merged):
        raise MergeError("event read-back mismatch")
    return output, len(changes)
