"""Map merges on small synthetic maps, and a sample of the game's maps read and written back when the game is here."""
import copy
import glob
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from common import MergeError, Report, containers  # noqa: E402
from merge_any import merge_payload  # noqa: E402
from merge_msb import merge_msb  # noqa: E402
from msb_layout import EVENT, MODEL, PART, REGION, SECTIONS, STRINGS, Record, layout, read_map, write_map, write_record  # noqa: E402

GAME = os.environ.get("BB_QA_GAME") or r"C:\Games\CUSA03173"
MAPS = os.path.join(GAME, "dvdroot_ps4", "map", "MapStudio")
PIECE, OBJECT, ENEMY, COLLISION, DUMMY_OBJECT, DUMMY_ENEMY, CONNECT = 0, 1, 2, 5, 9, 10, 11
SOUND, SFX, TREASURE, GENERATOR, ENVIRONMENT, PATROL = 1, 2, 4, 5, 11, 14
KINDS = [kind for _, kind in SECTIONS]


class Thing(dict):
    """A record: its fields by label. A reference is the Thing it names, None or a list of them. Equal only to itself."""
    __hash__ = object.__hash__

    def __eq__(self, other):
        return self is other


class World:
    """An editable map; build() numbers the records and writes the file."""

    def __init__(self):
        self.lists = {kind: [] for kind in KINDS}
        self.count = 0

    def add(self, kind, type_, name, at=None, **fields):
        """`at`: the place in the list; default behind the last record of its type."""
        self.count += 1
        thing = Thing({k.replace("_", " "): v for k, v in fields.items()}, type=type_, name=name)
        if kind == EVENT:
            thing.setdefault("number", self.count)
        things = self.lists[kind]
        if at is None:
            same = [i for i, t in enumerate(things) if kind != REGION and t["type"] == type_]
            at = same[-1] + 1 if same else len(things)
        things.insert(at, thing)
        return thing

    def drop(self, *names):
        for kind in KINDS:
            self.lists[kind] = [t for t in self.lists[kind] if t["name"] not in names]

    def __getitem__(self, name):
        found = [t for kind in KINDS[1:] for t in self.lists[kind] if t["name"] == name]
        return found[0] if found else next(t for t in self.lists[MODEL] if t["name"] == name)

    def copy(self):
        return copy.deepcopy(self)

    def build(self):
        bodies = {}
        numbers = {}
        for kind in KINDS:
            for i, thing in enumerate(self.lists[kind]):
                numbers[thing] = i, sum(t["type"] == thing["type"] for t in self.lists[kind][:i])
        for kind in KINDS:
            bodies[kind] = []
            for thing in self.lists[kind]:
                values = {label: thing.get(label, "") for label, _ in STRINGS[kind]}
                for label, _, _, form, target in layout(kind, thing["type"]).fields:
                    count = len(form.unpack(bytes(form.size)))
                    value = thing.get(label, -1 if target or label in ("entity id", "light map spot") else 0)
                    value = list(value) if isinstance(value, (list, tuple)) else [value]
                    if target:
                        value = [numbers[v][target[1] is not None] if isinstance(v, Thing) else -1 if v is None else v for v in value]
                    values[label] = tuple(value) + (-1 if target else 0,) * (count - len(value))
                uses = sum(t.get("model") is thing for t in self.lists[PART])
                bodies[kind].append(write_record(Record(kind, thing["type"], values), numbers[thing][kind != REGION], uses))
        return write_map(b"MSB " + struct.pack("<IIBBBB", 1, 16, 0, 0, 1, 0xff), bodies)


def show(data):
    """{(kind, name, nth of that name): {label: value}} with each reference as the name (and nth) behind it."""
    parsed = read_map(data)
    keys, out = {}, {}
    for kind in KINDS:
        seen = {}
        keys[kind] = []
        for record in parsed.lists[kind]:
            seen[record.name] = seen.get(record.name, -1) + 1
            keys[kind].append((record.name, seen[record.name]) if seen[record.name] else record.name)
    for kind in KINDS:
        for i, record in enumerate(parsed.lists[kind]):
            values = {"type": record.type, "place": i}
            how = layout(kind, record.type)
            for label, value in record.values.items():
                if label in how.targets:
                    target = how.targets[label]
                    numbers = parsed.targets(target)
                    value = tuple(None if v == -1 else keys[target[0]][numbers[v]] for v in value)
                values[label] = value[0] if isinstance(value, tuple) and len(value) == 1 else value
            if kind == MODEL:
                values["parts"] = parsed.instances[i]
            out[kind, keys[kind][i]] = values
    return out


def base():
    w = World()
    for name, type_ in (("m000100", PIECE), ("o000300", OBJECT), ("c1000", ENEMY), ("c2000", ENEMY), ("h000001", COLLISION)):
        w.add(MODEL, type_, name)
    for i in range(4):
        w.add(REGION, 0, "point%d" % i, position=(i, 0, 0), entity_id=2302000 + i)
    w.add(REGION, 5, "same", position=(9, 0, 0), size=(1, 1, 1))
    w.add(REGION, 5, "same", position=(9, 9, 0), size=(2, 2, 2))
    w.add(PART, PIECE, "m000100_0000", model=w["m000100"])
    floors = [w.add(PART, COLLISION, "h000001_000%d" % i, model=w["h000001"], position=(i, 0, 0)) for i in range(3)]
    route = w.add(EVENT, PATROL, "route0", patrol_points=[w["point0"], w["point1"]])
    route1 = w.add(EVENT, PATROL, "route1", patrol_points=[w["point2"], w["point3"]])
    lists = w.lists[PART]
    del lists[1:]
    for i in range(3):
        w.add(PART, OBJECT, "o000300_000%d" % i, model=w["o000300"], position=(i, 1, 0), entity_id=2301000 + i, collision=floors[0])
    for i in range(4):
        w.add(PART, ENEMY, "c1000_000%d" % i, model=w["c1000"], position=(i, 2, 0), entity_id=2300100 + i, think_id=10, NPC_id=20,
              character_id=-1, collision=floors[i % 3], patrol=route1 if i == 3 else None, move_points=[w["point0"]])
    lists += floors
    w.add(PART, CONNECT, "h000001_0002", model=w["h000001"], collision=floors[2], connected_map=(24, 0, 0, 0))
    w.lists[EVENT].remove(route)
    w.lists[EVENT].remove(route1)
    w.add(EVENT, SOUND, "music", region=w["point1"], entity_id=2305000, sound_id=77)
    w.add(EVENT, TREASURE, "item", part=floors[1], treasure_part=w["o000300_0002"], item_lot_1=5000)
    w.add(EVENT, GENERATOR, "spawner", spawn_regions=[w["point3"]], spawned_parts=[w["c1000_0001"], w["c1000_0002"]])
    w.lists[EVENT] += [route, route1]
    return w


class Maps(unittest.TestCase):
    def merge(self, *mods, game=None):
        """The merge of [(name, World)] over base(); checks the numbering the game's maps all have."""
        self.report = Report("map")
        out, self.taken = merge_msb((game or base()).build(), [(name, world.build()) for name, world in mods], self.report)
        parsed = read_map(out)
        for kind in KINDS:
            per_type = {}
            for i, record in enumerate(parsed.lists[kind]):
                self.assertEqual(parsed.ids[kind][i], i if kind == REGION else per_type.get(record.type, 0))
                per_type[record.type] = per_type.get(record.type, 0) + 1
            types = [r.type for r in parsed.lists[kind]]
            if kind != REGION:
                self.assertEqual(types, sorted(types), "types stay grouped")
        self.assertEqual(sum(parsed.instances), len(parsed.lists[PART]))
        return show(out)

    def both_orders(self, a, b, check, **kw):
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            with self.subTest(order=[name for name, _ in mods]):
                check(self.merge(*mods, **kw), mods[-1][0])

    def assertSame(self, result, world, kind, *names):
        """These records read in the result as in the mod: every field, every reference by name."""
        source = show(world.build())
        for name in names:
            got, want = dict(result[kind, name]), dict(source[kind, name])
            for skip in ("place", "parts", "number"):
                got.pop(skip, None)
                want.pop(skip, None)
            self.assertEqual(got, want, name)

    def test_no_change_gives_the_game_file(self):
        data = base().build()
        self.assertEqual(merge_msb(data, [], Report("map")), (data, 0))
        self.assertEqual(merge_payload(Report("map"), "", "x.msb", data, [("A", data), ("B", data)], None, {}), data)

    def test_where_the_numbers_are(self):
        """The two numbers that do not count the whole list, read from the bytes."""
        w = base()
        data = w.build()
        parsed = read_map(data)
        link = parsed.lists[PART][-1].body
        self.assertEqual(struct.unpack_from("<i", link, struct.unpack_from("<Q", link, 0xb8)[0])[0], 2)  # third collision
        walker = parsed.lists[PART][7].body
        self.assertEqual(struct.unpack_from("<ih", walker, struct.unpack_from("<Q", walker, 0xb8)[0] + 0x1c), (8, 1))

    def test_additions_on_both_sides(self):
        """New models, parts, regions and events of both mods, in the middle of the lists as editors put them."""
        a, b = base(), base()
        model = a.add(MODEL, ENEMY, "c0500", at=2)
        spot = a.add(REGION, 0, "a_spot", at=0, position=(5, 5, 5), entity_id=2302900)
        road = a.add(EVENT, PATROL, "a_route", at=3, patrol_points=[spot, a["point2"]])
        foe = a.add(PART, ENEMY, "c0500_0000", at=5, model=model, entity_id=2300900, collision=a["h000001_0001"],
                    patrol=road, move_points=[a["point3"], spot], NPC_id=50)
        a.add(EVENT, GENERATOR, "a_spawner", spawn_regions=[spot], spawned_parts=[foe, a["c1000_0003"]])
        b.add(MODEL, PIECE, "m000050", at=0)
        crate = b.add(PART, OBJECT, "o000300_0009", at=1, model=b["o000300"], position=(7, 7, 7))
        b.add(EVENT, TREASURE, "b_item", at=0, part=b["h000001_0002"], treasure_part=crate, item_lot_1=9000)
        b.add(PART, PIECE, "m000050_0000", at=0, model=b["m000050"])

        def check(result, _):
            self.assertSame(result, a, PART, "c0500_0000", "c1000_0003", "h000001_0002", "m000100_0000")
            self.assertSame(result, a, EVENT, "a_route", "a_spawner", "spawner", "route1", "music")
            self.assertSame(result, a, REGION, "a_spot", "point0")
            self.assertSame(result, b, PART, "o000300_0009", "m000050_0000", "c1000_0000")
            self.assertSame(result, b, EVENT, "b_item", "item")
            self.assertEqual(result[PART, ("h000001_0002", 1)]["collision"], "h000001_0002")
            self.assertEqual([result[MODEL, m]["parts"] for m in ("m000050", "m000100", "o000300", "c0500", "c1000", "c2000")],
                             [1, 1, 4, 1, 4, 0])
            # The game's objects keep their numbers (breakobj counts them), its regions their places.
            game = show(base().build())
            shift = result[PART, "o000300_0000"]["place"] - game[PART, "o000300_0000"]["place"]
            for name in ("o000300_0001", "o000300_0002"):
                self.assertEqual(result[PART, name]["place"] - game[PART, name]["place"], shift)
            self.assertEqual(result[REGION, "point0"]["place"], 0)
        self.both_orders(a, b, check)
        self.assertEqual(self.report.lines, [])

    def test_deletion(self):
        a, b = base(), base()
        a.drop("c1000_0000", "music", "same")
        b["c1000_0003"]["NPC id"] = 21

        def check(result, _):
            self.assertNotIn((PART, "c1000_0000"), result)
            self.assertNotIn((EVENT, "music"), result)
            self.assertNotIn((REGION, "same"), result)
            self.assertSame(result, b, PART, "c1000_0003")
        self.both_orders(a, b, check)
        self.assertEqual(self.report.conflicts, 0)

    def test_deleted_record_another_mod_uses(self):
        a, b = base(), base()
        a["c1000_0001"]["collision"] = a["h000001_0000"]
        a["item"]["part"] = None
        a.drop("h000001_0001", "point2")
        a["route1"]["patrol points"] = [a["point3"]]
        b.add(PART, ENEMY, "c2000_0000", model=b["c2000"], entity_id=2300900, collision=b["h000001_0001"])

        def check(result, _):
            self.assertSame(result, b, PART, "c2000_0000", "h000001_0001")
            self.assertSame(result, a, PART, "c1000_0001")
            self.assertSame(result, a, EVENT, "item", "route1")
            self.assertNotIn((REGION, "point2"), result)
            self.assertEqual(self.report.lines, [
                "CONFLICT map part h000001_0001: A deletes it, B uses it (part c2000_0000, collision) -> B wins"])
        self.both_orders(a, b, check)

    def test_deleted_and_changed(self):
        a, b = base(), base()
        a.drop("c1000_0000")
        b["c1000_0000"]["NPC id"] = 21
        b["c1000_0000"]["comment"] = "saved again"

        def check(result, last):
            self.assertEqual((PART, "c1000_0000") in result, last == "B")
            self.assertEqual(self.report.conflicts, 1)
        self.both_orders(a, b, check)
        b["c1000_0000"]["NPC id"] = 20  # an editor's text is no edit

        def gone(result, _):
            self.assertNotIn((PART, "c1000_0000"), result)
            self.assertEqual(self.report.lines, [])
        self.both_orders(a, b, gone)

    def test_references_go_with_a_removed_record(self):
        """One mod removes an enemy and so empties its slot in the spawner; the other mod fills another slot."""
        a, b = base(), base()
        a["spawner"]["spawned parts"] = [None, a["c1000_0002"]]
        a.drop("c1000_0001")
        b["spawner"]["spawned parts"] = [b["c1000_0001"], b["c1000_0002"], b["c1000_0003"]]

        def check(result, _):
            self.assertNotIn((PART, "c1000_0001"), result)
            self.assertEqual(result[EVENT, "spawner"]["spawned parts"][:4], (None, "c1000_0002", "c1000_0003", None))
            self.assertEqual(self.report.lines, [])
        self.both_orders(a, b, check)
        b["c1000_0001"]["NPC id"] = 21  # now a later B keeps the enemy, and with it its slot

        def kept(result, last):
            self.assertEqual(result[EVENT, "spawner"]["spawned parts"][0], "c1000_0001" if last == "B" else None)
            self.assertEqual(self.report.conflicts, 1)
        self.both_orders(a, b, kept)

    def test_rename(self):
        """A renamed part is still the game's record: other edits of it and references to it hold, its number stays."""
        a, b = base(), base()
        lamp = a.add(MODEL, OBJECT, "o009903")
        a["o000300_0001"].update(name="o009903_0000", model=lamp)
        b["item"]["treasure part"] = b["o000300_0001"]
        b["o000300_0001"]["draw groups"] = [1] * 8

        def check(result, _):
            self.assertNotIn((PART, "o000300_0001"), result)
            self.assertEqual(result[EVENT, "item"]["treasure part"], "o009903_0000")
            self.assertEqual(result[PART, "o009903_0000"]["draw groups"], (1,) * 8)
            self.assertEqual(result[PART, "o009903_0000"]["model"], "o009903")
            self.assertEqual(result[PART, "o009903_0000"]["place"], show(base().build())[PART, "o000300_0001"]["place"])
            self.assertEqual((result[MODEL, "o009903"]["parts"], result[MODEL, "o000300"]["parts"]), (1, 2))
        self.both_orders(a, b, check)
        self.assertEqual(self.report.lines, [])

    def test_repeated_names(self):
        """Two regions of one name: the second one deleted, moved or named must not hit the first."""
        a, b = base(), base()
        second = [t for t in b.lists[REGION] if t["name"] == "same"][1]
        b["music"]["region"] = second
        a.lists[REGION].remove(a["same"])

        def check(result, _):
            self.assertEqual(result[EVENT, "music"]["region"], "same")
            self.assertEqual(result[REGION, "same"]["position"], (9, 9, 0))
            self.assertNotIn((REGION, ("same", 1)), result)
        self.both_orders(a, b, check)
        self.assertEqual(self.report.lines, [])

    def test_reorder(self):
        """A mod that only sorts the lists differently changes nothing."""
        a, b = base(), base()
        a.lists[REGION].reverse()
        parts = a.lists[PART]
        parts[4:8] = parts[4:8][::-1]
        a.lists[MODEL][2:4] = a.lists[MODEL][2:4][::-1]
        b["c1000_0002"]["think id"] = 11
        self.both_orders(a, b, lambda result, _: self.assertEqual(result, show(b.build())))
        self.assertEqual((self.report.lines, self.taken), ([], 1))

    def test_fields(self):
        a, b = base(), base()
        a["c1000_0000"].update({"think id": 11, "NPC id": 21, "position": (0, 5, 0)})
        b["c1000_0000"].update({"talk id": 31, "NPC id": 22, "position": (1, 2, 0), "rotation": (0, 90, 0)})
        a["point0"]["position"], b["point0"]["position"] = (3, 0, 0), (0, 4, 5)
        a["point1"]["position"], b["point1"]["position"] = (3, 7, 0), (4, 0, 0)

        def check(result, last):
            foe = result[PART, "c1000_0000"]
            self.assertEqual((foe["think id"], foe["talk id"], foe["NPC id"]), (11, 31, 21 if last == "A" else 22))
            self.assertEqual((foe["position"], foe["rotation"]), ((1, 5, 0), (0, 90, 0)))
            self.assertEqual(result[REGION, "point0"]["position"], (3, 4, 5))
            # Both moved it along x: the later mod's place as a whole, no mix.
            self.assertEqual(result[REGION, "point1"]["position"], (3, 7, 0) if last == "A" else (4, 0, 0))
            self.assertEqual(self.report.conflicts, 2)
            shown = "A 21, B 22 -> B wins" if last == "B" else "B 22, A 21 -> A wins"
            self.assertIn("CONFLICT map part c1000_0000 NPC id: " + shown, self.report.lines)
        self.both_orders(a, b, check)

    def test_two_places(self):
        """Two mods move one enemy into different rooms: collision, groups and route come with the place that holds."""
        a, b = base(), base()
        a["c1000_0000"].update({"position": (50, 0, 0), "collision": a["h000001_0002"], "draw groups": [2] * 8, "talk id": 5})
        b["c1000_0000"].update({"position": (80, 0, 0)})

        def check(result, last):
            foe = result[PART, "c1000_0000"]
            self.assertEqual((foe["position"][0], foe["collision"], foe["draw groups"][0], foe["talk id"]),
                             (50, "h000001_0002", 2, 5) if last == "A" else (80, "h000001_0000", 0, 5))
            self.assertEqual(self.report.conflicts, 1)
        self.both_orders(a, b, check)

    def test_rounding_is_no_move(self):
        a, b = base(), base()
        a["c1000_0001"].update({"position": (1.00001, 2, 0), "rotation": (0, 360, 0)})
        b["c1000_0001"].update({"position": (30, 40, 50), "rotation": (0, 45, 0)})
        self.both_orders(a, b, lambda result, _: self.assertSame(result, b, PART, "c1000_0001"))
        self.assertEqual(self.report.lines, [])

    def test_model_and_ids_stay_together(self):
        a, b = base(), base()
        a["c1000_0000"].update({"model": a["c2000"], "NPC id": 200, "think id": 201})
        b["c1000_0000"].update({"think id": 12})

        def check(result, last):
            foe = result[PART, "c1000_0000"]
            self.assertEqual((foe["model"], foe["NPC id"], foe["think id"]),
                             ("c2000", 200, 201) if last == "A" else ("c1000", 20, 12))
            self.assertEqual(self.report.conflicts, 1)
        self.both_orders(a, b, check)

    def test_reused_part(self):
        """A mod builds its boss out of an enemy it can spare, another one edits that enemy: two different things."""
        a, b = base(), base()
        a["c1000_0002"].update({"model": a["c2000"], "NPC id": 900, "position": (99, 0, 0), "entity id": 2300800})
        a.add(EVENT, SOUND, "boss music", part=a["c1000_0002"])
        b["c1000_0002"].update({"NPC id": 21})

        def check(result, last):
            bosses = [v for (kind, _), v in result.items() if kind == PART and v["entity id"] == 2300800]
            self.assertEqual([(v["model"], v["NPC id"], v["position"][0]) for v in bosses], [("c2000", 900, 99)])
            foes = [v["NPC id"] for (kind, _), v in result.items() if kind == PART and v["entity id"] == 2300102]
            self.assertEqual(foes, [21] if last == "B" else [])
            self.assertEqual(result[EVENT, "boss music"]["part"], bosses[0]["name"])
            # The spawner named the old enemy: it still does, or with that gone the new one, as in A's own map.
            spawned = result[PART, result[EVENT, "spawner"]["spawned parts"][1]]
            self.assertEqual(spawned["entity id"], 2300102 if last == "B" else 2300800)
            self.assertEqual(self.report.conflicts, 1)
        self.both_orders(a, b, check)
        # Two mods with the same boss (versions of one mod): still that one part.
        newer = a.copy()
        newer["c1000_0002"]["NPC id"] = 901
        result = self.merge(("A", a), ("C", newer))
        self.assertEqual((len(result), result[PART, "c1000_0002"]["NPC id"]), (len(show(a.build())), 901))
        # With nobody else on that part it stays the game's record, in its place.
        result = self.merge(("A", a), ("B", base()))
        self.assertEqual(result[PART, "c1000_0002"]["place"], show(base().build())[PART, "c1000_0002"]["place"])

    def test_same_name_different_things(self):
        a, b = base(), base()
        a.add(PART, ENEMY, "c1000_0004", model=a["c1000"], position=(70, 0, 0), instance=4, entity_id=2300901)
        a.add(EVENT, SOUND, "a_sound", part=a["c1000_0004"])
        b.add(PART, ENEMY, "c1000_0004", model=b["c1000"], position=(80, 0, 0), instance=4, entity_id=2300902)

        def check(result, last):
            first = "A" if last == "B" else "B"
            place = {"A": 70, "B": 80}
            self.assertEqual(result[PART, "c1000_0004"]["position"][0], place[last])
            self.assertEqual((result[PART, "c1000_0005"]["position"][0], result[PART, "c1000_0005"]["instance"]), (place[first], 5))
            self.assertEqual(result[EVENT, "a_sound"]["part"], "c1000_0004" if last == "A" else "c1000_0005")
            self.assertEqual(self.report.lines, ["INFO map: part c1000_0004 of %s is now c1000_0005, as %s has another part "
                                                 "of that name" % (first, last)])
        self.both_orders(a, b, check)

    def test_the_same_thing_added_twice(self):
        """A shared resource: one record, the later mod's version where they differ."""
        a, b = base(), base()
        for w, npc in ((a, 1), (b, 2)):
            w.add(MODEL, ENEMY, "c5400")
            w.add(REGION, 5, "arena", position=(4, 4, 4), size=(8, 8, 8), entity_id=2302800)
            boss = w.add(PART, ENEMY, "c5400_0000", model=w["c5400"], position=(4, 4, 4), entity_id=2300800, NPC_id=npc)
            w.add(EVENT, SOUND, "boss", part=boss, region=w["arena"], entity_id=2305800)

        def check(result, last):
            game = show(base().build())
            self.assertEqual(len(result), len(game) + 4)
            self.assertEqual(result[PART, "c5400_0000"]["NPC id"], 1 if last == "A" else 2)
            self.assertEqual(result[EVENT, "boss"]["part"], "c5400_0000")
            self.assertEqual(self.report.conflicts, 1)
            self.assertIn("new part c5400_0000 (NPC id)", self.report.lines[0])
        self.both_orders(a, b, check)

    def test_entity_id_clash(self):
        """Two different new things with one entity id: scripts reach the later mod's."""
        a, b = base(), base()
        a.add(PART, ENEMY, "c1000_0008", model=a["c1000"], position=(70, 0, 0), entity_id=2300800)
        a.add(EVENT, SOUND, "a_sound", part=a["c1000_0008"])
        b["c1000_0000"]["entity id"] = 2300800

        def check(result, last):
            owners = [name for (kind, name), v in result.items() if kind == PART and v["entity id"] == 2300800]
            self.assertEqual(owners, ["c1000_0008"] if last == "A" else ["c1000_0000"])
            self.assertEqual(result[PART, "c1000_0000"]["entity id"], 2300100 if last == "A" else 2300800)
            self.assertEqual(result[EVENT, "a_sound"]["part"], owners[0])
            self.assertEqual(self.report.conflicts, 1)
            self.assertIn("entity id 2300800", self.report.lines[0])
        self.both_orders(a, b, check)

    def test_event_numbers_stay_unique(self):
        a, b = base(), base()
        a.add(EVENT, SOUND, "a_sound", number=500)
        b.add(EVENT, SFX, "b_effect", number=500)

        def check(result, _):
            numbers = [v["number"] for (kind, _), v in result.items() if kind == EVENT]
            self.assertEqual(len(set(numbers)), len(numbers))
        self.both_orders(a, b, check)

    def test_removed_object_leaves_its_number(self):
        """map\\breakobj numbers the objects: a new one takes a removed one's place; without one the log says so."""
        a, b = base(), base()
        a["item"]["treasure part"] = None
        a.drop("o000300_0000")
        b.add(PART, OBJECT, "o000300_0007", model=b["o000300"], position=(5, 5, 5))
        game = show(base().build())

        def check(result, _):
            for name in ("o000300_0001", "o000300_0002"):
                self.assertEqual(result[PART, name]["place"], game[PART, name]["place"])
            self.assertEqual(result[PART, "o000300_0007"]["place"], game[PART, "o000300_0000"]["place"])
            self.assertEqual(self.report.lines, [])
        self.both_orders(a, b, check)
        self.merge(("A", a), ("B", base()))
        self.assertIn("breakobj", self.report.lines[0])
        a, b = base(), base()  # reused by one mod, edited by the other
        table = a.add(MODEL, OBJECT, "o000900")
        a["o000300_0000"].update({"model": table, "position": (60, 0, 0), "entity id": 2301900})
        b["o000300_0000"]["position"] = (0, 8, 0)

        def reused(result, last):
            for name in ("o000300_0001", "o000300_0002"):
                self.assertEqual(result[PART, name]["place"], game[PART, name]["place"])
            self.assertEqual(sum(v["type"] == OBJECT for (kind, _), v in result.items() if kind == PART), 3 + (last == "B"))
        self.both_orders(a, b, reused)

    def test_dummy_twin(self):
        """An enemy switched off (made a DummyEnemy) by one mod; the other mod's enemies keep their references."""
        a, b = base(), base()
        foe = a["c1000_0001"]
        a.lists[PART].remove(foe)
        a["spawner"]["spawned parts"] = [a["c1000_0002"]]
        at = next(i for i, t in enumerate(a.lists[PART]) if t["type"] == CONNECT)
        a.lists[PART].insert(at, foe)
        foe["type"] = DUMMY_ENEMY
        b["c1000_0002"]["NPC id"] = 21

        def check(result, _):
            self.assertEqual(result[PART, "c1000_0001"]["type"], DUMMY_ENEMY)
            self.assertEqual(result[EVENT, "spawner"]["spawned parts"][:2], ("c1000_0002", None))
            self.assertEqual(result[PART, "c1000_0002"]["NPC id"], 21)
        self.both_orders(a, b, check)

    def test_three_mods(self):
        a, b, c = base(), base(), base()
        a.add(MODEL, ENEMY, "c0100", at=2)
        a.add(PART, ENEMY, "c0100_0000", at=4, model=a["c0100"], collision=a["h000001_0002"])
        b.add(MODEL, ENEMY, "c0200", at=2)
        b.add(PART, ENEMY, "c0200_0000", model=b["c0200"], collision=b["h000001_0001"])
        b.drop("music")
        c.add(MODEL, ENEMY, "c0100")
        c.add(PART, ENEMY, "c0100_0001", model=c["c0100"], collision=c["h000001_0000"], position=(6, 6, 6))
        c["c1000_0001"]["NPC id"] = 5
        a["c1000_0001"]["NPC id"] = 6
        for mods in ([("A", a), ("B", b), ("C", c)], [("C", c), ("B", b), ("A", a)]):
            result = self.merge(*mods)
            self.assertSame(result, a, PART, "c0100_0000")
            self.assertSame(result, b, PART, "c0200_0000")
            self.assertSame(result, c, PART, "c0100_0001")
            self.assertEqual((result[MODEL, "c0100"]["parts"], result[MODEL, "c0200"]["parts"]), (2, 1))
            self.assertNotIn((EVENT, "music"), result)
            self.assertEqual(result[PART, "c1000_0001"]["NPC id"], 5 if mods[-1][0] == "C" else 6)
            self.assertEqual(self.report.conflicts, 1)

    def test_what_is_not_known_falls_back(self):
        def patched(world, name, offset, value, block=0xb8):
            data = world.build()
            parsed = read_map(data)
            bodies = {kind: [bytearray(r.body) for r in parsed.lists[kind]] for kind in KINDS}
            i, kind = next((i, k) for k in KINDS for i, r in enumerate(parsed.lists[k]) if r.name == name)
            at = struct.unpack_from("<Q", bodies[kind][i], block)[0] if block else 0
            struct.pack_into("<i", bodies[kind][i], at + offset, value)
            return write_map(parsed.header, bodies)

        def merge(game, *mods):
            return merge_msb(game, list(zip("AB", mods)), Report("map"))[0]
        plain, edited, longer = base(), base(), base()
        edited["c1000_0002"]["NPC id"] = 21
        longer.add(REGION, 0, "new")
        # A number outside the list.
        with self.assertRaisesRegex(MergeError, "does not have"):
            merge(plain.build(), patched(plain, "c1000_0000", 0x1c, 999), edited.build())
        # A value where the game's maps have none, an unknown event type: fine only while no list changes.
        for place in ((0, 7), (0xc, 12, 0)):
            name = "c1000_0000" if len(place) == 2 else "music"
            game, other = patched(plain, name, *place), patched(edited, name, *place)
            self.assertEqual(merge(game, game, other), other)
            with self.assertRaisesRegex(MergeError, "renumber"):
                merge(game, other, patched(longer, name, *place))
        # A collision's light map spot: a number among the Environment events, as far as anyone knows.
        spot = [w.copy() for w in (plain, edited, longer)]
        for w in spot:
            w["h000001_0000"]["light map spot"] = 0
        merge(*(w.build() for w in spot))
        spot[2].add(EVENT, ENVIRONMENT, "environment", at=3)
        with self.assertRaisesRegex(MergeError, "light map spot"):
            merge(*(w.build() for w in spot))
        for bad in (b"MSB " + bytes(40), plain.build()[:-300]):
            with self.assertRaises((MergeError, struct.error)):
                merge(plain.build(), edited.build(), bad)


@unittest.skipUnless(os.path.isdir(MAPS), "no game files at " + GAME)
class GameMaps(unittest.TestCase):
    def test_maps_write_back_the_same(self):
        """A sample of the main and the chalice maps: every record from its fields, every list numbered afresh."""
        files = sorted(glob.glob(os.path.join(MAPS, "*.msb.dcx")))[::4]
        files += sorted(glob.glob(os.path.join(MAPS, "*", "*.msb.dcx")))[::400]
        for path in files:
            with open(path, "rb") as f:
                data = containers.dcx_read(f.read())[0]
            self.assertIsNone(read_map(data).unknown(), path)
            self.assertTrue(merge_msb(data, [], Report("map"))[0] == data, path)


if __name__ == "__main__":
    unittest.main()
