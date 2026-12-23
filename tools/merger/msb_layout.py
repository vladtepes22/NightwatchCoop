"""Map files (MSB, 64-bit, version 3): every record as named fields, and the exact way back to bytes.

A file is a 16-byte header and four chained lists (models, events, regions, parts): version, count + 1, name offset, one
offset per record, offset of the next list. Those offsets are absolute; every pointer inside a record is relative to it,
so a record can move without a change. A record names others by their number in a list, or by their number among the
records of one type. The tables below say where every such number is (REFS), and that the rest is plain data. All 2,709
maps of the game read with these tables and write back byte-identical; README.md, "How a map merges", has the evidence.
"""
import struct

from common import MergeError

MODEL, EVENT, REGION, PART = "model", "event", "region", "part"
SECTIONS = (("MODEL_PARAM_ST", MODEL), ("EVENT_PARAM_ST", EVENT), ("POINT_PARAM_ST", REGION), ("PARTS_PARAM_ST", PART))
VERSION = 3
HEAD = {MODEL: 0x28, EVENT: 0x28, REGION: 0x50, PART: 0xd0}
TYPE_AT = {MODEL: 8, EVENT: 0xc, REGION: 0x10, PART: 0x14}
# The record's own number: its place among the records of its type; a region's: its place in the whole list.
ID_AT = {MODEL: 0xc, EVENT: 0x10, REGION: 0xc, PART: 0x18}
OTHER = -1  # models, events and parts of no type (the editor's leftovers): always last, their own number is free
STRINGS = {MODEL: (("name", 0), ("source file", 0x10)), EVENT: (("name", 0),), REGION: (("name", 0),),
           PART: (("comment", 0), ("name", 8), ("source file", 0x20))}
INSTANCES_AT = 0x18  # model: the number of parts that use it
SHORT_STRINGS = 0x38  # a part's three strings take at least this + 4 bytes; longer ones are padded to 8

COLLISION, ENVIRONMENT, PATROL = 5, 11, 14
MODEL_TYPES = (0, 1, 2, 3, 4, 5, 6, OTHER)
SHAPE_SIZE = {0: 0, 1: 4, 2: 4, 3: 8, 4: 8, 5: 12}  # region: point, circle, sphere, cylinder, rectangle, box


def _refs(block, offset, code, count, label, target):
    return (block, offset, code, count, label, target)


def _raw(block, offset, code, label, count=1):
    return (block, offset, code, count, label, None)


def _zero(block, offset, size):
    return (block, offset, "x", size, None, None)


# Fields: (block, offset in it, struct code, count, label, target list). A block is named by the place of its pointer in
# the head (0 = the head itself). Target: (list, type or None = the number counts the whole list).
_PART_LIST, _REGION_LIST, _MODEL_LIST = (PART, None), (REGION, None), (MODEL, None)
_EVENT_COMMON = [_raw(0, 8, "i", "number"), _zero(0, 0x14, 4),
                 _refs(0x18, 0, "i", 1, "part", _PART_LIST), _refs(0x18, 4, "i", 1, "region", _REGION_LIST),
                 _raw(0x18, 8, "i", "entity id"), _raw(0x18, 0xc, "b", "map states", 4)]
_EVENT_DATA = {
    1: (8, [_raw(0x20, 0, "i", "sound type"), _raw(0x20, 4, "i", "sound id")]),
    2: (8, [_raw(0x20, 0, "i", "effect id"), _raw(0x20, 4, "i", "start disabled")]),
    4: (80, [_zero(0x20, 0, 8), _refs(0x20, 8, "i", 1, "treasure part", _PART_LIST), _zero(0x20, 0xc, 4)]
        + [_raw(0x20, 0x10 + 4 * i, "i", "item lot %d%s" % (i // 2 + 1, "b" if i % 2 else "")) for i in range(10)]
        + [_raw(0x20, 0x38, "i", "action button"), _raw(0x20, 0x3c, "i", "pick-up animation"),
           _raw(0x20, 0x40, "b", "in chest"), _raw(0x20, 0x41, "b", "start disabled"),
           _raw(0x20, 0x42, "h", "treasure number"), _raw(0x20, 0x44, "i", "second lot flag"),
           _raw(0x20, 0x48, "i", "+0x48"), _zero(0x20, 0x4c, 4)]),
    5: (256, [_raw(0x20, 0, "b", "alive limit"), _raw(0x20, 1, "b", "generator type"), _raw(0x20, 2, "h", "spawn limit"),
              _raw(0x20, 4, "h", "batch minimum"), _raw(0x20, 6, "h", "batch maximum"),
              _raw(0x20, 8, "f", "shortest wait"), _raw(0x20, 0xc, "f", "longest wait"),
              _raw(0x20, 0x10, "b", "first spawns", 4), _zero(0x20, 0x14, 0x1c),
              _refs(0x20, 0x30, "i", 8, "spawn regions", _REGION_LIST),
              _refs(0x20, 0x50, "i", 32, "spawned parts", _PART_LIST), _zero(0x20, 0xd0, 0x30)]),
    6: (8, [_raw(0x20, 0, "h", "message id"), _raw(0x20, 2, "h", "+0x2"), _raw(0x20, 4, "b", "hidden"),
            _zero(0x20, 5, 3)]),
    7: (24, [_raw(0x20, 0, "i", "object action id"), _refs(0x20, 4, "i", 1, "object", _PART_LIST),
             _raw(0x20, 8, "i", "object action row"), _raw(0x20, 0xc, "b", "state"), _zero(0x20, 0xd, 3),
             _raw(0x20, 0x10, "i", "event flag"), _zero(0x20, 0x14, 4)]),
    8: (16, [_refs(0x20, 0, "i", 1, "spawn region", _REGION_LIST), _zero(0x20, 4, 12)]),
    9: (16, [_raw(0x20, 0, "f", "map offset", 4)]),
    10: (16, [_refs(0x20, 0, "i", 1, "navmesh region", _REGION_LIST), _zero(0x20, 4, 12)]),
    11: (32, [_raw(0x20, 0, "i", "+0x0")] + [_raw(0x20, 4 * i, "f", "+0x%x" % (4 * i)) for i in range(1, 6)]
         + [_zero(0x20, 0x18, 8)]),
    13: (16, [_raw(0x20, 0, "i", "effect id"), _refs(0x20, 4, "i", 1, "wind region", _REGION_LIST),
              _raw(0x20, 8, "f", "+0x8"), _zero(0x20, 0xc, 4)]),
    14: (80, [_raw(0x20, 0, "i", "patrol type"), _zero(0x20, 4, 12),
              _refs(0x20, 0x10, "h", 32, "patrol points", _REGION_LIST)]),
    15: (16, [_zero(0x20, 0, 16)]),
    16: (144, [_raw(0x20, 0, "i", "platoon script"), _raw(0x20, 4, "i", "state"), _zero(0x20, 8, 8),
               _refs(0x20, 0x10, "i", 32, "platoon parts", _PART_LIST)]),
    17: (16, [_raw(0x20, 0, "i", "play region"), _refs(0x20, 4, "h", 4, "spawn regions", _REGION_LIST),
              _zero(0x20, 0xc, 4)]),
    OTHER: (0, []),
}
_REGION_COMMON = [_zero(0, 8, 4), _raw(0, 0x14, "f", "position", 3), _raw(0, 0x20, "f", "rotation", 3), _zero(0, 0x2c, 4),
                  _zero(0x30, 0, 2), _zero(0x38, 0, 2), _raw(0x48, 0, "i", "entity id")]
_PART_COMMON = [_raw(0, 0x10, "i", "instance"), _refs(0, 0x1c, "i", 1, "model", _MODEL_LIST),
                _raw(0, 0x28, "f", "position", 3), _raw(0, 0x34, "f", "rotation", 3), _raw(0, 0x40, "f", "scale", 3),
                _raw(0, 0x4c, "I", "draw groups", 8), _raw(0, 0x6c, "I", "display groups", 8),
                _raw(0, 0x8c, "I", "backread groups", 8), _zero(0, 0xac, 4),
                _raw(0xb0, 0, "i", "entity id"), _raw(0xb0, 4, "i", "resident effect"), _zero(0xb0, 8, 4),
                _raw(0xb0, 0xc, "b", "lantern id"), _raw(0xb0, 0xd, "b", "LOD id"), _raw(0xb0, 0xe, "b", "shadow flags"),
                _raw(0xb0, 0xf, "b", "+0xf")]
_LIGHTING = [_raw(0xc0, 0, "i", "light set"), _raw(0xc0, 4, "i", "fog"), _raw(0xc0, 8, "i", "light scattering"),
             _raw(0xc0, 0xc, "i", "environment map"), _zero(0xc0, 0x10, 16)]
_SCENE = [_raw(0xc8, 4 * i, "i", "scene setting %d" % (i + 1)) for i in range(6)] + [
    _zero(0xc8, 0x18, 0x24), _raw(0xc8, 0x3c, "b", "scene events", 4), _raw(0xc8, 0x40, "f", "scene fade"),
    _zero(0xc8, 0x44, 12)]
_OBJECT = (32, [_zero(0xb8, 0, 8), _refs(0xb8, 8, "i", 1, "collision", _PART_LIST), _raw(0xb8, 0xc, "b", "break term"),
                _raw(0xb8, 0xd, "b", "net sync type"), _raw(0xb8, 0xe, "b", "collision filter"),
                _raw(0xb8, 0xf, "b", "main structure"), _raw(0xb8, 0x10, "h", "animations", 4),
                _raw(0xb8, 0x18, "i", "break object id"), _raw(0xb8, 0x1c, "i", "+0x1c")] + _LIGHTING)
_ENEMY = (64, [_zero(0xb8, 0, 8), _raw(0xb8, 8, "i", "think id"), _raw(0xb8, 0xc, "i", "NPC id"),
               _raw(0xb8, 0x10, "i", "talk id"), _raw(0xb8, 0x14, "b", "patrol type"), _raw(0xb8, 0x15, "b", "+0x15"),
               _raw(0xb8, 0x16, "h", "platoon id"), _raw(0xb8, 0x18, "i", "character id"),
               _refs(0xb8, 0x1c, "i", 1, "collision", _PART_LIST),
               _refs(0xb8, 0x20, "h", 1, "patrol", (EVENT, PATROL)), _zero(0xb8, 0x22, 6),
               _refs(0xb8, 0x28, "h", 8, "move points", _REGION_LIST), _raw(0xb8, 0x38, "i", "first animation"),
               _raw(0xb8, 0x3c, "i", "damage animation")] + _LIGHTING)
_PART_DATA = {
    0: (8, [_zero(0xb8, 0, 8)] + _LIGHTING),
    1: _OBJECT, 9: _OBJECT, 2: _ENEMY, 10: _ENEMY,
    4: (16, [_zero(0xb8, 0, 16)]),
    # "light map spot" is -1 but for one test map, where it is 0 with one Environment event in the file: LIKELY a number
    # among those. Unproven, so a map with a value and other Environment events than the game's does not merge.
    5: (24, [_raw(0xb8, 0, "b", "hit filter"), _raw(0xb8, 1, "b", "sound space"), _raw(0xb8, 2, "h", "light map spot"),
             _raw(0xb8, 4, "f", "reflection height"), _raw(0xb8, 8, "h", "map name"), _raw(0xb8, 0xa, "b", "start disabled"),
             _raw(0xb8, 0xb, "b", "visibility"), _raw(0xb8, 0xc, "i", "lamp entity"), _raw(0xb8, 0x10, "i", "play region"),
             _raw(0xb8, 0x14, "h", "camera row 1"), _raw(0xb8, 0x16, "h", "camera row 2")] + _LIGHTING + _SCENE),
    8: (8, [_zero(0xb8, 0, 8)]),
    # The collision a connect collision belongs to is numbered among the Collision parts, not in the whole list.
    11: (16, [_refs(0xb8, 0, "i", 1, "collision", (PART, COLLISION)), _raw(0xb8, 4, "b", "connected map", 4),
              _zero(0xb8, 8, 8)]),
    OTHER: (0, []),
}
DIRECT = (0x30, 0x38, 0x48, 0xb0)  # blocks that follow the piece before them; the others start on 8 bytes
_POINTERS = {MODEL: (), EVENT: (0x18, 0x20), REGION: (0x30, 0x38, 0x40, 0x48), PART: (0xb0, 0xb8, 0xc0, 0xc8)}


def _table(kind, type_):
    """(fields, {block: size}) of a record type; None for a type the game's maps do not hold."""
    if kind == MODEL:
        return ([_zero(0, 0x1c, 12)], {}) if type_ in MODEL_TYPES else None
    if kind == EVENT:
        size, fields = _EVENT_DATA.get(type_, (None, None))
        return None if fields is None else (_EVENT_COMMON + fields, {0x18: 16, 0x20: size})
    if kind == REGION:
        size = SHAPE_SIZE.get(type_)
        shape = [_raw(0x40, 0, "f", "size", size // 4)] if size else []
        return None if size is None else (_REGION_COMMON + shape, {0x30: 2, 0x38: 2, 0x40: size, 0x48: 4})
    size, fields = _PART_DATA.get(type_, (None, None))
    if fields is None:
        return None
    lit = 32 if any(f[0] == 0xc0 for f in fields) else 0
    return _PART_COMMON + fields, {0xb0: 16, 0xb8: size, 0xc0: lit, 0xc8: 80 if type_ == COLLISION else 0}


class Layout:
    """How one record type is read and written."""

    def __init__(self, kind, type_):
        self.kind, self.type = kind, type_
        fields, self.sizes = _table(kind, type_)
        self.fields = []  # (label, block, offset, struct, target)
        self.zeros = []
        for block, offset, code, count, label, target in fields:
            if code == "x":
                self.zeros.append((block, offset, bytes(count)))
            else:
                self.fields.append((label, block, offset, struct.Struct("<%d%s" % (count, code)), target))
        self.targets = {label: target for label, _, _, _, target in self.fields if target}
        self.codes = {label: code for _, _, code, _, label, _ in fields if label}


_LAYOUTS = {}


def layout(kind, type_):
    """The Layout of a record type, or None when the game has no such type."""
    key = kind, type_
    if key not in _LAYOUTS:
        _LAYOUTS[key] = Layout(kind, type_) if _table(kind, type_) else None
    return _LAYOUTS[key]


class Record:
    """One record. `values`: {field label: tuple}, strings as str; `body`: its bytes as read (None when built by a
    merge). A record this module does not know in full has no values (`why` says what): it can only stay as it is."""
    __slots__ = ("kind", "type", "values", "body", "why")

    def __init__(self, kind, type_, values, body=None, why=None):
        self.kind, self.type, self.values, self.body, self.why = kind, type_, values, body, why

    @property
    def name(self):
        return self.values["name"] if self.values else "?"


def _text(data, pos):
    end = pos
    while data[end:end + 2] != b"\0\0":
        end += 2
        if end + 2 > len(data):
            raise MergeError("unterminated MSB name")
    return data[pos:end].decode("utf-16-le")


def _pad(out, align):
    out += bytes(-len(out) % align)


def write_record(record, own_id, instances=0):
    """The record's bytes. References are written as the numbers `values` holds."""
    how = layout(record.kind, record.type)
    out = bytearray(HEAD[record.kind])
    for label, at in STRINGS[record.kind]:
        struct.pack_into("<q", out, at, len(out))
        out += record.values[label].encode("utf-16-le") + b"\0\0"
    places = {0: 0}
    if record.kind == PART and len(out) - HEAD[PART] <= SHORT_STRINGS:
        out += bytes(SHORT_STRINGS + 4 - (len(out) - HEAD[PART]))
    elif record.kind != MODEL:
        _pad(out, 4 if record.kind == REGION else 8)
    for block in _POINTERS[record.kind]:
        size = how.sizes[block]
        if not size:
            continue
        if block not in DIRECT and (block, record.type) != (0xb8, 0):
            _pad(out, 8)
        struct.pack_into("<q", out, block, len(out))
        places[block] = len(out)
        out += bytes(size)
        if block in (0x30, 0x38):
            _pad(out, 4 if block == 0x30 else 8)
    _pad(out, 8)
    struct.pack_into("<i", out, TYPE_AT[record.kind], record.type)
    struct.pack_into("<i", out, ID_AT[record.kind], own_id)
    if record.kind == MODEL:
        struct.pack_into("<i", out, INSTANCES_AT, instances)
    for label, block, offset, form, _ in how.fields:
        form.pack_into(out, places[block] + offset, *record.values[label])
    return bytes(out)


def _read_record(kind, body):
    """(record, its own number, a model's instance count)."""
    if len(body) < HEAD[kind]:
        raise MergeError("invalid MSB record bounds")
    type_, = struct.unpack_from("<i", body, TYPE_AT[kind])
    own_id, = struct.unpack_from("<i", body, ID_AT[kind])
    instances = struct.unpack_from("<i", body, INSTANCES_AT)[0] if kind == MODEL else 0
    how = layout(kind, type_)
    if how is None:
        return Record(kind, type_, None, body, "%s type %d is not known" % (kind, type_)), own_id, instances
    values, places, end = {}, {0: 0}, len(body)
    for label, at in STRINGS[kind]:
        values[label] = _text(body, struct.unpack_from("<Q", body, at)[0])
    for block in _POINTERS[kind]:
        place, = struct.unpack_from("<Q", body, block)
        size = how.sizes[block]
        if bool(place) != bool(size) or place and not HEAD[kind] <= place <= end - size:
            return Record(kind, type_, None, body, "%s type %d has an unknown layout" % (kind, type_)), own_id, instances
        places[block] = place
    for block, offset, blank in how.zeros:
        at = places[block] + offset
        if body[at:at + len(blank)] != blank:
            return Record(kind, type_, None, body, "%s type %d holds an unknown value" % (kind, type_)), own_id, instances
    for label, block, offset, form, _ in how.fields:
        values[label] = form.unpack_from(body, places[block] + offset)
    record = Record(kind, type_, values, body)
    if write_record(record, own_id, instances) != body:
        # An editor may pad or order the pieces in its own way; a byte outside every piece is unknown data.
        rest = bytearray(body)
        for block, place in places.items():
            size = how.sizes[block] if block else HEAD[kind]
            rest[place:place + size] = bytes(size)
        for label, at in STRINGS[kind]:
            place, size = struct.unpack_from("<Q", body, at)[0], 2 * len(values[label])
            rest[place:place + size] = bytes(size)
        if any(rest):
            record = Record(kind, type_, None, body, "%s type %d has an unknown layout" % (kind, type_))
    return record, own_id, instances


def model_of(body):
    """A part record's model number; the head is the same for every part type."""
    return struct.unpack_from("<i", body, 0x1c)[0]


class Map:
    """A parsed map: header (16 bytes), lists {kind: [Record]}, ids {kind: [own number]}, instances [per model]."""

    def __init__(self, header, lists, ids, instances):
        self.header, self.lists, self.ids, self.instances = header, lists, ids, instances
        self._numbers = {}

    def targets(self, target):
        """The record numbers a reference of this kind counts: [index in the list]."""
        if target not in self._numbers:
            kind, type_ = target
            self._numbers[target] = [i for i, r in enumerate(self.lists[kind]) if type_ is None or r.type == type_]
        return self._numbers[target]

    def unknown(self):
        """Why this map has a record that is not known in full, or None."""
        return next((r.why for records in self.lists.values() for r in records if r.values is None), None)


def read_map(data):
    if data[:4] != b"MSB " or len(data) < 32:
        raise MergeError("invalid MSB header")
    lists, ids, instances = {}, {}, []
    at = 16
    for title, kind in SECTIONS:
        if not 16 <= at <= len(data) - 16:
            raise MergeError("MSB list %s is missing" % title)
        version, count, name = struct.unpack_from("<iiQ", data, at)
        if version != VERSION or count < 1 or not at + 16 + 8 * count <= name < len(data):
            raise MergeError("invalid MSB section")
        offsets = list(struct.unpack_from("<%dQ" % count, data, at + 16))
        if _text(data, name) != title:
            raise MergeError("unsupported MSB section")
        following = offsets[-1]
        offsets[-1] = following or len(data)
        if offsets[0] <= name or offsets[-1] > len(data) or any(a >= b for a, b in zip(offsets, offsets[1:])):
            raise MergeError("invalid MSB section bounds")
        records = []
        ids[kind] = []
        for pos, end in zip(offsets, offsets[1:]):
            record, own_id, uses = _read_record(kind, data[pos:end])
            records.append(record)
            ids[kind].append(own_id)
            if kind == MODEL:
                instances.append(uses)
        lists[kind] = records
        at = following
    if at:
        raise MergeError("unsupported MSB section")
    return Map(data[:16], lists, ids, instances)


def write_map(header, bodies):
    """The file of record bodies, `bodies`: {kind: [bytes]}."""
    out = bytearray(header)
    for title, kind in SECTIONS:
        at, records = len(out), bodies[kind]
        name = at + 16 + 8 * (len(records) + 1)
        out += struct.pack("<iiQ", VERSION, len(records) + 1, name) + bytes(8 * (len(records) + 1))
        out += title.encode("utf-16-le") + b"\0\0"
        _pad(out, 8)
        offsets = []
        for body in records:
            offsets.append(len(out))
            out += body
        offsets.append(0 if kind == PART else len(out))
        struct.pack_into("<%dQ" % len(offsets), out, at + 16, *offsets)
    return bytes(out)
