"""Lighting files (.gparam in param\\drawparam, loose and in the .gparambnd binders): read, write and merge per value.

Layout (all 128 files of the game write back byte-identical), little-endian, every block on a 4-byte boundary:

  header, 0x50 bytes: "filt" in UTF-16, version 3, 0, number of groups, a flag 0 / 1, then the offset of each block
    (some blocks have a count in front): offsets of the groups, groups, offsets of the params, params, values, ids,
    a block of unknown data (0, 68 or 96 bytes), id lists, their ids, 0, places of the comments, their offsets, comments
  group: number of params, place of their offsets, two names
  param: place of its values and of its ids, type byte, count byte, 0, two names; value N belongs to id N
  values: a vector takes 16 bytes whatever its length, a param's values start on a 4-byte boundary
  id list: a number (not the group's place in the file), and ids in the order somebody made them
  comments: per group one text per id, in the order of the params' ids

An id names a set: all values of one group with that id. The maps and cutscenes name sets by id, so ids never move. The
format has no time or variant beside the id."""
import struct

from common import MergeError, plural, show_float, show_text

MAGIC = "filt".encode("utf-16-le")
# Type: (struct format, bytes a value takes). 9 float, 12 and 14 vectors of 2 and 4 floats, 15 a byte colour.
TYPES = {2: ("<h", 2), 3: ("<i", 4), 5: ("<B", 1), 7: ("<I", 4), 9: ("<f", 4), 11: ("<B", 1), 12: ("<2f", 16),
         14: ("<4f", 16), 15: ("<4B", 4)}
FLOATS = (9, 12, 14)
# An editor that writes floats as text and back moves them by up to 6 steps of the last bit (measured on a released
# mod); its next larger change is over 1,000 steps.
ROUNDING = 8


def _name(data, at):
    end = at
    while data[end:end + 2] != b"\0\0":
        end += 2
        if end + 2 > len(data):
            raise MergeError("a name runs past the end")
    return data[at:end].decode("utf-16-le"), end + 2


def _numbered(ids):
    """[(id, how often it came before)]: the key of a value, also in a file that holds an id twice."""
    seen, out = {}, []
    for i in ids:
        out.append((i, seen.get(i, 0)))
        seen[i] = seen.get(i, 0) + 1
    return out


def read_gparam(data):
    """{'flag', 'block', 'groups': [{'names', 'params': [{'names', 'type', 'values': {key: bytes}}], 'comments':
    {key: text}}], 'lists': {key: ids}}; the order of a dict is the order in the file."""
    if len(data) < 0x50 or data[:8] != MAGIC:
        raise MergeError("not a lighting file")
    head = struct.unpack_from("<18i", data, 8)
    version, zero, count, flag, group_table, groups_at, param_table, params_at, values_at, ids_at, block_at, lists, \
        lists_at, list_ids_at, zero_2, comment_groups, comment_table, comments_at = head
    if version != 3 or zero or zero_2 or flag not in (0, 1) or group_table != 0x50:
        raise MergeError("an unknown version of the lighting format")
    if not 0x50 <= groups_at <= param_table <= params_at <= values_at <= ids_at <= block_at <= lists_at <= list_ids_at \
            <= comment_groups <= comment_table <= comments_at <= len(data) or count < 0 or lists < 0:
        raise MergeError("the blocks of the lighting file are out of order")
    starts = list(struct.unpack_from("<%di" % count, data, comment_groups)) + [comments_at - comment_table]
    groups = []
    for g, at in enumerate(struct.unpack_from("<%di" % count, data, group_table)):
        size, table = struct.unpack_from("<2i", data, groups_at + at)
        first, after = _name(data, groups_at + at + 8)
        params = []
        for offset in struct.unpack_from("<%di" % size, data, param_table + table):
            value_at, id_at, kind, number, rest = struct.unpack_from("<2i2BH", data, params_at + offset)
            if kind not in TYPES or rest:
                raise MergeError("a value of an unknown type (%d)" % kind)
            name, second = _name(data, params_at + offset + 12)
            width = TYPES[kind][1]
            if value_at < 0 or id_at < 0 or values_at + value_at + width * number > ids_at \
                    or ids_at + id_at + 4 * number > block_at:
                raise MergeError("values outside their block")
            keys = _numbered(struct.unpack_from("<%di" % number, data, ids_at + id_at))
            start = values_at + value_at
            params.append({"names": (name, _name(data, second)[0]), "type": kind,
                           "values": {k: data[start + i * width:start + (i + 1) * width] for i, k in enumerate(keys)}})
        keys = _rows(params)
        texts = [_name(data, comments_at + at)[0] for at in struct.unpack_from(
            "<%di" % ((starts[g + 1] - starts[g]) // 4), data, comment_table + starts[g])]
        if len(texts) > len(keys):
            raise MergeError("more comments than sets")
        texts += [""] * (len(keys) - len(texts))
        groups.append({"names": (first, _name(data, after)[0]), "params": params, "comments": dict(zip(keys, texts))})
    rows = [struct.unpack_from("<3i", data, lists_at + 12 * i) for i in range(lists)]
    return {"flag": flag, "block": data[block_at:lists_at], "groups": groups,
            "lists": dict(zip(_numbered(r[0] for r in rows),
                              (struct.unpack_from("<%di" % n, data, list_ids_at + at) for _, n, at in rows)))}


def _rows(params):
    """The keys of a group's sets: those of its longest param (every param of a group has the same in the game)."""
    return list(max((p["values"] for p in params), key=len, default=()))


def write_gparam(model):
    group_table, groups, param_table, params = bytearray(), bytearray(), bytearray(), bytearray()
    values, ids, lists, list_ids = bytearray(), bytearray(), bytearray(), bytearray()
    comment_groups, comment_table, comments = bytearray(), bytearray(), bytearray()

    def pad(blob):
        blob += b"\0" * (-len(blob) % 4)

    def names(blob, pair):
        for name in pair:
            blob += name.encode("utf-16-le") + b"\0\0"
        pad(blob)

    for group in model["groups"]:
        group_table += struct.pack("<i", len(groups))
        groups += struct.pack("<2i", len(group["params"]), len(param_table))
        names(groups, group["names"])
        for param in group["params"]:
            if len(param["values"]) > 255:
                raise MergeError("%s holds over 255 sets" % param["names"][0])
            pad(values)
            param_table += struct.pack("<i", len(params))
            params += struct.pack("<2i2BH", len(values), len(ids), param["type"], len(param["values"]), 0)
            names(params, param["names"])
            for (set_id, _), value in param["values"].items():
                values += value
                ids += struct.pack("<i", set_id)
        comment_groups += struct.pack("<i", len(comment_table))
        for text in group["comments"].values():
            comment_table += struct.pack("<i", len(comments))
            comments += text.encode("utf-16-le") + b"\0\0"
            pad(comments)
    for (number, _), listed in model["lists"].items():
        lists += struct.pack("<3i", number, len(listed), len(list_ids))
        list_ids += struct.pack("<%di" % len(listed), *listed)
    pad(values)
    out, places = bytearray(0x50), []
    for blob in (group_table, groups, param_table, params, values, ids, model["block"], lists, list_ids,
                 comment_groups, comment_table, comments):
        places.append(len(out))
        out += blob
    struct.pack_into("<8s18i", out, 0, MAGIC, 3, 0, len(model["groups"]), model["flag"], *places[:7],
                     len(model["lists"]), places[7], places[8], 0, *places[9:])
    return bytes(out)


def _steps(a, b):
    """How many steps of the last bit two float values are apart at most."""
    return max(abs(x - y) for x, y in zip(struct.unpack("<%dI" % (len(a) // 4), a),
                                          struct.unpack("<%dI" % (len(b) // 4), b)))


def _near(kind, a, b):
    """The same value, or one that differs only by an editor's rounding."""
    return a == b or a is not None and b is not None and kind in FLOATS and _steps(a, b) <= ROUNDING


def _show(kind, value):
    if value is None:
        return "leaves it out"
    numbers = struct.unpack_from(TYPES[kind][0], value)
    shown = [show_float(n) if kind in FLOATS else str(n) for n in numbers]
    return shown[0] if len(shown) == 1 else "(%s)" % ", ".join(shown)


def _fields(model):
    """What must agree before two files can merge: the groups and their params, by name and in order, and value sizes."""
    return [(g["names"], [(p["names"], TYPES[p["type"]][1]) for p in g["params"]]) for g in model["groups"]]


def _place(keys, new, follows):
    """`keys` with a mod's `new` ones: a sorted list stays sorted, else each goes behind the one it follows."""
    for key in new:
        if keys == sorted(keys):
            at = next((i for i, k in enumerate(keys) if k > key), len(keys))
        else:
            before = follows.get(key)
            at = keys.index(before) + 1 if before in keys else len(keys)
        keys.insert(at, key)


def _merge_keys(base, own_lists, keep):
    """The order of the keys in `keep`: the base's, then the new ones of each mod in merge order."""
    keys = [k for k in base if k in keep]
    for own in own_lists:
        _place(keys, [k for k in own if k in keep and k not in keys], dict(zip(own[1:], own)))
    return keys


class _Merge:
    def __init__(self, place, base, mods, report):
        self.place, self.base, self.mods, self.report = place, base, mods, report
        self.taken = 0

    def conflict(self, what, values, winner=None):
        self.report.conflict((self.place + " " + what).strip(), values, winner or values[-1][0])

    def info(self, text):
        self.report.info((self.place + ": " if self.place else "") + text)

    def unit(self, what, base, values, show):
        """One value 3-way; the later mod wins."""
        changed = [(mod, v) for mod, v in values if v != base]
        if len({v for _, v in changed}) > 1:
            self.conflict(what, [(mod, show(v)) for mod, v in changed])
        return changed[-1][1] if changed else base

    def group(self, g):
        base = self.base["groups"][g]
        own = [(mod, m["groups"][g]) for mod, m in self.mods]
        shown = base["names"][1].strip() or base["names"][0].strip()
        kinds = self.types(shown, base, own)
        old = {k for p in base["params"] for k in p["values"]}
        has = {mod: {k for p in group["params"] for k in p["values"]} for mod, group in own}
        gone, stays, whole = set(), set(), {}
        for key in sorted(old):
            removed = [mod for mod, _ in own if key not in has[mod]]
            if not removed:
                continue
            edited = [mod for mod, group in own if key in has[mod] and any(
                not _near(kinds[i], p["values"].get(key), base["params"][i]["values"].get(key))
                for i, p in enumerate(group["params"]))]
            acts = [(mod, "removes it" if mod in removed else "changes it") for mod, _ in own
                    if mod in removed or mod in edited]
            if edited:
                self.conflict("%s set %d" % (shown, key[0]), acts)
            (gone if acts[-1][0] in removed else stays).add(key)
        for key in sorted(set().union(*has.values()) - old):
            adders = [(mod, group) for mod, group in own if key in has[mod]]
            mod, last = adders[-1]
            whole[key] = mod
            apart = max(sum(not _near(kinds[i], p["values"].get(key), last["params"][i]["values"].get(key))
                            for i, p in enumerate(group["params"])) for _, group in adders)
            if apart:
                self.conflict("%s new set %d" % (shown, key[0]),
                              [(m, "adds it") for m, _ in adders[:-1]] + [(mod, "adds it with other values (%s)"
                                                                          % plural(apart, "value"))])
        params = [self.param(shown, i, kinds[i], base, own, gone, stays, whole)
                  for i in range(len(base["params"]))]
        comments = {}
        for key in _rows(params):
            before = base["comments"].get(key)
            texts = [(mod, group["comments"][key]) for mod, group in own if key in group["comments"]]
            changed = [(mod, t) for mod, t in texts if t != (before or "")]
            if len({t for _, t in changed}) > 1:
                self.info("%s set %d: the mods' notes for editors differ, %s is kept (%s; the game does not show them)"
                          % (shown, key[0], show_text(changed[-1][1]), changed[-1][0]))
            comments[key] = changed[-1][1] if changed else before or ""
        return {"names": base["names"], "params": params, "comments": comments}

    def types(self, shown, base, own):
        """The type of each param. A mod may correct the type byte alone (a float the game calls a whole number); a
        type that comes with other values cannot take another mod's values of the old type."""
        kinds = []
        for i, param in enumerate(base["params"]):
            kind = self.unit("%s %s type" % (shown, param["names"][0]), param["type"],
                             [(mod, group["params"][i]["type"]) for mod, group in own], str)
            versions = [(group["params"][i]["type"], group["params"][i]["values"]) for _, group in own]
            if kind != param["type"] and any(t != param["type"] and v != param["values"] for t, v in versions) \
                    and any(t != kind and v != param["values"] for t, v in versions):
                raise MergeError("the mods store %s as different types" % param["names"][0])
            kinds.append(kind)
        return kinds

    def param(self, shown, i, kind, base_group, own, gone, stays, whole):
        base = base_group["params"][i]["values"]
        versions = [(mod, group["params"][i]["values"]) for mod, group in own]
        final = {}
        for key in dict.fromkeys(k for values in [base] + [v for _, v in versions] for k in values):
            old = base.get(key)
            if key in gone:
                self.taken += 1
                continue
            if key in whole:
                value = dict(versions)[whole[key]].get(key)
            else:
                # A removal of the whole set that lost to an edit, and an editor's rounding beside an edit, do not count.
                has = [(mod, v.get(key)) for mod, v in versions
                       if not (key in stays and not any(key in p["values"] for p in dict(own)[mod]["params"]))]
                changed = [(mod, v) for mod, v in has if v != old]
                edits = [(mod, v) for mod, v in changed if not _near(kind, v, old)]
                if any(not _near(kind, v, edits[-1][1]) for _, v in edits):
                    self.conflict("%s set %d %s" % (shown, key[0], base_group["params"][i]["names"][0].strip()),
                                  [(mod, _show(kind, v)) for mod, v in edits])
                value = (edits or changed or [(None, old)])[-1][1]
            self.taken += value != old
            if value is not None:
                final[key] = value
        order = _merge_keys(list(base), [list(v) for _, v in versions], final)
        return {"names": base_group["params"][i]["names"], "type": kind, "values": {k: final[k] for k in order}}

    def lists(self):
        base = self.base["lists"]
        own = [m["lists"] for _, m in self.mods if m["lists"] != base]
        if not own:
            return base
        if all(o == own[-1] for o in own):
            return own[-1]
        out = {}
        for key in sorted(set(base).union(*own)):
            old, versions = base.get(key), [o.get(key, ()) for o in own]
            changed = [v for v in versions if v != (old or ())]
            if not changed:
                ids = old
            elif all(v == changed[-1] for v in changed):
                ids = changed[-1]
            else:
                keep = set(old or ()).union(*changed) - {i for i in old or () for v in changed if i not in v}
                ids = tuple(dict.fromkeys(i for v in [old or ()] + changed for i in v if i in keep))
            if ids or any(key in o for o in own) and key in base:
                out[key] = ids
        return out


def merge_gparam(place, vanilla, mods, report):
    """`vanilla`: the game's lighting file or None; `mods`: [(mod, bytes)]. Returns (bytes, values taken from mods)."""
    parsed = [(mod, read_gparam(data)) for mod, data in mods]
    if vanilla is not None:
        base = read_gparam(vanilla)
    else:
        last = parsed[-1][1]
        base = {"flag": last["flag"], "block": last["block"], "lists": {}, "groups": [
            {"names": g["names"], "comments": {}, "params": [dict(p, values={}) for p in g["params"]]}
            for g in last["groups"]]}
    fields = _fields(base)
    for mod, model in parsed:
        if _fields(model) != fields:
            raise MergeError("%s's file has other groups or fields than %s" %
                             (mod, "the game's" if vanilla is not None else "the other mod's"))
    merge = _Merge(place, base, parsed, report)
    merged = {"flag": merge.unit("header flag", base["flag"], [(mod, m["flag"]) for mod, m in parsed], str),
              "block": merge.unit("block behind the ids", base["block"], [(mod, m["block"]) for mod, m in parsed],
                                  lambda b: "%d bytes" % len(b)),
              "groups": [merge.group(g) for g in range(len(base["groups"]))], "lists": merge.lists()}
    data = write_gparam(merged)
    back = read_gparam(data)
    if back != merged or write_gparam(back) != data:
        raise MergeError("the merged lighting file does not read back the same")
    return data, merge.taken
