"""The two AI script lists of a map's luabnd, merged entry by entry against the game's file.

.luagnl: the names of the globals in the map's scripts. 64-bit offsets ended by a 0, then the UTF-16 names.
.luainfo: the map's goals. "LUAI", int 1, int count, int 0, then per goal int id, int flags, 64-bit offset of its name,
64-bit offset of its logic interrupt's name (0 without one), then the UTF-16 names. Flags: byte 0 is 1 for a goal with
an interrupt function, byte 1 is 1 for the logic entry of an id. An id has at most one battle and one logic entry.
Both files end in zeros up to a multiple of 16 (some tools leave another number). Neither is sorted: the game's goals
stand in the order of its binder's scripts. That order is kept, and a new entry goes where merge_bnd puts a new inner
file: after the entry it follows in its mod, or at the end when that one is gone."""
import struct

from common import MergeError, show_text

HEAD, ROW = struct.Struct("<4s3i"), struct.Struct("<iI2q")


def _text(data, at, start):
    """(the UTF-16 text at `at`, the offset after its end). `start`: where the file's texts begin."""
    end = at
    while start <= at and end + 2 <= len(data):
        if data[end:end + 2] == b"\0\0":
            return data[at:end].decode("utf-16-le"), end + 2
        end += 2
    raise MergeError("a name lies outside the AI list")


def _check_tail(data, end):
    if any(data[end:]):
        raise MergeError("unknown data after the AI list's names")


def _pack(head, texts):
    """The file: `head` (its texts' offsets already counted from len(head)), the texts, zeros up to 16."""
    out = head + b"".join(texts)
    return out + bytes(-len(out) % 16)


def _encode(text):
    return text.encode("utf-16-le") + b"\0\0"


def read_names(data):
    """The names of a .luagnl, in file order."""
    offsets = []
    while True:
        offset, = struct.unpack_from("<q", data, 8 * len(offsets))
        if offset == 0:
            break
        offsets.append(offset)
    start = end = 8 * (len(offsets) + 1)
    names = []
    for offset in offsets:
        name, after = _text(data, offset, start)
        names.append(name)
        end = max(end, after)
    _check_tail(data, end)
    return names


def write_names(names):
    texts = [_encode(name) for name in names]
    offsets, at = [], 8 * (len(names) + 1)
    for text in texts:
        offsets.append(at)
        at += len(text)
    return _pack(struct.pack("<%dq" % (len(names) + 1), *offsets, 0), texts)


def read_goals(data):
    """The goals of a .luainfo, in file order: [(id, flags, name, logic interrupt's name)], None for no name."""
    magic, version, count, zero = HEAD.unpack_from(data)
    if (magic, version, zero) != (b"LUAI", 1, 0) or count < 0:
        raise MergeError("unsupported luainfo header")
    start = end = HEAD.size + ROW.size * count
    if start > len(data):
        raise MergeError("the luainfo is cut short")
    goals = []
    for i in range(count):
        goal, flags, *offsets = ROW.unpack_from(data, HEAD.size + ROW.size * i)
        names = [None, None]
        for k, offset in enumerate(offsets):
            if offset:
                names[k], after = _text(data, offset, start)
                end = max(end, after)
        goals.append((goal, flags, *names))
    _check_tail(data, end)
    return goals


def write_goals(goals):
    head, texts = bytearray(HEAD.pack(b"LUAI", 1, len(goals), 0)), []
    at = HEAD.size + ROW.size * len(goals)
    for goal, flags, *names in goals:
        offsets = [0, 0]
        for k, name in enumerate(names):
            if name is not None:
                texts.append(_encode(name))
                offsets[k] = at
                at += len(texts[-1])
        head += ROW.pack(goal, flags, *offsets)
    return _pack(bytes(head), texts)


def _merge(base, mods, resolve):
    """`base` {key: entry} in file order, `mods` [(mod, {key: entry})]. `resolve(key, [(mod, entry or None)])` gives the
    entry of a key that mods changed (None: deleted). Returns (the merged entries in order, keys changed)."""
    changed, anchors = {}, {}
    for mod, own in mods:
        previous = None
        for key, entry in own.items():
            if entry != base.get(key):
                changed.setdefault(key, []).append((mod, entry))
                if key not in base:
                    anchors.setdefault(key, previous)
            previous = key
        for key in base:
            if key not in own:
                changed.setdefault(key, []).append((mod, None))
    final = dict(base)
    final.update((key, resolve(key, values)) for key, values in changed.items())
    order = [key for key in base if final[key] is not None]
    kept = set(order)
    for key, anchor in anchors.items():
        if final[key] is not None:
            order.insert(order.index(anchor) + 1 if anchor in kept else len(order), key)
            kept.add(key)
    return [final[key] for key in order], len(changed)


def merge_luagnl(vanilla, mods):
    """`vanilla`: the game's file or None; `mods`: [(mod, bytes)] in merge order. A name is there or not, so nothing can
    conflict. A name a mod lists twice is kept once. Returns (bytes, names changed)."""
    base = {name: name for name in read_names(vanilla)} if vanilla is not None else {}
    own = [(mod, {name: name for name in read_names(data)}) for mod, data in mods]
    names, taken = _merge(base, own, lambda key, values: values[-1][1])
    result = write_names(names)
    if read_names(result) != names:
        raise MergeError("names changed during luagnl read-back")
    return result, taken


def _goal_key(goal):
    return goal[0], goal[1] >> 8


def _by_key(who, goals):
    out = {_goal_key(goal): goal for goal in goals}
    if len(out) != len(goals):
        raise MergeError("%s luainfo lists a goal twice" % who)
    return out


def _show_goal(goal):
    if goal is None:
        return "deletes it"
    _, flags, name, interrupt = goal
    shown = show_text(name)
    if flags not in (0, 1, 0x100):
        shown += " flags 0x%x" % flags
    if interrupt is not None:
        return "%s interrupt %s" % (shown, show_text(interrupt))
    return shown + (" with interrupt" if flags & 0xff else " without interrupt")


def merge_luainfo(label, vanilla, mods, report):
    """As merge_luagnl, one unit per goal entry: id, and battle or logic. Its flags and names stay together."""
    base = _by_key("the game's", read_goals(vanilla)) if vanilla is not None else {}
    own = [(mod, _by_key(mod + "'s", read_goals(data))) for mod, data in mods]

    def resolve(key, values):
        if len({goal for _, goal in values}) > 1:
            report.conflict("%s goal %d %s" % (label, key[0], "logic" if key[1] else "battle"),
                            [(mod, _show_goal(goal)) for mod, goal in values], values[-1][0])
        return values[-1][1]

    goals, taken = _merge(base, own, resolve)
    result = write_goals(goals)
    if read_goals(result) != goals:
        raise MergeError("goals changed during luainfo read-back")
    return result, taken
