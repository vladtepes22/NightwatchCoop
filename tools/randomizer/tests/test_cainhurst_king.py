"""Option cainhurst_king (option 54): Nocturne v7.0.0's Cainhurst King (the cut King in Blue c2310, entity 2500820, NpcParam
231010, in the Cainhurst dining hall of m25_00) is a boss of the pool and his hall draws a boss. He is a base mod's fight
(arenas.Arena option / model) of one body: neither an arena nor a fighter without the option, and nothing without Nocturne
v7.0.0. His echoes (2003[12]) and King's Grudge (lot 2500820, 2003[4]) are lines of his hall's defeat event 12501820: they
follow the arena like every boss's, no code of its own. The lot is awarded by an event, so item randomization never moves it.
Run: python -I -m unittest discover -s tools/randomizer/tests. Reads the game at BB_GAME and the newest Nocturne (noc.py,
BB_NOCTURNE); the Nocturne cases skip without a v7.0.0+."""
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import arenas
from noc import NOCTURNE

GAME = os.environ.get("BB_GAME", r"C:\Games\CUSA03173")
BODY, KEY, OPTION, DEFEAT, STARTED, LOT, GOODS = 2500820, "cainhurst_king", "cainhurst_king", 12501820, 12504820, 2500820, 2154
needs_game = unittest.skipUnless(os.path.isdir(os.path.join(GAME, "dvdroot_ps4")), "no game files")


def _has_king():
    path = os.path.join(NOCTURNE or "", "dvdroot_ps4", "map", "MapStudio", "m25_00_00_00.msb.dcx")
    if not os.path.isfile(path):
        return False
    from containers import dcx_read
    with open(path, "rb") as f:
        data = dcx_read(f.read())[0]
    return BODY.to_bytes(4, "little") in data and "c2310".encode("utf-16-le") in data


needs_nocturne = unittest.skipUnless(os.path.isdir(os.path.join(GAME, "dvdroot_ps4")) and bool(NOCTURNE) and _has_king(),
                                     "no game files or no Nocturne v7.0.0+")


class Inputs:
    """The game alone and the game with the newest Nocturne, each read once."""
    _cache = {}

    @classmethod
    def census(cls, mods):
        key = tuple(mods)
        if key not in cls._cache:
            from gamedata import Census, GameFiles
            cls._cache[key] = Census(GameFiles(GAME, list(mods)))
        arenas.set_phases(cls._cache[key].phases, cls._cache[key].found_helpers)  # another test's census may have read other inputs since
        return cls._cache[key]

    @classmethod
    def plan(cls, mods, seed, options):
        import planner
        from neighbours import group_limits, load_groups
        c = cls.census(mods)
        groups = load_groups()
        limits = group_limits(c, groups)
        result = planner.plan(c.slots, c.candidates, c.sizes, groups, limits, seed, options, c.animations)
        return c, result, planner.check(result, c.slots, c.candidates, c.sizes, groups, limits, c.animations)


class Table(unittest.TestCase):
    def test_the_row_is_a_mod_fight_of_one_body(self):
        a = arenas.BY_KEY[KEY]
        self.assertEqual((a.stem, a.kind, a.bodies, a.extras, a.flags, a.intro, a.option, a.model),
                         ("m25_00", arenas.SOLO, (BODY,), (), (DEFEAT, STARTED), None, OPTION, "c2310"))
        self.assertNotIn(a, arenas.ARENAS_OF_GAME)

    def test_the_option_is_54_and_late(self):
        import seedcode
        self.assertEqual(seedcode._BY_ID[54][1:], (OPTION, "int", 0))
        self.assertEqual(seedcode.BOOL_OPTIONS_R2[-1], OPTION)  # appended: older codes keep their bits
        self.assertIn(54, seedcode.EXTRAS)
        self.assertEqual(seedcode.LATE_OPTIONS[OPTION], 0)
        a, b = {"boss_swap": 1}, {"boss_swap": 1, OPTION: 0}
        self.assertEqual(seedcode.options_hash(seedcode.normalize(a)), seedcode.options_hash(seedcode.normalize(b)))
        self.assertEqual(seedcode.encode(7, a), seedcode.encode(7, b))
        self.assertEqual(seedcode.decode(seedcode.encode(7, {"boss_swap": 1, OPTION: 1}))[1][OPTION], 1)
        self.assertEqual(seedcode.decode(seedcode.encode(7, a))[1][OPTION], 0)


@needs_game
class OnTheGameAlone(unittest.TestCase):
    def test_he_is_not_there_and_the_option_does_nothing(self):
        c = Inputs.census(())
        self.assertNotIn(BODY, {s["entity"] for slots in c.slots.values() for s in slots})
        for seed in (1, 2, 3):
            _, off, bad = Inputs.plan((), seed, {"boss_swap": 1})
            self.assertEqual(bad, [])
            _, on, bad = Inputs.plan((), seed, {"boss_swap": 1, OPTION: 1})
            self.assertEqual(bad, [])
            self.assertEqual(on["changes"], off["changes"])  # the world of it off
            self.assertEqual(on["bosses"], off["bosses"])
            self.assertIn(OPTION, on["report"]["skipped_options"])
            self.assertNotIn(KEY, on["fighters"])
            self.assertNotIn(KEY, on["report"]["arenas"])


@needs_nocturne
class OnNocturne(unittest.TestCase):
    def test_he_is_found_and_no_world_draws_him_as_an_enemy_candidate(self):
        c = Inputs.census((NOCTURNE,))
        index = {s["entity"]: s for slots in c.slots.values() for s in slots}
        self.assertEqual((index[BODY]["model"], index[BODY]["kept"], index[BODY]["role"], index[BODY]["arena"]),
                         ("c2310", "boss", "body", KEY))
        self.assertNotIn("c2310", c.candidates)

    def test_off_he_stays_and_nothing_draws_for_him(self):
        for seed in range(1, 6):
            _, result, bad = Inputs.plan((NOCTURNE,), seed, {"boss_swap": 1})
            self.assertEqual(bad, [])
            self.assertNotIn(BODY, result["bosses"])
            self.assertNotIn(KEY, result["fighters"])
            self.assertNotIn(KEY, result["report"]["arenas"])
            self.assertNotIn("skipped_options", result["report"])

    def test_both_directions_in_the_plan(self):
        """On: his hall draws a boss and he fights elsewhere; the plan passes its own checks."""
        away = 0
        for seed in range(1, 13):
            _, result, bad = Inputs.plan((NOCTURNE,), seed, {"boss_swap": 1, OPTION: 1})
            self.assertEqual(bad, [], seed)
            self.assertIn(BODY, result["bosses"], seed)  # his hall has a boss
            self.assertEqual(result["report"]["arenas"][KEY]["mode"], "swap")
            self.assertNotIn("skipped_options", result["report"])
            elsewhere = [e for e, k in result["boss_fighters"].items() if k == KEY]
            away += bool(elsewhere)
            if elsewhere:
                fighter = result["fighters"][KEY]
                self.assertEqual((fighter["model"], fighter["origin"], fighter["extras"]), ("c2310", BODY, []))
            self.assertTrue(all(arenas.arena_of(e).key != KEY for e in elsewhere))
        self.assertGreaterEqual(away, 8)  # of 12 draws

    def test_the_world_of_his_option_off_is_the_world_without_him(self):
        import seedcode
        self.assertEqual(seedcode.encode(5, {"boss_swap": 1}), seedcode.encode(5, {"boss_swap": 1, OPTION: 0}))

    def test_king_s_grudge_is_an_item_no_randomization_moves(self):
        """Lot 2500820 (goods 2154, a plain goods row) is awarded by his hall's defeat event, so the treasure shuffle and the
        drop shuffle pin it (like the Scorched Beast's Cinder Orb lot): it stays the arena's reward."""
        from gamedata import GameFiles
        import treasure
        files = GameFiles(GAME, [NOCTURNE])
        why = treasure.lot_pins(files)
        self.assertEqual(why(LOT), "an event awards it")
        self.assertNotIn(GOODS, treasure.required_goods(files))  # not a key item: nothing keeps it for a door
        census = treasure.census(files)
        self.assertNotIn(LOT, census["movable"])

    def test_a_world_where_he_fights_elsewhere(self):
        """One generated world (all item options on, seed 5: he fights in the Blood-starved Beast's arena): he stands in the
        slot with his row and bar name, his hall holds another boss that the hall's own defeat event still rewards, and King's
        Grudge's lot is the game's."""
        import generate
        import seedcode
        from containers import Layout, Param, bnd4_find, bnd4_read, dcx_read
        from emevd import Emevd
        from msb import Msb
        options = {"boss_swap": 1, OPTION: 1, "treasure": 1, "shops": 1, "drops": 1, "treasure_by_type": 1, "rewards": 1}
        code = seedcode.encode(5, options)
        with tempfile.TemporaryDirectory() as out:
            folder, spoiler = generate.generate(GAME, [NOCTURNE], out, code, "world")
            where = [k for k, a in spoiler["report"]["arenas"].items() if KEY in a["bodies"].values()]
            self.assertEqual(len(where), 1)
            target = arenas.BY_KEY[where[0]]
            slot = int(next(e for e, v in spoiler["report"]["arenas"][where[0]]["bodies"].items() if v == KEY))
            self.assertNotIn(KEY, spoiler["report"]["arenas"][KEY]["bodies"].values())  # his own hall holds another boss

            def events(stem):
                with open(os.path.join(folder, "dvdroot_ps4", "event", "%s_00_00.emevd.dcx" % stem), "rb") as f:
                    return Emevd(dcx_read(f.read())[0])

            def lines(ev, bank, iid):
                return [w for e in ev.event_ids() for b, d, w in ev.instructions(e) if (b, d) == (bank, iid)]

            # his bar: name 231010 on the slot body of his new arena
            self.assertIn([1, slot, 0, 231010], [list(w) for w in lines(events(target.stem), 2003, 11)])
            with open(os.path.join(folder, "dvdroot_ps4", "map", "MapStudio", "%s_00_00.msb.dcx" % target.stem), "rb") as f:
                part = next(p for p in Msb(dcx_read(f.read())[0]).enemies() if p["entity"] == slot)
            self.assertEqual((part["model"], part["think"]), ("c2310", 231010))
            # his hall: the defeat event still gives his echoes and King's Grudge (the arena's) to whoever fights there
            hall = events("m25_00")
            self.assertIn([BODY], [list(w) for w in lines(hall, 2003, 12)])
            self.assertIn([BODY], [list(w) for w in lines(hall, 2003, 4)])
            # lot 2500820 is the game's King's Grudge
            with open(os.path.join(folder, "dvdroot_ps4", "param", "gameparam", "gameparam.parambnd.dcx"), "rb") as f:
                bnd = bnd4_read(dcx_read(f.read())[0])
            with open(os.path.join(GAME, "dvdroot_ps4", "paramdef", "paramdef.paramdefbnd.dcx"), "rb") as f:
                defs = bnd4_read(dcx_read(f.read())[0])
            layout = Layout(bnd4_find(defs, "\\ItemLotParam.paramdef")[3])
            row = Param(bnd4_find(bnd, "\\ItemLotParam.param")[3]).first()[LOT]
            self.assertEqual((layout.get(row, "lotItemId01"), layout.get(row, "lotItemCategory01")), (GOODS, 4))


if __name__ == "__main__":
    unittest.main()
