"""Merge map files record by record: additions, deletions, renames and field edits of every mod.

Mods renumber a map's lists when they add or remove records, so nothing here compares numbers. Each mod's records are
paired with the game's (by name, then entity id, content and place), every reference is read as the record it names, the
merge works on those, and the new file gets fresh numbers. The game's records keep their order and new ones go behind the
last of their type, so a game record's number changes as little as it can (map\\breakobj numbers the Object parts).
"""
import re
from collections import Counter, defaultdict

from common import MergeError, show_float
from msb_layout import (ENVIRONMENT, EVENT, MODEL, OTHER, PART, REGION, Record, layout, model_of, read_map, write_map,
                        write_record)

KINDS = (MODEL, REGION, PART, EVENT)  # what a record names comes before it, but for a part's patrol
OBJECT, ENEMY, DUMMY_OBJECT, DUMMY_ENEMY, OBJECT_ACTION = 1, 2, 9, 10, 7
FAMILY = {DUMMY_OBJECT: OBJECT, DUMMY_ENEMY: ENEMY}  # a part and its switched-off twin
PLACED = (OBJECT, ENEMY, 4)  # a place tells these apart; many map pieces and collisions sit at the map's origin
SMALLEST_ENTITY = 1000  # the game gives small numbers to several records (wind areas: 1)
VECTORS = ("position", "rotation")
QUIET = ("comment", "source file", "instance")  # editor text and the number in the name: later wins without a line
# What goes with a record's place: the room it is loaded and drawn with, its route.
OF_PLACE = ("rotation", "size", "collision", "draw groups", "display groups", "backread groups", "patrol", "move points")
# Fields that belong to a part's model: with a new model they are one unit.
OF_MODEL = {ENEMY: ("think id", "NPC id", "character id", "first animation", "damage animation"),
            OBJECT: ("break term", "animations", "break object id", "+0x1c")}


def _family(record_type):
    return FAMILY.get(record_type, record_type)


def _entity(kind, type_, values):
    """The id scripts know the record by, or None."""
    if values is None or kind == MODEL:
        return None
    found = values["entity id"][0]
    if found < SMALLEST_ENTITY and kind == EVENT and type_ == OBJECT_ACTION:
        found = values["object action id"][0]
    return found if found >= SMALLEST_ENTITY else None


class Node:
    """One record of the merged map: the game's (`base`: its number there) or an added one."""

    def __init__(self, kind, type_, base=None):
        self.kind, self.type, self.base = kind, type_, base
        self.versions = {}  # side number -> (type, values with references as Nodes, body)
        self.values = self.body = None
        self.deleted = False
        self.lost = {}  # field label -> records a mod removed, and with them this record's references to them
        self.replaced = None  # the Node that stands for this one now
        self.reuses = None  # an added part: the game's part a mod made it of

    def now(self):
        node = self
        while node.replaced is not None:
            node = node.replaced
        return node

    def entity(self):
        return _entity(self.kind, self.type, self.values)

    @property
    def name(self):
        values = self.values or self.versions[min(self.versions)][1]
        return values["name"] if values else "%d" % self.base

    def __str__(self):
        return "%s %s" % (self.kind, self.name)


class Side:
    """The game's map (number 0) or a mod's."""

    def __init__(self, number, name, data):
        self.number, self.name, self.map = number, name, read_map(data)
        self.nodes = {}  # kind -> [Node] by record number
        self.reused = {}  # part number -> the game's part this mod made something else of

    def named(self, record, label, target, records):
        """What a reference field names, taken from `records` (this map's list of that kind); None for -1."""
        numbers = self.map.targets(target)
        for value in record.values[label]:
            if not -1 <= value < len(numbers):
                raise MergeError("%s's %s %s names a record its map does not have" % (self.name, record.kind, record.name))
        return tuple(None if value == -1 else records[numbers[value]] for value in record.values[label])

    def content(self, record, with_name=True):
        """Everything the record says, without numbers that depend on the lists."""
        out = [record.type, record.name if with_name else None]
        for label, _, _, _, target in layout(record.kind, record.type).fields:
            if target:
                named = self.named(record, label, target, self.map.lists[target[0]])
                out.append(tuple(r and (r.type, r.name) for r in named))
            elif label not in ("number", "instance"):
                out.append(record.values[label])
        return tuple(out)


def _place(record, side):
    """What a renamed part keeps: where it stands; for a map piece or collision its model too."""
    values, family = record.values, _family(record.type)
    place = family, values["position"], values["rotation"]
    if family in PLACED:
        return place
    model, = side.named(record, "model", (MODEL, None), side.map.lists[MODEL])
    return place + (values["scale"], model and model.name)


def _pair(game, side, kind):
    """[the game's record number or None] for each of the mod's records of this kind."""
    mine, theirs = game.map.lists[kind], side.map.lists[kind]
    out = [None] * len(theirs)
    left, rest = set(range(len(mine))), set(range(len(theirs)))

    def groups(key):
        found = defaultdict(lambda: ([], []))
        for records, numbers, place, owner in ((mine, left, 0, game), (theirs, rest, 1, side)):
            for i in sorted(numbers):
                value = key(records[i], owner)
                if value is not None:
                    found[value][place].append(i)
        return [pair for pair in found.values() if pair[0] and pair[1]]

    def take(pairs):
        for i, j in pairs:
            out[j] = i
            left.discard(i)
            rest.discard(j)

    def by_name(record, _):
        return (record.type if kind != REGION else 0, record.name)

    def by_entity(record, _):
        entity = _entity(kind, record.type, record.values)
        return entity and (_family(record.type) if kind == PART else record.type if kind == EVENT else 0, entity)

    for a, b in groups(by_name):
        if len(a) == len(b) == 1:
            take([(a[0], b[0])])
    # Names repeat in the game's maps: the entity id, then equal content, then the order tells such records apart.
    for key in (lambda r, o: by_entity(r, o) and by_name(r, o) + by_entity(r, o), lambda r, o: o.content(r), by_name):
        for a, b in groups(key):
            take(zip(a, b))
    if kind == MODEL:
        return out  # a model is its name
    if kind == PART:  # an enemy or object switched to its dummy type, or back
        for a, b in groups(lambda r, _: (_family(r.type), r.name) if _family(r.type) in (OBJECT, ENEMY) else None):
            if len(a) == len(b) == 1:
                take([(a[0], b[0])])
    # Renamed records: only where one record on each side fits.
    keys = [by_entity, lambda r, o: o.content(r, False)]
    if kind == PART:
        keys.append(_place)
    for key in keys:
        for a, b in groups(key):
            if len(a) == len(b) == 1:
                ids = {_entity(kind, r.type, r.values) for r in (mine[a[0]], theirs[b[0]])} - {None}
                if len(ids) < 2:
                    take([(a[0], b[0])])
    return out


def _split_reused(game, sides, pairs):
    """Mods build new enemies out of a part they can spare: another model, place and entity id under the old name. When
    another mod edits that same part (or reuses it for something else), the two are different things: the reused one
    counts as removed, and as a new part."""
    def person(side, record):
        labels = ("model", "entity id", "position", "rotation", "collision", "talk id") + OF_MODEL[_family(record.type)]
        return {label: side.named(record, label, target, side.map.lists[target[0]]) if target else record.values[label]
                for label, _, _, _, target in layout(PART, record.type).fields if label in labels}

    def names(value):
        return tuple(r and (r.type, r.name) if isinstance(r, Record) or r is None else r for r in value)

    edits = defaultdict(list)  # the game's record number -> [(side place, its record number, what it is reused for)]
    for at, side in enumerate(sides):
        for j, i in enumerate(pairs[at]):
            old, new = game.map.lists[PART][i] if i is not None else None, side.map.lists[PART][j]
            if old is None or old.type != new.type or _family(new.type) not in OF_MODEL or old.body == new.body:
                continue
            before, after = person(game, old), person(side, new)
            changed = {label for label in before if names(before[label]) != names(after[label])
                       and not _noise(label, before[label], after[label])}
            if changed:
                entity = _entity(PART, new.type, new.values)
                reused = {"model", "position"} <= changed and entity != _entity(PART, old.type, old.values)
                edits[i].append((at, j, reused and (entity, names(after["model"]), entity or after["position"])))
    for i, found in edits.items():
        if len({reused for _, _, reused in found}) > 1:
            for at, j, reused in found:
                if reused:
                    pairs[at][j] = None
                    sides[at].reused[j] = game.nodes[PART][i]


def _nodes(game, sides):
    """Fills every side's `nodes`; returns {kind: [Node]}, the game's first, then the added ones by mod."""
    unknown = next((why for side in [game] + sides for why in (side.map.unknown(),) if why), None)
    everything = {}
    for kind in KINDS:
        records = game.map.lists[kind]
        everything[kind] = game.nodes[kind] = [Node(kind, r.type, i) for i, r in enumerate(records)]
        everything[kind] = list(everything[kind])
        # A record this module does not know may hold numbers too: fine only while no number moves at all.
        listed = [[(r.type, r.name) for r in side.map.lists[kind]] for side in [game] + sides]
        if unknown and any(names != listed[0] for names in listed):
            raise MergeError("%s, and the mods renumber the map's records" % unknown)
        pairs = [list(range(len(records))) if unknown else _pair(game, side, kind) for side in sides]
        if kind == PART and not unknown:
            _split_reused(game, sides, pairs)
        for side, numbers in zip(sides, pairs):
            side.nodes[kind] = []
            for j, (record, i) in enumerate(zip(side.map.lists[kind], numbers)):
                if i is None:
                    everything[kind].append(Node(kind, record.type))
                    everything[kind][-1].reuses = side.reused.get(j) if kind == PART else None
                    side.nodes[kind].append(everything[kind][-1])
                else:
                    side.nodes[kind].append(game.nodes[kind][i])
    for side in sides:
        spots = [r for s in (game, side) for r in s.map.lists[PART]
                 if r.values and r.values.get("light map spot", (-1,))[0] >= 0]
        lights = [[n for n in s.nodes[EVENT] if n.type == ENVIRONMENT] for s in (game, side)]
        if spots and lights[0] != lights[1]:
            raise MergeError("the Environment events change, and what a collision's light map spot counts is not known")
    for side in [game] + sides:
        for kind in KINDS:
            for node, record in zip(side.nodes[kind], side.map.lists[kind]):
                node.versions[side.number] = (record.type, _resolved(side, record), record.body)
    return everything


def _resolved(side, record):
    """The record's values with each reference as a tuple of Nodes (None for -1)."""
    if record.values is None:
        return None
    values = dict(record.values)
    for label, target in layout(record.kind, record.type).targets.items():
        values[label] = side.named(record, label, target, side.nodes[target[0]])
    return values


# ---- the same record added by two mods ----

def _join_added(everything, names, report):
    """Two mods may add one and the same thing (a shared resource, or a new version of it): it becomes one record, the
    later mod's. Runs in the order of KINDS, so what a record names is joined before it."""
    for kind in KINDS:
        found = {}
        for node in everything[kind]:
            if node.base is not None:
                continue
            (number, (type_, values, _)), = node.versions.items()
            entity = _entity(kind, type_, values)
            key = _family(type_) if kind == PART else type_
            ways = [("name", key, values["name"])] if kind == MODEL else []
            if kind != MODEL:
                if entity:
                    ways.append(("entity", key, values["name"], entity))
                ways.append(("content", type_, entity) + tuple(
                    _now(v) for label, v in values.items() if label not in ("name", "number") + QUIET))
                if kind in (PART, REGION):
                    ways.append(("place", key, values["name"], values["position"]))
            earlier = None
            for way in ways:
                other = found.get(way)
                if other is None or number in other.versions:
                    continue
                last = other.versions[max(other.versions)]
                ids = {entity, _entity(kind, last[0], last[1])} - {None}
                if len(ids) < 2:
                    earlier = other
                    break
            if earlier is not None:
                earlier.versions[number] = node.versions[number]
                node.replaced = earlier
            for way in ways:
                found[way] = earlier or node
        everything[kind] = [n for n in everything[kind] if n.replaced is None]
    for kind in KINDS:
        for node in everything[kind]:
            if node.base is None:
                sides = sorted(node.versions)
                node.type, node.values, _ = node.versions[sides[-1]]
                differ = sorted({label for s in sides for label in _different(node.versions[s], node.versions[sides[-1]])})
                if differ:
                    report.conflict("new %s (%s)" % (node, ", ".join(differ)), [(names[s], "adds it") for s in sides],
                                    names[sides[-1]])


def _unreused(node, type_, values):
    """A game's record that named a part still does when a mod reuses that part: the mod did not edit this record."""
    old_type, old, _ = node.versions[0]
    for label in layout(node.kind, type_).targets if type_ == old_type else ():
        values[label] = tuple(a if b is not None and a is not None and b.reuses is a else b
                              for a, b in zip(old[label], values[label]))
    return values


def _different(one, other):
    if one[0] != other[0]:
        return ["type"]
    return [label for label, value in one[1].items()
            if label not in QUIET + ("number",) and _now(value) != _now(other[1].get(label))]


def _now(value):
    return tuple(v.now() if isinstance(v, Node) else v for v in value) if isinstance(value, tuple) else value


# ---- one of the game's records, changed by several mods ----

def _noise(label, old, new):
    """An editor's rounding, not an edit."""
    if isinstance(old, str) or not isinstance(old[0], float):
        return False
    for a, b in zip(old, new):
        gap = abs(a - b)
        if label == "rotation":
            gap = min(gap % 360, 360 - gap % 360)
        if not gap <= 1e-3:
            return False
    return True


def _lost(side, old, new):
    """The records a reference field no longer names only because this mod removed them; None when it changed otherwise."""
    if isinstance(old, str) or not any(isinstance(v, Node) for v in old):
        return None
    lost = {a for a, b in zip(old, new) if a is not b}
    same = all(a is b or b is None and side not in a.versions for a, b in zip(old, new))
    return lost if same and None not in lost else None


def _show(label, code, value):
    if isinstance(value, str):
        return value
    if any(isinstance(v, Node) or v is None for v in value):
        shown = ["none" if v is None else v.name for v in value]
    elif len(value) == 8 and code == "I":
        return "edits"
    else:
        shown = [show_float(v) if isinstance(v, float) else "%d" % v for v in value]
    while len(shown) > 1 and shown[-1] == "none":
        shown.pop()
    return " ".join(shown) if len(shown) <= 4 else "edits"


def _merge_fields(node, base, edits, names, report):
    """The record's values after the mods' `edits` [(side number, values)] of the game's `base` values."""
    result = dict(base)
    how = layout(node.kind, node.type)
    changed = {}  # label -> [(side number, value)]
    for label, old in base.items():
        found = [(s, values[label]) for s, values in edits if values[label] != old]
        lost = {s: _lost(s, old, value) for s, value in found}
        node.lost[label] = set().union(*(records for records in lost.values() if records))
        found = [(s, value) for s, value in found if not lost[s]]
        if len(found) > 1:
            found = [(s, v) for s, v in found if not _noise(label, old, v)] or found[-1:]
        if found:
            changed[label] = found
    units, seen = [], set()

    def together(title, labels):
        labels = [label for label in labels if label in base]
        units.append((title, labels))
        seen.update(labels)

    def clash(label):
        """Two mods give one axis different values. Edits of different axes are independent."""
        old, found = base[label], changed.get(label, ())
        return any(len({v[i] for _, v in found if v[i] != old[i]}) > 1 for i in range(len(old)))

    if "model" in changed:
        together("model", ("model", "name", "instance", "source file") + OF_MODEL.get(_family(node.type), ()))
    else:
        together("name", ("name", "instance"))
    if "position" in base and clash("position"):
        # Where two mods move it, it stands where the later one puts it: what goes with the other place is dropped.
        *movers, (_, final) = changed["position"]
        losers = [s for s, place in movers if place != final]
        for label in OF_PLACE:
            changed[label] = [(s, v) for s, v in changed.get(label, ()) if s not in losers]
    for label in base:
        if label not in seen:
            units.append((label, [label]))
    by_side = dict(edits)
    for title, labels in units:
        sides = sorted({s for label in labels for s, _ in changed.get(label, ())})
        if not sides:
            continue
        if title in VECTORS and not clash(title):
            value = list(base[title])
            for _, v in changed[title]:
                value = [new if new != old else kept for new, old, kept in zip(v, base[title], value)]
            result[title] = tuple(value)
            continue
        last = by_side[sides[-1]]
        differ = [label for label in labels if label not in QUIET and len({by_side[s][label] for s in sides}) > 1]
        for label in labels:
            result[label] = last[label]
        if differ:
            shown = []
            for s in sides:
                parts = [_show(label, how.codes.get(label), by_side[s][label]) for label in differ]
                shown.append((names[s], parts[0] if len(differ) == 1 else ", ".join(
                    "%s %s" % pair for pair in zip(differ, parts))))
            where = differ[0] if len(differ) == 1 else title
            report.conflict("%s %s %s" % (node.kind, base["name"], where), shown, names[sides[-1]])
    return result


def _merge_known(nodes, sides, names, report):
    """Settles every record of the game. Returns the number of records a mod changed or removed."""
    taken = 0
    for node in nodes:
        if node.base is None:
            continue
        type_, base, body = node.versions[0]
        present = [s for s in sides if s in node.versions]
        gone = [s for s in sides if s not in node.versions]
        if base is None or any(node.versions[s][1] is None for s in present):
            edits = [s for s in present if node.versions[s][2] != body]  # an unknown record: whole, and no number moved
        else:
            edits = [s for s in present if node.versions[s][0] != type_ or node.versions[s][1] != base]
        if gone and base is not None:  # against a deletion only a real edit counts
            edits = [s for s in edits if node.versions[s][0] != type_ or any(
                value != base[label] and label not in QUIET and not _noise(label, base[label], value)
                and not _lost(s, base[label], value)
                for label, value in node.versions[s][1].items())]
        taken += bool(gone or edits)
        node.values, node.body = base, None if base else body
        if edits:
            retyped = [s for s in edits if node.versions[s][0] != type_]
            if base is None or retyped:
                node.type, node.values, body = node.versions[edits[-1]]
                node.body = None if node.values else body
                if any(_different_whole(node.versions[s], node.versions[edits[-1]]) for s in edits):
                    what = ("shape" if node.kind == REGION else "type") if retyped else "record"
                    report.conflict("%s %s" % (node, what), [(names[s], "edits") for s in edits], names[edits[-1]])
            else:
                node.values = _merge_fields(node, base, [(s, node.versions[s][1]) for s in edits], names, report)
        if gone:
            node.deleted = not edits or gone[-1] > edits[-1]
            if edits:
                order = sorted(gone + edits)
                what = {s: "deletes it" if s in gone else "changes it" for s in order}
                for other in (n for n in nodes if n.reuses is node):
                    what.update({s: "reuses it for entity id %d" % values["entity id"]
                                 for s, (_, values, _) in other.versions.items()})
                report.conflict("%s %s" % (node.kind, base["name"]), [(names[s], what[s]) for s in order], names[order[-1]])
    for node in nodes:
        if node.reuses is not None and node.reuses.deleted:
            node.reuses.replaced = node  # what named the game's part names the new one, as in that mod's own map
    return taken


def _different_whole(one, other):
    return one[0] != other[0] or (one[1] != other[1] if one[1] is not None else one[2] != other[2])


def _drop_removed(everything):
    """A reference goes with the record a mod removed, unless that record stayed after all."""
    for nodes in everything.values():
        for node in nodes:
            for label, records in node.lost.items():
                if any(record.deleted for record in records):
                    node.values = dict(node.values, **{label: tuple(
                        None if value in records and value.deleted else value for value in node.values[label])})


# ---- clashes between records ----

def _settle_entities(everything, names, report):
    """Scripts reach a record by its entity id. Two mods that give one id to different things: the later mod's keeps it."""
    for kind in (EVENT, REGION, PART):
        claims = defaultdict(list)
        for node in everything[kind]:
            entity = None if node.deleted else node.entity()
            if entity is None or node.base is not None and _entity(kind, *node.versions[0][:2]) == entity:
                continue
            owners = [s for s, (type_, values, _) in node.versions.items() if _entity(kind, type_, values) == entity]
            if owners:
                claims[entity].append((max(owners), node))
        for entity, found in claims.items():
            last, winner = max(found, key=lambda claim: claim[0])
            for side, node in found:
                shared = winner.versions.get(side)
                if side == last or shared and _entity(kind, *shared[:2]) == entity:
                    continue  # one mod may give an id to two records itself (an object and its dummy)
                if node.base is None:
                    report.conflict("entity id %d" % entity, [(names[side], "adds %s with it (left out)" % node),
                                                              (names[last], "uses it for %s" % winner)], names[last])
                    node.deleted = True
                    if _family(node.type) == _family(winner.type):
                        node.replaced = winner
                else:
                    label = "entity id" if node.values["entity id"][0] == entity else "object action id"
                    report.conflict("entity id %d" % entity, [(names[side], "gives it to %s" % node),
                                                              (names[last], "uses it for %s" % winner)], names[last])
                    node.values = dict(node.values, **{label: node.versions[0][1][label]})


def _references(node):
    if node.values is not None:
        for label in layout(node.kind, node.type).targets:
            for target in node.values[label]:
                if target is not None:
                    yield label, target.now()


def _keep_used(everything, names, report):
    """A record one mod removes while another mod's record still names it stays, so no reference is left open."""
    queue = [node for kind in KINDS for node in everything[kind] if not node.deleted]
    while queue:
        node = queue.pop()
        for label, target in _references(node):
            if not target.deleted:
                continue
            if target.base is None:
                raise MergeError("%s names %s, which is left out" % (node, target))
            target.deleted = False
            queue.append(target)
            users = [s for s, (type_, values, _) in node.versions.items()
                     if s and values and type_ == node.type and target in _now(values[label])]
            user = names.get(max(users, default=0), "the merged map")
            gone = [(names[s], "deletes it") for s in sorted(names) if s not in target.versions]
            report.conflict(str(target), gone + [(user, "uses it (%s, %s)" % (node, label))], user)


def _settle_names(everything, names, report):
    """The game's part names are unique per type; a map piece is even drawn by its name. A new part whose name another
    mod's part has too gets the next free number. Event and region names repeat in the game's maps and stay."""
    parts = [n for n in everything[PART] if not n.deleted and n.values]
    used = {values["name"] for n in everything[PART] for _, values, _ in n.versions.values() if values}
    groups = defaultdict(list)
    for node in parts:
        groups[node.type, node.values["name"]].append(node)
    for (_, name), found in groups.items():
        found.sort(key=lambda n: (n.base is not None, max(n.versions)))  # the game's record keeps it, then the later mod's
        keeper = found[-1]
        owners = [s for s, (_, values, _) in keeper.versions.items() if s and values["name"] == name]
        for node in found[:-1]:
            if node.base is not None or max(node.versions) in owners:
                continue  # the game or one mod itself repeats the name
            suffix = re.fullmatch(r"(.+)_(\d+)", name)  # <model>_<instance>; some map pieces have the model name alone
            stem, digits = suffix.groups() if suffix else (name, "")
            number = int(digits or 0) + 1
            while "%s_%0*d" % (stem, len(digits) or 4, number) in used:
                number += 1
            fresh = "%s_%0*d" % (stem, len(digits) or 4, number)
            used.add(fresh)
            node.values = dict(node.values, name=fresh)
            if digits and node.values["instance"] == (int(digits),):
                node.values["instance"] = (number,)
            report.info("part %s of %s is now %s, as %s has another part of that name"
                        % (name, names[max(node.versions)], fresh, names[max(owners)] if owners else "the game"))


def _settle_numbers(everything):
    """Every event has a number of its own (not its place in the list): a new event does not take one that is in use."""
    events = [n for n in everything[EVENT] if not n.deleted and n.values]
    used = {n.values["number"][0] for n in events if n.base is not None}
    for node in events:
        if node.base is None:
            if node.values["number"][0] in used:
                node.values = dict(node.values, number=(max(used) + 1,))
            used.add(node.values["number"][0])


# ---- the new file ----

def _order(kind, nodes, report):
    """The merged list: the game's records in their order, each new one behind the last of its type."""
    if kind == REGION:
        return [n for n in nodes if not n.deleted]  # regions are not grouped by shape
    groups = {}
    for node in nodes:  # the game's groups, in its order
        if node.base is not None:
            groups.setdefault(node.versions[0][0], [])
    for type_ in sorted({n.type for n in nodes if not n.deleted} - set(groups), key=lambda t: t & 0xffffffff):
        before = [t for t in groups if t & 0xffffffff < type_ & 0xffffffff]
        rest = {t: groups[t] for t in groups if t not in before}
        groups = {**{t: groups[t] for t in before}, type_: [], **rest}
    new = defaultdict(list)
    for node in nodes:
        stays = node.base is not None and not node.deleted and node.type == node.versions[0][0]
        if node.base is not None:
            groups[node.versions[0][0]].append(node if stays else None)
        if not stays and not node.deleted:
            new[node.type].append(node)
    out = []
    for type_, group in groups.items():
        fresh = new[type_]
        if kind == PART and type_ == OBJECT and None in group:
            # map\breakobj numbers the map's objects: a new one takes a removed one's place, so the others keep theirs.
            while fresh and None in group:
                group[group.index(None)] = fresh.pop(0)
            if None in group and any(group[group.index(None):]):
                report.info("%d of the game's objects are removed, so later ones get other numbers than the game's "
                            "breakobj file has, as in the mod's own map" % group.count(None))
        out += [n for n in group if n is not None] + fresh
    return out


def _write(game, order):
    """(the file, the values each record must read back with)."""
    place, among = {}, {}
    for kind, nodes in order.items():
        per_type = Counter()
        for i, node in enumerate(nodes):
            place[node], among[node] = i, per_type[node.type]
            per_type[node.type] += 1
    uses, models = Counter(), dict(enumerate(order[MODEL]))  # a model record holds the number of its parts
    for node in order[PART]:
        if node.values is None:
            uses[models.get(model_of(node.body))] += 1  # no number moves in a map with an unknown record
        elif node.values["model"][0]:
            uses[node.values["model"][0].now()] += 1
    bodies, expected = {}, {}
    for kind, nodes in order.items():
        bodies[kind], expected[kind] = [], []
        for node in nodes:
            if node.values is None:
                bodies[kind].append(node.body)
                expected[kind].append(None)
                continue
            values = dict(node.values)
            for label, (_, type_) in layout(kind, node.type).targets.items():
                numbers = []
                for target in values[label]:
                    target = target and target.now()
                    if target is None:
                        numbers.append(-1)
                    elif target not in place or type_ is not None and target.type != type_:
                        raise MergeError("%s names %s, which is not in the merged list" % (node, target))
                    else:
                        numbers.append(place[target] if type_ is None else among[target])
                values[label] = tuple(numbers)
            if node.type == OTHER and node.base is not None:
                own = game.map.ids[kind][node.base]  # the editor's leftovers carry a number of their own
            else:
                own = place[node] if kind == REGION else among[node]
            bodies[kind].append(write_record(Record(kind, node.type, values), own, uses[node]))
            expected[kind].append(values)
    return write_map(game.map.header, bodies), expected


def _check(result, order, expected):
    """Reads the file back: the same records in the same order, each reference on the record it is meant for."""
    back = read_map(result)
    for kind, nodes in order.items():
        records = back.lists[kind]
        if [r.type for r in records] != [n.type for n in nodes]:
            raise MergeError("map read-back mismatch")
        for node, record, values in zip(nodes, records, expected[kind]):
            if (record.values != values) if values is not None else (record.body != node.body):
                raise MergeError("map read-back mismatch in %s" % node)
            if values is None:
                continue
            for label, target in layout(kind, node.type).targets.items():
                numbers = back.targets(target)
                named = [None if v == -1 else order[target[0]][numbers[v]] for v in record.values[label]]
                if named != [t and t.now() for t in node.values[label]]:
                    raise MergeError("map read-back mismatch in %s" % node)
    counts = Counter(model_of(record.body) for record in back.lists[PART])
    if back.instances != [counts[i] for i in range(len(back.instances))]:
        raise MergeError("map read-back mismatch: model counts")


def merge_msb(vanilla, mods, report):
    """`mods`: [(mod, file)] in merge order. Returns (file, number of records taken from mods)."""
    if vanilla is None:
        raise MergeError("no original map")
    game = Side(0, "the game", vanilla)
    sides = [Side(i, mod, data) for i, (mod, data) in enumerate(mods, 1)]
    if any(side.map.header != game.map.header for side in sides):
        raise MergeError("MSB headers differ")
    names = {side.number: side.name for side in sides}
    everything = _nodes(game, sides)
    _join_added(everything, names, report)
    for kind in KINDS:  # what the records name now, after joining
        for node in everything[kind]:
            for side, (type_, values, body) in sorted(node.versions.items()):
                if values is not None:
                    values = {label: _now(v) for label, v in values.items()}
                    if side and node.base is not None:
                        values = _unreused(node, type_, values)
                    node.versions[side] = (type_, values, body)
            if node.base is None:
                node.values = node.versions[max(node.versions)][1]
    taken = sum(node.base is None for nodes in everything.values() for node in nodes)
    for kind in KINDS:
        taken += _merge_known(everything[kind], sorted(names), names, report)
    _drop_removed(everything)
    _settle_entities(everything, names, report)
    _keep_used(everything, names, report)
    _settle_names(everything, names, report)
    _settle_numbers(everything)
    order = {kind: _order(kind, everything[kind], report) for kind in KINDS}
    result, expected = _write(game, order)
    _check(result, order, expected)
    return result, taken
