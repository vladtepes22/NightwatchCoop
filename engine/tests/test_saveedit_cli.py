"""The JSON entry point, using synthetic saves only."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import struct

import test_saveedit
from test_saveedit import make_save
import saveedit_cli as cli
from saveedit import instances, model, names, store


# Boss / lamp lists for the tests: the real ones are derived from the player's game files (flagsdata.derive).
PROGRESS = {"bosses": [[12401800, 0], [12411700, 0], [13401800, 0]], "lamps": [72410200]}


class SaveEditorCliTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.user = Path(self.temp.name)
        self.file = self.user / "savedata" / "1" / "TEST" / "SPRJ0005" / "userdata0000"
        self.file.parent.mkdir(parents=True)
        self.original = make_save(name="Tester")
        self.file.write_bytes(self.original)

    def call(self, command, edit=None, running=lambda: [], **options):
        argv = [command, "--user", str(self.user), "--kind", "solo"]
        if command in ("show", "apply"):
            argv += ["--slot", "0"]
        for key, value in options.items():
            argv += ["--" + key, str(value)]
        output = io.StringIO()
        code = cli.main(argv, io.StringIO(json.dumps(edit)), output, running)
        return code, json.loads(output.getvalue())

    def test_slots_and_show(self):
        code, rows = self.call("slots")
        self.assertEqual(code, 0)
        self.assertEqual(rows, [dict(slot=0, name="Tester", level=25, echoes=500)])
        code, row = self.call("show")
        self.assertEqual(code, 0)
        self.assertEqual(row["character"]["stats"]["vigor"], 10)
        self.assertEqual(row["character"]["ng_cycle"], 0)
        self.assertEqual(row["items"][0]["level"], 3)
        self.assertEqual(row["items"][1]["count"], 5)
        with patch.object(names.Catalogue, "load", return_value=names.Catalogue(
                {"names": {"goods": {100: "Test item"}}, "ids": {}})):
            self.assertEqual(self.call("show")[1]["items"][1]["name"], "Test item")

    def test_show_weapon_hand(self):
        for hands, expected in (({22000300: "left"}, "left"), ({22000000: "right"}, "right"),
                                ({22000000: "left"}, "left"), ({}, "right")):
            with self.subTest(hands=hands), patch.object(names.Catalogue, "load", return_value=names.Catalogue(
                    {"weapon_hands": hands})):
                code, shown = self.call("show")
                self.assertEqual(code, 0)
                self.assertEqual(shown["items"][0]["hand"], expected)
                self.assertNotIn("hand", shown["items"][1])
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_flag_labels_without_ids(self):
        rows = cli.flag_rows(names.Catalogue(), model.SaveModel(self.original))
        self.assertTrue(rows)
        for flag, kind, group, label in rows:
            self.assertNotIn(f"[{flag}]", label)
        self.assertEqual([(f, g, label) for f, k, g, label in rows if k == "ending"],
                         cli.flagsdata.endings())

    def test_apply_backup_restore(self):
        revision = self.call("show")[1]["revision"]
        edit = dict(revision=revision, name="Edited", stats={"vigor": 20}, echoes=1234,
                    insight=12, ng_cycle=2, items=[dict(section=0, slot=1, count=8),
                                                 dict(section=0, slot=2, remove=True),
                                                 dict(section=0, slot=0, level=5)])
        catalogue = names.Catalogue({"names": {}, "ids": {"weapon": [22000500]}})
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            code, result = self.call("apply", edit)
        self.assertEqual(code, 0, result)
        backup = Path(result["backup"])
        self.assertEqual((backup / "1/TEST/SPRJ0005/userdata0000").read_bytes(), self.original)
        m = model.SaveModel(self.file.read_bytes())
        self.assertEqual((m.name, m.level, m.echoes, m.insight, m.ng_cycle), ("Edited", 35, 1234, 12, 2))
        self.assertEqual([(i.slot, i.count, i.level) for i in m.items((0,))], [(0, 1, 5), (1, 8, None)])
        self.assertEqual(self.call("backups")[1][0]["name"], backup.name)
        code, result = self.call("restore", backup=backup.name)
        self.assertEqual(code, 0, result)
        self.assertTrue(Path(result["backup"]).is_dir())
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_moon_phase_show_and_apply(self):
        code, shown = self.call("show")
        self.assertEqual((code, shown["moon"]), (0, 0))
        for phase, bits in ((3, (True, True, True)), (1, (True, False, False)), (2, (True, True, False))):
            with self.subTest(phase=phase):
                code, result = self.call("apply", dict(revision=self.call("show")[1]["revision"], moon=phase))
                self.assertEqual(code, 0, result)
                m = model.SaveModel(self.file.read_bytes())
                self.assertEqual(tuple(m.flag(f) for f in (9800, 9801, 9802)), bits)
                self.assertEqual(self.call("show")[1]["moon"], phase)
        code, result = self.call("apply", dict(revision=self.call("show")[1]["revision"], moon=None, echoes=7))
        self.assertEqual(code, 0, result)
        self.assertEqual(self.call("show")[1]["moon"], 2)
        code, result = self.call("apply", dict(revision=self.call("show")[1]["revision"], moon=4))
        self.assertNotEqual(code, 0)
        m = model.SaveModel(self.file.read_bytes())
        m.set_flag(9801, False); m.set_flag(9802, True)  # a gap: the phase is the last one fully set
        self.assertEqual(cli.flagsdata.moon_phase(m), 1)

    def test_progress_findings_and_repairs(self):
        self.file.write_bytes(make_save(name="Tester", phantom=1))
        catalogue = names.Catalogue({"names": {}, "ids": {"weapon": [22000000, 22000300, 22000500, 22001000]},
                                     "progress": PROGRESS})
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            shown = self.call("show")[1]
            boss = next(f for f in shown["flags"] if f["kind"] == "boss")
            self.assertFalse(boss["on"])
            self.assertTrue(shown["findings"]["phantom"])
            self.assertEqual(shown["items"][0]["max_level"], 10)
            self.assertIsNone(shown["items"][1]["max_level"])
            edit = dict(revision=shown["revision"], flags=[dict(id=boss["id"], on=True)], repair=["phantom"])
            self.assertEqual(self.call("apply", edit)[0], 0)
            after = self.call("show")[1]
            self.assertTrue(next(f for f in after["flags"] if f["id"] == boss["id"])["on"])
            self.assertFalse(after["findings"]["phantom"])
            for bad in (dict(flags=[dict(id=1, on=True)]), dict(flags=[dict(id=boss["id"], on=1)]),
                        dict(repair=["everything"])):
                code, result = self.call("apply", dict(revision=after["revision"], **bad))
                self.assertEqual(code, 1, bad)
            self.assertEqual(self.call("show")[1]["revision"], after["revision"])

    def test_clear_boss_flag(self):
        m = model.SaveModel(self.original)
        m.set_flag(12411700, True)
        self.file.write_bytes(m.to_bytes())
        with patch.object(names.Catalogue, "load", return_value=names.Catalogue({"progress": PROGRESS})):
            revision = self.call("show")[1]["revision"]
            code, result = self.call("apply", dict(revision=revision, flags=[dict(id=12411700, on=False)]))
            self.assertEqual(code, 0, result)
            self.assertFalse(model.SaveModel(self.file.read_bytes()).flag(12411700))
            self.assertFalse(next(f for f in self.call("show")[1]["flags"] if f["id"] == 12411700)["on"])

    def test_ludwig_group_sets_and_clears(self):
        with patch.object(names.Catalogue, "load", return_value=names.Catalogue({"progress": PROGRESS})):
            self._ludwig()

    def _ludwig(self):
        for on in (True, False):
            revision = self.call("show")[1]["revision"]
            code, result = self.call("apply", dict(revision=revision, flags=[dict(id=13401800, on=on)]))
            self.assertEqual(code, 0, result)
            m = model.SaveModel(self.file.read_bytes())
            self.assertEqual((m.flag(13401800), m.flag(9471)), (on, on))
            self.assertEqual(next(f for f in self.call("show")[1]["flags"] if f["id"] == 13401800)["on"], on)

    def test_refuses_running_and_conflict(self):
        revision = self.call("show")[1]["revision"]
        edit = dict(revision=revision, echoes=1234)
        code, error = self.call("apply", edit, running=lambda: [1])
        self.assertEqual((code, error["type"]), (1, "GameRunning"))
        self.assertEqual(self.file.read_bytes(), self.original)
        self.assertEqual(self.call("backups")[1], [])
        self.file.write_bytes(make_save(echoes=600))
        code, error = self.call("apply", edit)
        self.assertEqual((code, error["type"]), (1, "EditConflict"))
        self.assertEqual(self.call("backups")[1], [])

    def test_allow_running_writes_while_the_game_runs(self):
        revision = self.call("show")[1]["revision"]
        argv = ["apply", "--user", str(self.user), "--kind", "solo", "--slot", "0", "--allow-running"]
        output = io.StringIO()
        code = cli.main(argv, io.StringIO(json.dumps(dict(revision=revision, echoes=1234))), output, lambda: [1])
        self.assertEqual(code, 0, output.getvalue())
        self.assertEqual(model.SaveModel(self.file.read_bytes()).echoes, 1234)
        self.assertEqual(len(self.call("backups")[1]), 1)

    def test_store_conflict_after_open(self):
        revision = self.call("show")[1]["revision"]
        def changed():
            self.file.write_bytes(make_save(echoes=900))
            return []
        code, error = self.call("apply", dict(revision=revision, echoes=1), running=changed)
        self.assertEqual((code, error["type"]), (1, "EditConflict"))
        self.assertEqual(self.call("backups")[1], [])

    def test_invalid_edit_and_backup_failure_do_not_write(self):
        revision = self.call("show")[1]["revision"]
        for edit in ({"revision": revision, "insight": -1}, {"echoes": 1}):
            self.assertEqual(self.call("apply", edit)[0], 1)
        with patch.object(store, "make_backup", side_effect=OSError("backup failed")):
            self.assertEqual(self.call("apply", dict(revision=revision, echoes=1))[0], 1)
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_restore_refuses_running_and_unknown_backup(self):
        revision = self.call("show")[1]["revision"]
        backup = self.call("apply", dict(revision=revision, echoes=1))[1]["backup"]
        edited = self.file.read_bytes()
        code, error = self.call("restore", backup=Path(backup).name, running=lambda: [1])
        self.assertEqual((code, error["type"]), (1, "GameRunning"))
        self.assertEqual(self.call("restore", backup="../elsewhere")[0], 1)
        self.assertEqual(self.file.read_bytes(), edited)

    def test_gems_sockets_icons_and_placeholders(self):
        d = bytearray(self.original)
        n = test_saveedit.NAME_AT + model.NORMAL_BEHIND_NAME
        # instance table: the inventory weapon with one filled slot, the Memory Altar, a loose gem, a rune
        none = (instances.NO_SLOT, 0)
        struct.pack_into("<15I", d, 0x54, 0x80800010, 22000300, 0, 0, 0, 1, 0xC0800002, *none * 4)
        struct.pack_into("<15I", d, 0x54 + 60, 0x80800011, 1000, 0, 0, 0, *none * 5)
        struct.pack_into("<8I", d, 0x54 + 120, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF)
        gem = 0x54 + 152
        struct.pack_into("<10I", d, gem, 0xC0800001, 0x80000000 | 124001, 1, 1, 13105, *[0xFFFFFFFF] * 5)
        struct.pack_into("<10I", d, gem + 40, 0xC0800002, 0x80000000 | 124001, 1, 2, 13105, *[0xFFFFFFFF] * 5)
        struct.pack_into("<10I", d, gem + 80, 0xC0800003, 0x80000000 | 129001, 2, 63, 600, 601, *[0xFFFFFFFF] * 4)
        test_saveedit.put_item(d, n, 3, 0xC0800001, 0x80000000 | 124001, 1, 8)
        test_saveedit.put_item(d, n, 4, 0x80800011, 1000, 1, 9)
        test_saveedit.put_item(d, n, 5, 0xC0800003, 0x80000000 | 129001, 1, 10)
        struct.pack_into("<I", d, n, 6)
        self.file.write_bytes(bytes(d))
        catalogue = names.Catalogue({
            "names": {"weapon": {22000000: "Test Cleaver"}, "effect": {13105: "Add blood ATK +2.5",
                      28101: "ATK DOWN -0.3%", 600: "Rune effect", 700: "Caryll effect"},
                      "gem": {1000005: "Test Gemstone", 2000005: "Triangle Gemstone", 1100005: "Cursed Gemstone",
                              16000016: "Test Rune"}},
            "ids": {"weapon": [22000300]}, "icons": {"weapon": {22000000: 1001}},
            "effects": {13105: [0, 5, 5, 0], 28101: [1, 0, 0, 0], 600: [0, 216, 16, 1], 601: [0, 0, 0, 1],
                        700: [0, 0, 0, 1]},
            "gemgen": {124001: 0, 129001: 10000000}})
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            shown = self.call("show")[1]
            items = shown["items"]
            self.assertNotIn(1000, [i["number"] for i in items if i["kind"] == "weapon"])
            weapon = next(i for i in items if i["kind"] == "weapon")
            self.assertEqual(weapon["sockets"], [dict(shape=1, gem="Triangle Gemstone")])
            loose = next(i for i in items if i["section"] == 0 and i["kind"] == "gem" and i["gem"]["type"] == 1)
            self.assertEqual((loose["name"], loose["gem"]["cursed"]), ("Test Gemstone", False))
            rune = next(i for i in items if i["kind"] == "gem" and i["gem"]["type"] == 2)
            self.assertEqual((rune["name"], rune["gem"]["sort"]), ("Test Rune", 1))
            socketed = next(i for i in items if i["section"] == cli.SOCKETED)
            self.assertTrue(socketed["locked"])
            self.assertEqual(socketed["gem"]["socketed_in"], dict(number=22000300, name="Test Cleaver"))
            self.assertIsNone(weapon["icon"])  # no --game: no icon files
            self.assertEqual(self.call("effects")[1], [dict(id=13105, text="Add blood ATK +2.5"),
                                                       dict(id=28101, text="ATK DOWN -0.3%")])
            revision = shown["revision"]
            for bad in ([], [13105] * 4, [600], [99], ["13105"]):
                edit = dict(revision=revision, gems=[dict(handle=loose["gem"]["handle"], effects=bad)])
                self.assertEqual(self.call("apply", edit)[0], 1, bad)
            for bad in (dict(gems=[dict(handle=rune["gem"]["handle"], effects=[700])]),
                        dict(items=[dict(section=0, slot=4, remove=True)])):
                self.assertEqual(self.call("apply", dict(revision=revision, **bad))[0], 1, bad)
            before = self.file.read_bytes()
            edit = dict(revision=revision, gems=[dict(handle=loose["gem"]["handle"], effects=[13105, 28101])])
            self.assertEqual(self.call("apply", edit)[0], 0)
            after = self.file.read_bytes()
            self.assertEqual([i for i in range(len(after)) if after[i] != before[i]], [gem + 20, gem + 21, gem + 22, gem + 23])
            again = next(i for i in self.call("show")[1]["items"] if i.get("gem", {}).get("handle") == 0xC0800001)
            self.assertEqual((again["name"], again["gem"]["cursed"]), ("Cursed Gemstone", True))
            # A copy is a new loose gem or rune with the source's record; the source is unchanged.
            revision = self.call("show")[1]["revision"]
            self.assertEqual(self.call("apply", dict(revision=revision, copy_gems=[0xDEAD]))[0], 1)
            code, reply = self.call("apply", dict(revision=revision, copy_gems=[0xC0800001, 0xC0800003]))
            self.assertEqual(code, 0, reply)
            items = self.call("show")[1]["items"]
            copies = [i for i in items if i.get("gem", {}).get("handle", 0) > 0xC0800010]
            self.assertEqual([(c["gem"]["type"], c["gem"]["shape"], c["section"]) for c in copies], [(1, 1, 0), (2, 63, 0)])
            self.assertEqual([e["id"] for e in copies[0]["gem"]["effects"]], [13105, 28101])
            self.assertEqual([e["id"] for e in copies[1]["gem"]["effects"]], [600, 601])
            self.assertEqual(self.call("slots")[1][0]["name"], "Tester")

    def test_add_gems_and_runes_only_from_the_games_own_pool(self):
        d = bytearray(self.original)
        n = test_saveedit.NAME_AT + model.NORMAL_BEHIND_NAME
        none = (instances.NO_SLOT, 0)
        struct.pack_into("<15I", d, 0x54, 0x80800010, 22000300, 0, 0, 0, *none * 5)
        struct.pack_into("<8I", d, 0x54 + 60, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF)
        self.file.write_bytes(bytes(d))
        catalogue = names.Catalogue({
            "names": {"effect": {13105: "Add blood ATK +2.5", 13106: "Cut effect text", 700: "Caryll effect",
                                 701: "Cut rune", 28101: "ATK DOWN -0.3%", 2107001: "Oath effect"},
                      "gem": {1000005: "Test Gemstone", 11000016: "Test Rune", 12000004: "Test Oath"}},
            "ids": {"weapon": [22000300]}, "icons": {},
            "effects": {13105: [0, 5, 5, 0], 13106: [0, 5, 5, 0], 28101: [1, 0, 0, 0], 700: [0, 216, 16, 1],
                        701: [0, 0, 0, 1], 2107001: [0, 1013, 4, 2]},
            "gemgen": {127000: 0, 127002: 0, 100301: 10000000, 400: 10000000, 2100301: 10000000, 100401: 10000000, 200000: 10000000},
            # id -> [name offset, shape bits, fixed effect]
            "gemrows": {127000: [0, 1, 13105], 127002: [0, 2, 13105], 100301: [10000000, 1, 700],
                        400: [10000000, 1, 700], 2100301: [10000000, 1, 700], 100401: [10000000, 1, 701],
                        200000: [10000000, 2, 2107001, 2107002, 2107003]},  # an oath rune with three fixed effects
            "reach": [13105, 700, 701, 28101]})  # 13106 has a name but no generator reaches it
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            self.assertEqual(self.call("catalog", edit=dict(category=8, text=""))[1],
                             [dict(number=700, name="Test Rune", icon=None, shape=1),
                              dict(number=2107001, name="Test Oath", icon=None, shape=2)])  # 701 has no name; 400 and 2100301 are other tables
            revision = self.call("show")[1]["revision"]
            for bad in ([dict(type=2, effect=701)], [dict(type=2, effect=99)], [dict(type=1, shape=1, effects=[13106])],
                        [dict(type=1, shape=4, effects=[13105])], [dict(type=1, shape=1, effects=[])],
                        [dict(type=1, shape=1, effects=[13105] * 4)], [dict(type=3)], [dict(type=2, effect=700, shape=1)]):
                self.assertEqual(self.call("apply", dict(revision=revision, add_gems=bad))[0], 1, bad)
            good = [dict(type=1, shape=2, effects=[13105, 28101]), dict(type=2, effect=700), dict(type=2, effect=2107001)]
            code, reply = self.call("apply", dict(revision=revision, add_gems=good))
            self.assertEqual(code, 0, reply)
            gems = [i["gem"] for i in self.call("show")[1]["items"] if i.get("gem")]
            self.assertEqual([(g["type"], g["shape"], g["gen"], [e["id"] for e in g["effects"]]) for g in gems],
                             [(1, 2, 127002, [13105, 28101]), (2, 1, 100301, [700]), (2, 2, 200000, [2107001, 2107002, 2107003])])
            # An effect the game never makes cannot be set on a gem, but one the gem already has stays.
            handle = gems[0]["handle"]
            revision = self.call("show")[1]["revision"]
            self.assertEqual(self.call("apply", dict(revision=revision, gems=[dict(handle=handle, effects=[13106])]))[0], 1)
            self.assertEqual(self.call("apply", dict(revision=revision, gems=[dict(handle=handle, effects=[28101, 13105])]))[0], 0)

    def test_a_mods_new_rune_is_offered_and_added(self):
        """A rune a Nocturne mod adds (Serpentry: GemGen 200060, oath effect 2130001, name key 12000010, icon offset
        1055) is in the Nocturne list only (not the game's rune list), and adding it writes the row's fixed effects; switching the
        mod off (set_mod_gems({})) leaves only the game's runes."""
        d = bytearray(self.original)
        struct.pack_into("<15I", d, 0x54, 0x80800010, 22000300, 0, 0, 0, *(instances.NO_SLOT, 0) * 5)
        struct.pack_into("<8I", d, 0x54 + 60, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF)
        self.file.write_bytes(bytes(d))
        catalogue = names.Catalogue({
            "names": {"effect": {2107001: "Oath effect"}, "gem": {12000004: "Test Oath"}},
            "ids": {"weapon": [22000300]}, "icons": {},
            "effects": {2107001: [0, 1013, 4, 2]}, "gemgen": {200000: 10000000},
            "gemrows": {200000: [10000000, 2, 2107001]}})
        mod = {"effects": {2130001: [0, 1055, 10, 2], 2130002: [0, 1055, 10, 2]}, "gemgen": {200060: 10000000},
               "gemrows": {200060: [10000000, 2, 2130001]},
               "gem": {12000010: "Serpentry", 12000004: "Renamed by the mod"},
               "effect": {2130001: "Transforms the head into a writhing mass of snakes"}}
        catalogue.set_mod_gems(mod)
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            self.assertEqual(self.call("catalog", edit=dict(category=8, text=""))[1],
                             [dict(number=2107001, name="Test Oath", icon=None, shape=2)])  # the game's text wins
            self.assertEqual(self.call("catalog", edit=dict(category=9, text="serp"))[1],
                             [dict(number=2130001, name="Serpentry", icon=None, category=8, shape=2)])
            self.assertEqual(catalogue.gem(200060, 2, [2130001])[1], 3000 + 200 + 1055)  # the mod's icon cell 4255
            revision = self.call("show")[1]["revision"]
            code, reply = self.call("apply", dict(revision=revision, add_gems=[dict(type=2, effect=2130001)]))
            self.assertEqual(code, 0, reply)
            gems = [i for i in self.call("show")[1]["items"] if i.get("gem")]
            self.assertEqual([(g["name"], g["gem"]["type"], g["gem"]["shape"], g["gem"]["gen"], g["gem"]["sort"],
                               [e["id"] for e in g["gem"]["effects"]]) for g in gems],
                             [("Serpentry", 2, 2, 200060, 2, [2130001])])
        catalogue.set_mod_gems({})
        self.assertEqual([e for _g, e, _s in catalogue.caryll_runes()], [2107001])
        self.assertEqual(catalogue.gem(200000, 2, [2107001])[0], "Test Oath")

    def test_subprocess_json_contract(self):
        script = Path(cli.__file__)
        for command, expected in (("slots", 0), ("invalid", 1)):
            result = subprocess.run([sys.executable, str(script), command, "--user", str(self.user),
                                     "--kind", "solo"], capture_output=True, text=True)
            self.assertEqual(result.returncode, expected)
            json.loads(result.stdout)
            self.assertEqual(result.stderr, "")

    @unittest.skipUnless(os.name == "nt", "Windows process inspection")
    def test_windows_process_inspection(self):
        self.assertIsInstance(cli.running_games(), list)

    def worker(self, requests, running=lambda: []):
        lines = "".join(r if isinstance(r, str) else json.dumps(r) + "\n" for r in requests)
        output = io.StringIO()
        code = cli.main(["worker", "--user", str(self.user), "--kind", "solo"], io.StringIO(lines), output, running)
        self.assertEqual(code, 0)
        return [json.loads(line) for line in output.getvalue().splitlines()]

    def test_worker_answers_each_request_with_the_same_checks(self):
        shown = self.call("show")[1]
        slots, show, bad, unknown, no_slot, other, applied, stale = self.worker([
            dict(command="slots"), dict(command="show", slot=0), "not json\n", dict(command="worker"), dict(command="show"),
            dict(command="slots", kind="nonsense"),
            dict(command="apply", slot=0, edit=dict(revision=shown["revision"], echoes=1234)),
            dict(command="apply", slot=0, edit=dict(revision=shown["revision"], echoes=99)),
        ])
        self.assertEqual(slots["result"][0]["name"], "Tester")
        self.assertEqual(show["result"], shown)
        self.assertIn("error", bad)
        self.assertEqual(unknown["error"], "unknown command")
        self.assertIn("slot", no_slot["error"])
        self.assertEqual(other["error"], "unknown save type")
        self.assertTrue(applied["result"]["backup"])
        self.assertEqual(stale["type"], "EditConflict")
        self.assertEqual(self.call("show")[1]["character"]["echoes"], 1234)

    def test_worker_refuses_a_write_while_the_game_runs(self):
        shown = self.call("show")[1]
        reply = self.worker([dict(command="apply", slot=0, edit=dict(revision=shown["revision"], echoes=7))], running=lambda: ["game"])[0]
        self.assertEqual(reply["type"], "GameRunning")
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_worker_keeps_the_catalogue(self):
        with patch.object(cli.names.Catalogue, "load", wraps=cli.names.Catalogue.load) as load:
            self.worker([dict(command="show", slot=0), dict(command="show", slot=0)])
        self.assertEqual(load.call_count, 1)

    def catalogue(self):
        return names.Catalogue({"names": {"goods": {1000: "Blood Vial", 1100: "Quicksilver Bullet"},
                                          "weapon": {4000000: "Hunter Axe"}, "armor": {40000: "Hunter Cap"}},
                                "ids": {"goods": [1000, 1100, 5], "weapon": [4000000, 4000100], "armor": [40000]}})

    def test_catalog_lists_named_items_only(self):
        with patch.object(names.Catalogue, "load", return_value=self.catalogue()):
            code, rows = self.call("catalog", dict(category=4, text="vial"))
            self.assertEqual((code, [r["number"] for r in rows]), (0, [1000]))
            self.assertEqual([r["name"] for r in self.call("catalog", dict(category=0))[1]], ["Hunter Axe"])
            self.assertEqual(self.call("catalog", dict(category=2))[0], 1)
            self.assertEqual(self.call("catalog", dict(text="x"))[0], 1)

    def test_add_items_through_apply(self):
        with patch.object(names.Catalogue, "load", return_value=self.catalogue()):
            revision = self.call("show")[1]["revision"]
            code, reply = self.call("apply", dict(revision=revision, add=[
                dict(category=4, number=1100, count=30), dict(category=0, number=4000000),
                dict(category=1, number=40000)]))
            self.assertEqual(code, 0, reply)
            rows = [r for r in self.call("show")[1]["items"] if r["section"] == 0]
        self.assertEqual([(r["kind"], r["number"], r["count"]) for r in rows[-3:]],
                         [("goods", 1100, 30), ("weapon", 4000000, 1), ("armor", 40000, 1)])
        self.assertEqual(self.call("slots")[1][0]["name"], "Tester")

    def gesture_catalogue(self):
        return names.Catalogue({"names": {"goods": {1000: "Blood Vial", 1100: "Quicksilver Bullet", 800: "Point Forward",
                                                    801: "Wave", 820: "Make Contact"},
                                          "weapon": {4000000: "Hunter Axe"}},
                                "ids": {"goods": [800, 801, 820, 1000, 1100], "weapon": [4000000]}})

    def test_character_options_appearance_gestures_and_storage(self):
        import base64
        raw = bytearray(test_saveedit.full_save(name="Tester"))
        n = test_saveedit.NAME_AT + model.NORMAL_BEHIND_NAME
        test_saveedit.put_item(raw, n, 3, 0xB0000334, 0x40000334, 1, 0)  # Make Contact held as an item
        struct.pack_into("<I", raw, n, 4)
        self.file.write_bytes(bytes(raw))
        with patch.object(names.Catalogue, "load", return_value=self.gesture_catalogue()):
            shown = self.call("show")[1]
            self.assertEqual([shown["character"][k] for k in ("gender", "voice", "origin")], [0, 0, 0])
            self.assertEqual(base64.b64decode(shown["character"]["face"]), bytes(model.FACE_BYTES))
            self.assertTrue(shown["storage"])
            self.assertEqual([(g["id"], g["name"], g["on"]) for g in shown["gestures"]],
                             [(800, "Point Forward", True), (801, "Wave", True), (820, "Make Contact", False)])
            self.assertEqual(shown["findings"]["gesture_items"], ["Make Contact"])
            # a gesture is not offered as an item and not added as one
            self.assertEqual([r["number"] for r in self.call("catalog", dict(category=4))[1]], [1000, 1100])
            self.assertEqual([(r["number"], r["name"]) for r in self.call("catalog", dict(category=10, text="con"))[1]],
                             [(820, "Make Contact")])
            self.assertEqual(len(self.call("catalog", dict(category=10))[1]), 3)
            for bad in (dict(add=[dict(category=4, number=820, count=1)]), dict(gender=2), dict(face="AAAA"),
                        dict(gestures=[dict(id=1000, on=True)]), dict(gestures=[dict(id=800, on=1)]),
                        dict(add=[dict(category=4, number=1100, count=1, storage=1)])):
                self.assertEqual(self.call("apply", dict(revision=shown["revision"], **bad))[0], 1, bad)
            self.assertEqual(self.file.read_bytes(), bytes(raw))
            face = base64.b64encode(bytes(range(model.FACE_BYTES))).decode()
            code, reply = self.call("apply", dict(
                revision=shown["revision"], gender=1, voice=2, origin=8, face=face,
                gestures=[dict(id=800, on=False)], repair=["gesture_items"],
                add=[dict(category=4, number=1100, count=30, storage=True), dict(category=0, number=4000000, storage=True)]))
            self.assertEqual(code, 0, reply)
            after = self.call("show")[1]
        self.assertEqual([after["character"][k] for k in ("gender", "voice", "origin", "face")], [1, 2, 8, face])
        self.assertEqual([g["id"] for g in after["gestures"] if g["on"]], [801, 820])
        self.assertEqual(after["findings"]["gesture_items"], [])
        self.assertEqual([(r["kind"], r["number"], r["count"]) for r in after["items"] if r["section"] == model.STORAGE],
                         [("goods", 1100, 30), ("weapon", 4000000, 1)])
        self.assertEqual(len([r for r in after["items"] if r["section"] == 0]), 3)

    def test_waiting_ending_is_offered_only_while_set_and_only_cleared(self):
        # An ending waits, Childhood's Beginning, the Doll's pick, and the bosses it needed dead: it plays again on
        # their flags, so they go with it.
        waiting = [12100730, 12100733, 12100734, 12101800, 12101850]
        other = 12401800  # another boss's kill flag stays
        self.assertNotIn(12100730, [f["id"] for f in self.call("show")[1]["flags"]])
        save = model.SaveModel(self.file.read_bytes())
        for f in waiting + [other]:
            save.set_flag(f)
        self.file.write_bytes(save.to_bytes())
        shown = self.call("show")[1]
        self.assertEqual([(f["kind"], f["on"]) for f in shown["flags"] if f["id"] == 12100730], [("ending", True)])
        for on, code in ((True, 1), (False, 0)):
            self.assertEqual(self.call("apply", dict(revision=shown["revision"], flags=[dict(id=12100730, on=on)]))[0], code)
        after = model.SaveModel(self.file.read_bytes())
        self.assertEqual([after.flag(f) for f in waiting + [other]], [False] * len(waiting) + [True])
        self.assertNotIn(12100730, [f["id"] for f in self.call("show")[1]["flags"]])

    def test_storage_takes_600_vials_and_bullets(self):
        self.file.write_bytes(test_saveedit.full_save(name="Tester"))
        goods = {900: "Quicksilver Bullets", 1000: "Blood Vial", 3000: "Blood Stone Shard"}
        catalogue = names.Catalogue({"names": {"goods": goods}, "ids": {"goods": list(goods)}})
        with patch.object(names.Catalogue, "load", return_value=catalogue):
            revision = self.call("show")[1]["revision"]
            for number, count, storage in ((900, 601, True), (1000, 601, True), (3000, 100, True), (900, 100, False), (1000, 100, False)):
                with self.subTest(number=number, count=count, storage=storage):
                    self.assertEqual(self.call("apply", dict(revision=revision, add=[
                        dict(category=4, number=number, count=count, storage=storage)]))[0], 1)
            code, reply = self.call("apply", dict(revision=revision, add=[
                dict(category=4, number=n, count=c, storage=True) for n, c in ((900, 600), (1000, 600), (3000, 99))]))
            self.assertEqual(code, 0, reply)
            stored = [(r["number"], r["count"]) for r in self.call("show")[1]["items"] if r["section"] == model.STORAGE]
        self.assertEqual(stored, [(900, 600), (1000, 600), (3000, 99)])

    def test_add_items_refuses_what_is_not_offered(self):
        bad = ([dict(category=4, number=999)], [dict(category=4, number=1000, count=100)],
               [dict(category=4, number=1000, count=0)], [dict(category=0, number=4000100)],
               [dict(category=8, number=1)], [dict(category=4, number=100)], [dict(category=4, number=5)],
               [dict(category=4, number="1000")], [dict(category=4, number=1000, extra=1)], "x")
        with patch.object(names.Catalogue, "load", return_value=self.catalogue()):
            revision = self.call("show")[1]["revision"]
            for add in bad:
                with self.subTest(add=add):
                    self.assertEqual(self.call("apply", dict(revision=revision, add=add))[0], 1)
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_cut_content_is_named_but_never_added(self):
        cat = names.Catalogue({"names": {"goods": {1000: "Blood Vial"}}, "ids": {"armor": [40000, 902000], "goods": [1000]}})
        self.assertEqual(cat.name(1, 902000), "[CUT] Arms")
        self.assertIsNone(cat.name(1, 40000))
        with patch.object(names.Catalogue, "load", return_value=cat):
            self.assertEqual(self.call("catalog", dict(category=1))[1], [])
            revision = self.call("show")[1]["revision"]
            self.assertEqual(self.call("apply", dict(revision=revision, add=[dict(category=1, number=902000)]))[0], 1)
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_gem_preview_uses_the_saved_gems_rule(self):
        class Fake:
            effects = None

            def gem(self, gen, shape, effects):
                Fake.effects = (gen, shape, effects)
                return "Gold Radial Blood Gem", 3007, True

        with patch.object(cli.names.Catalogue, "load", return_value=Fake()):
            reply = self.worker([dict(command="gem_preview", edit=dict(gen=5, shape=1, effects=[7, 8]))])[0]
            bad = self.worker([dict(command="gem_preview", edit=dict(shape=1))])[0]
        self.assertEqual(Fake.effects, (5, 1, [7, 8]))
        self.assertEqual(reply["result"], dict(name="Gold Radial Blood Gem", icon=None, cursed=True))
        self.assertIn("error", bad)
        self.assertEqual(self.file.read_bytes(), self.original)

    def test_the_rune_list_is_never_cut_so_the_oath_runes_at_its_end_show(self):
        class Runes:  # the game has 67 Caryll rows before the six oath runes
            mod_gem_rows = set()
            def caryll_runes(self):
                return [(100000 + k, 1100000 + k, 1) for k in range(67)] + [(200000 + 10 * k, 2100000 + k, 2) for k in range(6)]

            def gem(self, gen, shape, effects):
                return (f"Rune {effects[0]}", None, None)
        rows = cli.rune_catalog(Runes(), "", None, None)
        self.assertEqual(len(rows), 73)
        self.assertEqual([r["shape"] for r in rows].count(2), 6)


class ModDataCacheTests(unittest.TestCase):
    """The worker reads the mods' items and bosses once (about a second each request before), again when they change."""

    def test_mod_data_is_kept_until_the_mods_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            mods = Path(tmp) / "Mods"
            mods.mkdir()
            config = Path(tmp) / "mods.json"
            config.write_text('{"order": []}\n', encoding="utf-8")
            args = cli.argparse.Namespace(user=Path(tmp) / "user", game=tmp, mods=str(mods), mods_config=str(config))
            catalogue = type("Catalogue", (), {"progress": None})()
            calls = []
            with patch.object(names, "read_mod_items", lambda *a: calls.append("items") or {1: "a"}), \
                 patch.object(names, "read_mod_gems", lambda *a: calls.append("gems") or {"gemrows": {3: [0]}}), \
                 patch.object(names, "read_mod_bosses", lambda *a: calls.append("bosses") or [(2, "b")]):
                kept = {}
                self.assertEqual(cli.mod_data(args, catalogue, kept), ({1: "a"}, [(2, "b")], {"gemrows": {3: [0]}}))
                cli.mod_data(args, catalogue, kept)
                self.assertEqual(calls, ["items", "gems", "bosses"])  # the second request reads nothing
                (mods / "NewMod").mkdir()  # a mod installed: the Mods folder changed
                cli.mod_data(args, catalogue, kept)
                self.assertEqual(len(calls), 6)
                config.write_text('{"order": ["NewMod"]}\n', encoding="utf-8")  # a mod enabled
                os.utime(config, ns=(1, 1))
                cli.mod_data(args, catalogue, kept)
                self.assertEqual(len(calls), 9)
                cli.mod_data(args, catalogue, None)  # a single run (no worker) always reads
                self.assertEqual(len(calls), 12)


if __name__ == "__main__":
    unittest.main()
