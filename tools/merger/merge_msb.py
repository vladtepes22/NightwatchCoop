"""Merge map records while preserving the original index space and relative pointers."""
import struct

from common import MergeError


def _name(data, pos, stop):
    end = pos
    while end + 2 <= stop and data[end:end + 2] != b"\0\0":
        end += 2
    if end + 2 > stop:
        raise MergeError("unterminated MSB name")
    return data[pos:end].decode("utf-16-le")


def records(data):
    if data[:4] != b"MSB " or len(data) < 32:
        raise MergeError("invalid MSB header")
    at = 16
    result = {}
    while at:
        count, name = struct.unpack_from("<IQ", data, at + 4)
        if not count or not at + 16 + 8 * count <= name < len(data):
            raise MergeError("invalid MSB section")
        offsets = list(struct.unpack_from("<%dQ" % count, data, at + 16))
        following = offsets[-1]
        offsets[-1] = following or len(data)
        if offsets[0] <= name or offsets[-1] > len(data):
            raise MergeError("invalid MSB section bounds")
        section = _name(data, name, offsets[0])
        if section not in ("MODEL_PARAM_ST", "EVENT_PARAM_ST", "POINT_PARAM_ST", "PARTS_PARAM_ST"):
            raise MergeError("unsupported MSB section")
        for index, (pos, end) in enumerate(zip(offsets, offsets[1:])):
            field = 8 if section == "PARTS_PARAM_ST" else 0
            if end - pos < field + 8:
                raise MergeError("invalid MSB record bounds")
            target = pos + struct.unpack_from("<Q", data, pos + field)[0]
            # Names repeat in retail maps. Index and name must both agree.
            key = (section, index, _name(data, target, end))
            result[key] = (pos, end)
        at = following
    return result


def _fields(section, body):
    if section == "POINT_PARAM_ST" and len(body) >= 0x2c:
        return range(0x14, 0x2c, 4)  # XYZ position and rotation
    if section == "PARTS_PARAM_ST" and len(body) >= 0xc0 and struct.unpack_from("<I", body, 20)[0] == 2:
        offset, = struct.unpack_from("<Q", body, 0xb8)
        if 0xc0 <= offset <= len(body) - 0x1c:
            return [offset + i for i in (8, 12, 16, 24)]  # think, NPC, talk, character
    return ()


def merge_msb(vanilla, mods, report):
    if vanilla is None:
        raise MergeError("no original map")
    layout = records(vanilla)
    changes = {}
    for mod, data in mods:
        other = records(data)
        if list(other.items()) != list(layout.items()) or len(data) != len(vanilla):
            raise MergeError("MSB records added, removed, resized or reordered; indices may differ")
        cursor = 0
        for key, (start, end) in layout.items():
            if data[cursor:start] != vanilla[cursor:start]:
                raise MergeError("MSB section metadata differs")
            if data[start:end] != vanilla[start:end]:
                changes.setdefault(key, []).append((mod, data[start:end]))
            cursor = end
        if data[cursor:] != vanilla[cursor:]:
            raise MergeError("MSB trailer differs")
    output = bytearray(vanilla)
    for (section, index, name), edits in changes.items():
        start, end = layout[section, index, name]
        original = vanilla[start:end]
        fields = _fields(section, original)
        # Unknown properties are a single atomic record. Only combine individual
        # fields if all other bytes (including internal pointers) stayed intact.
        for _, body in edits:
            check = bytearray(body)
            for i in fields:
                check[i:i + 4] = original[i:i + 4]
            if check != original:
                fields = ()
                break
        for i in fields or (0,):
            stop = i + 4 if fields else len(original)
            values = [(m, b[i:stop]) for m, b in edits if b[i:stop] != original[i:stop]]
            if not values:
                continue
            if len({v for _, v in values}) > 1:
                report.conflict("%s[%d] %s +0x%x" % (section, index, name, i), [(m, "edits") for m, _ in values], values[-1][0])
            output[start + i:start + stop] = values[-1][1]
    result = bytes(output)
    if records(result) != layout:
        raise MergeError("map read-back mismatch")
    return result, len(changes)
