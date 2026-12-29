"""Three-way merge of Havok behaviour objects and animation registrations."""
from bisect import bisect_left
from collections import Counter, defaultdict, deque
from dataclasses import dataclass, replace
import struct

from common import MergeError
from havok import Packfile, require


GAME_ROOM = 8192     # clips the game has room for in the player's graph; it leaves out the rest without a word
CLIP_LIMIT = 16384   # the same in Nightwatch 0.3.0 and later (weapon_clip_groups.cpp)


def _only_names_added(base, pack):
    """Whether `pack` is the game's file with a longer animation list and nothing else changed. The list is written
    by hand here, so any other edit would be lost. Mods keep the game's data in place and put the longer list and its
    strings behind it (or into free room), so everything up to the game's length has to match but the list itself."""
    size = len(base.data.data)
    if (pack.objects != base.objects or pack.cls != base.cls or len(pack.data.data) < size
            or pack.data.tables[1] != base.data.tables[1]
            or any(a.data != b.data for a, b in zip(base.sections, pack.sections) if a is not base.data)):
        return False
    _, field, target, count, *_ = base.animation_names()
    _, own_field, own_target, own_count, *_ = pack.animation_names()
    slots = {field, *range(target, target + 8 * count, 8), *range(own_target, own_target + 8 * own_count, 8)}

    def rest(p):
        data = bytearray(p.data.data[:size])
        data[field + 8:field + 16] = bytes(8)  # the list's length and capacity
        return data, {s: t for s, t in p.local.items() if s < size and s not in slots}
    return own_field == field and rest(pack) == rest(base)


def _registrations(label, base, versions, report):
    obj, _, _, _, _, names, values = base.animation_names()
    additions = {}
    for mod, pack in versions:
        other, _, _, _, _, keys, paths = pack.animation_names()
        require(base.cls[obj] == pack.cls[other] and paths[:len(values)] == values,
                "animation list is not an extension of the game's list")
        if not _only_names_added(base, pack):
            raise MergeError("%s changes more than the animation list" % mod)
        for key, path in zip(keys[len(names):], paths[len(values):]):
            if key in additions and additions[key][1] != path:
                report.conflict(label + " " + key, [additions[key], (mod, path)], mod)
            additions[key] = mod, path
    extra = [path for _, path in additions.values()]
    base.append_anim_values(extra)
    result = base.serialize()
    require(Packfile(result).animation_names()[-1] == values + extra, "animation list verification failed")
    return result, len(extra)


@dataclass
class Node:
    cls: str
    body: bytes
    local: dict     # field -> relative offset, or a relocated string
    links: dict     # field -> object key
    arrays: dict    # field -> ordered tuple of object keys


def _identify(base, pack):
    """Match original objects in order. A binding's member path isn't a node name.
    A mod may add several objects of one name: the second and later ones are numbered in file order.
    Identify anonymous children by the named root and pointer path that own them."""
    ids = {}
    seen = Counter()
    index = 0
    for obj in pack.objects:
        cls = pack.cls[obj]
        name = pack.name(obj)
        if index < len(base.objects):
            original = base.objects[index]
            if (cls, name) == (base.cls[original], base.name(original)):
                ids[obj] = original
                index += 1
                continue
        if name and cls.endswith(("Generator", "Modifier", "TransitionEffect", "StateInfo", "StateMachine")):
            seen[cls, name] += 1
            ids[obj] = (cls, name) if seen[cls, name] == 1 else (cls, name, seen[cls, name])
    require(index == len(base.objects), "original graph objects removed, renamed or reordered")
    pending = deque(o for o in ids if isinstance(ids[o], tuple))
    while pending:
        obj = pending.popleft()
        for p in _range(pack.global_sources, obj, pack.ends[obj]):
            target = pack.global_[p][1]
            if target not in ids:
                ids[target] = (*ids[obj], p - obj, pack.cls[target])
                pending.append(target)
    require(len(ids) == len(pack.objects), "cannot identify unowned Havok children")
    require(len(set(ids.values())) == len(ids), "ambiguous duplicate Havok node names")
    return ids


def _range(offsets, start, end):
    return offsets[bisect_left(offsets, start):bisect_left(offsets, end)]


def _nodes(base, pack):
    require(pack.objects and all(o % 16 == 0 for o in pack.objects),
            "expected aligned graph objects")
    require(pack.sections[pack.ci].data == base.sections[base.ci].data
            and pack.di == base.di and pack.ci == base.ci and pack.objects[0] == 0
            and not pack.data.tail and pack.raw[24:40] == base.raw[24:40],
            "incompatible Havok sections or root")
    require(all(sc == pack.di and t in pack.cls for sc, t in pack.global_.values()),
            "unsupported graph reference")
    ids = _identify(base, pack)
    raw = pack.data.data
    # Array storage can be anywhere, including after an unrelated virtual object.
    # Remove its fixups from the object's own fields before relocating it.
    slots = set()
    arrays = defaultdict(dict)
    for obj in pack.objects:
        for field, t, size, flags in pack.pointer_arrays(obj):
            offsets = range(t, t + 8 * size, 8)
            slots.update(offsets)
            arrays[obj][field - obj] = tuple(ids[pack.global_[p][1]] for p in offsets)
    # A previous merge puts its relocated storage after the final object.
    # Exclude it from that object's bytes when merging the result again.
    last = pack.objects[-1]
    tail = min((t for p, t in pack.local.items() if p < last < t), default=len(raw))
    nodes = {}
    for obj in pack.objects:
        key = ids[obj]
        end = min(pack.ends[obj], tail)
        if (key == base.objects[-1] and pack.cls[obj] == "hkbBehaviorGraphStringData"
                and end > obj + base.ends[key] - key):
            # Some editors insert allocated arrays between the original
            # string table and newly created objects.
            limit = obj + base.ends[key] - key
            # A name a mod adds may end past the game's length.
            for p in _range(pack.local_sources, obj, limit):
                if obj <= pack.local[p] < end:
                    limit = max(limit, raw.index(0, pack.local[p]) + 1)
            require(limit <= end and not _range(pack.local_sources, limit, end),
                    "unknown extra fields in graph string table")
            end = limit
        if not isinstance(key, tuple):
            # A longer child list kept inside the object makes it longer: that room is storage, not an edit.
            limit = obj + base.ends[key] - key
            # Not when another list inside the object is longer too: its last values may be zeros.
            longer = any(field not in arrays[obj] and obj <= pack.local[obj + field] < end
                         and raw[obj + field + 8:obj + field + 12] != base.data.data[key + field + 8:key + field + 12]
                         for field in (p - obj for p in _range(pack.local_sources, obj, limit)))
            if (end > limit and not longer and not any(raw[limit:end]) and not _range(pack.local_sources, limit, end)
                    and slots.issuperset(_range(pack.global_sources, limit, end))):
                end = limit
        body = bytearray(raw[obj:end])
        local = {}
        for p in _range(pack.local_sources, obj, end):
            field = p - obj
            target = pack.local[p]
            if field in arrays[obj]:
                # Capacity and size vary even when the elements are identical.
                flags, = struct.unpack_from("<I", body, field + 12)
                struct.pack_into("<II", body, field + 8, 0, flags & 0xc0000000)
            elif obj <= target < end:
                local[field] = target - obj
            else:
                stop = raw.find(0, target)
                require(field in (0x38, 0x60) and stop > target and raw[target:stop].isascii(),
                        "unsupported external graph storage")
                local[field] = bytes(raw[target:stop + 1])
        links = {p - obj: ids[pack.global_[p][1]] for p in _range(pack.global_sources, obj, end)
                 if p not in slots}
        nodes[key] = Node(pack.cls[obj], bytes(body), local, links, arrays[obj])
    return nodes


def _new_children(original, node, name):
    """{field: children `node` adds} when it only adds children to `original`, else None. `name(key)`: an object's name."""
    if replace(node, arrays=original.arrays) != original or node.arrays.keys() != original.arrays.keys():
        return None
    out = {}
    for field, items in original.arrays.items():
        own = node.arrays[field]
        if own[:len(items)] == items:
            out[field] = own[len(items):]
            continue
        # The game looks for a clip in this class by the start of its name (a157_041000) and falls back to the first
        # child, so a new clip between the game's may go behind them unless it is the first or hides one of them.
        if original.cls != "CustomManualSelectorGenerator" or own[:1] != items[:1]:
            return None
        rest, added = iter(own), []
        for item in items:
            for child in rest:
                if child == item:
                    break
                added.append(child)
            else:
                return None
        if {name(k)[:11] for k in added} & {name(k)[:11] for k in items}:
            return None
        out[field] = (*added, *rest)
    return out


def _combine(label, original, versions, report, name):
    edits = defaultdict(list)
    for mod, nodes in versions:
        for key, node in nodes.items():
            if node != original.get(key):
                edits[key].append((mod, node))
    result = original.copy()
    for key, changes in edits.items():
        winner, last = changes[-1]
        added = [_new_children(original[key], n, name) for _, n in changes] if key in original else [None]
        if None not in added:
            arrays = {}
            for field, start in original[key].arrays.items():
                # Preserve repeated slots within one mod, but take shared additions once.
                merged = list(start)
                seen = Counter()
                for children in added:
                    used = Counter()
                    for target in children[field]:
                        used[target] += 1
                        if used[target] > seen[target]:
                            merged.append(target)
                    seen |= used
                arrays[field] = tuple(merged)
            result[key] = replace(original[key], arrays=arrays)
        else:
            if any(n != last for _, n in changes):
                report.conflict("%s %s %s" % (label, last.cls, key),
                                [(m, "edits object") for m, _ in changes], winner)
            result[key] = last
    # Drop children of superseded edits that no retained object references.
    pending = deque(original)
    keep = set(original)
    while pending:
        node = result[pending.popleft()]
        children = list(node.links.values())
        for items in node.arrays.values():
            children.extend(items)
        for target in children:
            if target not in keep:
                pending.append(target)
                keep.add(target)
    return {k: v for k, v in result.items() if k in keep}


def _write(base, nodes):
    """Lay out all objects first so forward references and cycles resolve in one pass."""
    classes = {base.cls[o]: t for o, sc, t in base.data.tables[2] if sc == base.ci}
    section = base.data
    section.data = bytearray()
    offsets = {k: base.allocate(n.body) for k, n in nodes.items()}
    local, links, virtual = [], [], []
    for key, node in nodes.items():
        obj = offsets[key]
        virtual.append((obj, base.ci, classes[node.cls]))
        for field, t in node.local.items():
            local.append((obj + field, obj + t if isinstance(t, int) else base.allocate(t)))
        for field, target in node.links.items():
            links.append((obj + field, base.di, offsets[target]))
        for field, targets in node.arrays.items():
            size = len(targets)
            pos = base.allocate(bytes(8 * size))
            local.append((obj + field, pos))
            flags, = struct.unpack_from("<I", node.body, field + 12)
            struct.pack_into("<II", section.data, obj + field + 8, size, flags | size)
            links.extend((pos + i * 8, base.di, offsets[t]) for i, t in enumerate(targets))
    section.tables = [sorted(local), sorted(links), virtual]
    base.validate()
    data = base.serialize()
    check = Packfile(data)
    require(check.data.tables == section.tables and check.data.data == section.data,
            "graph read-back failed")
    require(_nodes(Packfile(base.raw), check) == nodes, "graph object or child changed during relocation")
    return data


def merge_hkx(label, vanilla, mods, report):
    if vanilla is None:
        raise MergeError("no game Havok file for comparison")
    base = Packfile(vanilla)
    versions = [(mod, Packfile(raw)) for mod, raw in mods]
    if "hkbBehaviorGraph" not in base.cls.values():
        return _registrations(label, base, versions, report)
    original = _nodes(base, base)
    nodes = _combine(label, original, [(m, _nodes(base, p)) for m, p in versions], report,
                     lambda key: key[1] if isinstance(key, tuple) else base.name(key))
    clips = sum(n.cls == "hkbClipGenerator" for n in nodes.values())
    if clips >= CLIP_LIMIT:
        raise MergeError("NOT MERGED: %d clips, requires fewer than %d" % (clips, CLIP_LIMIT))
    report.info("%s: %d clips, %d added objects" % (label, clips, len(nodes) - len(original)))
    if clips > GAME_ROOM:
        report.info("%s: NEEDS NIGHTWATCH: %d clips, and the game itself has room for %d (Nightwatch 0.3.0 or later: %d)" % (
            label, clips, GAME_ROOM, CLIP_LIMIT))
    return _write(base, nodes), sum(n != original.get(k) for k, n in nodes.items())
