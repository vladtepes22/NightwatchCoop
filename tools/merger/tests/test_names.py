"""Names of behaviour variables and events through a merge, and script lines two mods add at one place. Made-up files."""
import io
import os
import shutil
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth  # noqa: E402
import merge_hkx as hkx  # noqa: E402
import merger  # noqa: E402
from check_names import graph_names, lost_names, script_texts  # noqa: E402
from common import MergeError, Report  # noqa: E402
from havok import Packfile  # noqa: E402
from merge_hks import merge_hks, scan  # noqa: E402
from test_movesets import pack  # noqa: E402

EVENTS = ("W_Attack",)


def graph(variables=("Speed", "Moon"), clips=(), events=EVENTS, values=None):
    """A graph whose last object of the game is its string table, as in the game's c0000.hkx; new clips stand behind it.
    The game's own table ends right at its length: 64 + 8 + 9 + 16 + 6 + 5 bytes."""
    data, local, links, virtual = bytearray(128), [(16, 64)], [], [(0, "hkbBehaviorGraph")]
    struct.pack_into("<II", data, 24, 1 + len(clips), 0x80000000 | max(7, 1 + len(clips)))

    def clip(name, slot):
        obj = len(data)
        virtual.append((obj, "hkbClipGenerator"))
        links.append((64 + slot * 8, obj))
        local.append((obj + 56, obj + 64))
        data.extend(bytes(80))
        data[obj + 64:obj + 64 + len(name)] = name.encode()

    clip("default", 0)
    if values is not None:  # a list of numbers inside its object
        obj = len(data)
        virtual.append((obj, "hkbVariableValueSet"))
        links.append((40, obj))
        local.append((obj + 16, obj + 32))
        data.extend(bytes(32) + struct.pack("<%dI" % len(values), *values))
        data.extend(bytes(-len(data) % 16))
        struct.pack_into("<II", data, obj + 24, len(values), 0x80000000 | len(values))
    obj = len(data)
    virtual.append((obj, "hkbBehaviorGraphStringData"))
    data.extend(bytes(0x50))
    for field, names in ((0x10, events), (0x30, variables)):
        data.extend(bytes(-len(data) % 8))
        at = len(data)
        local.append((obj + field, at))
        struct.pack_into("<II", data, obj + field + 8, len(names), 0x80000000 | len(names))
        data.extend(bytes(8 * len(names)))
        for i, name in enumerate(names):
            local.append((at + 8 * i, len(data)))
            data.extend(name.encode() + b"\0")
    data.extend(bytes(-len(data) % 16))
    for i, name in enumerate(clips):
        clip(name, i + 1)
    return pack(data, local, links, virtual)


def variables(data):
    model = Packfile(data)
    obj = next(o for o in model.objects if model.cls[o] == "hkbBehaviorGraphStringData")
    return model.string_array(obj + 0x30)[3]


class GraphNames(unittest.TestCase):
    def test_a_name_that_ends_past_the_games_table_stays_whole(self):
        for name in ("Gun", "GunOfTheOldHunter", "G" * 100):
            new = graph(("Speed", "Moon", name), ("one",))
            for mods in ([("A", graph(clips=("two",))), ("B", new)], [("B", new), ("A", graph(clips=("two",)))]):
                report = Report("x")
                merged, _ = hkx.merge_hkx("", graph(), mods, report)
                self.assertEqual(variables(merged), ["Speed", "Moon", name])
                self.assertEqual(report.conflicts, 0)
                again, _ = hkx.merge_hkx("", graph(), [("AB", merged), mods[0]], report)
                self.assertEqual(variables(again), ["Speed", "Moon", name])

    def test_a_list_of_numbers_that_ends_in_zeros_past_the_games_length(self):
        base = graph(values=[1, 2, 3, 4])
        for more in ([5], [0], [0] * 5):
            merged, _ = hkx.merge_hkx("", base, [("A", graph(values=[1, 2, 3, 4] + more)),
                                                 ("B", graph(clips=("two",), values=[1, 2, 3, 4]))], Report("x"))
            model = Packfile(merged)
            obj = next(o for o in model.objects if model.cls[o] == "hkbVariableValueSet")
            size = 4 + len(more)
            self.assertGreaterEqual(model.ends[obj], model.local[obj + 16] + 4 * size)
            self.assertEqual(list(struct.unpack_from("<%dI" % size, model.data.data, model.local[obj + 16])),
                             [1, 2, 3, 4] + more)


GAME = "function Act()\n    if a then\n        go(1)\n    elseif b then\n        go(2)\n        return TRUE\n    end\n    stop()\nend\n"


class SamePlace(unittest.TestCase):
    def merge(self, a, b, base=GAME):
        report = Report("x.hks")
        out, _ = merge_hks("", "x.hks", base.encode(), [("A", a.encode()), ("B", b.encode())], report)
        scan(out.decode())
        return out.decode(), report

    def add(self, before, a, b):
        return self.merge(GAME.replace(before, a + before, 1), GAME.replace(before, b + before, 1))

    def test_statements_of_both_stay(self):
        a, b = "    if x then\n        return FALSE\n    end\n", "    gun()\n"
        out, report = self.add("    if a then\n", a, b)
        self.assertEqual(out, GAME.replace("    if a", a + b + "    if a"))
        self.assertEqual(report.conflicts, 0)
        self.assertEqual(report.lines, ["INFO x.hks: function Act, line 2: added at the same place, all kept: "
                                        "A: if x then | return FALSE | end, then B: gun()"])
        out, _ = self.add("    if a then\n", b, a)
        self.assertEqual(out, GAME.replace("    if a", b + a + "    if a"))

    def test_branches_of_both_stay_the_later_mods_first(self):
        a, b = ("    elseif %s then\n        go(%d)\n        return TRUE\n" % x for x in (("c", 3), ("d", 4)))
        out, report = self.add("    end\n    stop", a, b)
        self.assertEqual(out, GAME.replace("    end\n    stop", b + a + "    end\n    stop"))
        self.assertEqual(report.conflicts, 0)

    def test_branches_a_line_comparison_sees_shifted(self):
        """The line before the new branch is also its last line: the comparison may say it was added before that line."""
        tail = "".join("    elseif %s then\n        return TRUE\n" % c for c in "efgh")
        base = "function Act()\n    if a then\n        return TRUE\n%s    end\nend\n" % tail
        a, b = ("    elseif %s then\n        return TRUE\n" % c for c in "cd")
        out, report = self.merge(base.replace(tail, a + tail), base.replace(tail, b + tail), base)
        self.assertEqual(out, base.replace(tail, b + a + tail))
        self.assertEqual(report.conflicts, 0)

    def test_a_statement_goes_before_a_branch(self):
        branch, line = "    elseif c then\n        go(3)\n", "        more()\n"
        for a, b in ((branch, line), (line, branch)):
            out, report = self.add("    elseif b", a, b)
            self.assertEqual(out, GAME.replace("    elseif b", line + branch + "    elseif b"))
            self.assertEqual(report.conflicts, 0)

    def test_the_same_lines_and_more_are_taken_once(self):
        out, report = self.add("    stop()\n", "    gun()\n", "    gun()\n    more()\n")
        self.assertEqual(out, GAME.replace("    stop", "    gun()\n    more()\n    stop"))
        self.assertEqual(report.conflicts, 0)

    def test_what_would_not_be_sound_stays_a_clash(self):
        end, top = "    end\n    stop", "    stop()\n"
        for before, a, b in (
                (end, "    else\n        go(3)\n", "    else\n        go(4)\n"),
                (end, "    else\n        go(3)\n", "    elseif d then\n        go(4)\n"),
                (end, "    elseif c then\n        go(3)\n", "    elseif c then\n        go(4)\n"),  # one condition
                (top, "    local n = 1\n    go(n)\n", "    local n = 2\n    go(n, n)\n"),
                (top, "    local n = 1\n    go(n)\n", "    more(n)\n"),
                (top, "    local function f()\n        go(5)\n    end\n", "    f()\n"),
                (top, "    if c then\n        go(3)\n    end\n", "    if c then\n        go(4)\n    end\n")):
            out, report = self.add(before, a, b)
            self.assertEqual(out, GAME.replace(before, b + before, 1), (a, b))
            self.assertEqual(report.conflicts, 1)
            self.assertIn("B wins", report.lines[0])
            self.assertIn("kept of B: " + b.split("\n")[0].strip(), report.lines[1])
            self.assertIn("lost of A: ", report.lines[1])

    def test_lines_inside_a_block_one_mod_puts_around(self):
        a = GAME.replace("    stop()\n", "    if c then\n    stop()\n    end\n")
        with self.assertRaises(MergeError):  # gun() may not land inside A's block: the later mod's file is taken
            self.merge(a, GAME.replace("    stop()\n", "    gun()\n    stop()\n"))

    def test_a_changed_line_says_what_was_lost(self):
        a, b = GAME.replace("if a then", "if a or c then"), GAME.replace("if a then", "if a or d then")
        out, report = self.merge(a, b)
        self.assertEqual(out, b)
        self.assertEqual(report.lines[1], "INFO x.hks: function Act, line 2: kept of B: if a or d then; lost of A: if a or "
                                          "c then")


    def test_a_condition_both_changed_at_different_terms(self):
        """The game's line is known by its hash only; one mod writes the game's texts, the other the names for them."""
        head = 'Kind = "\u7a2e\u985e"\nAct_R2 = 1\n'
        line = head + "function Act()\n    if env(Act, Act_R2) == 1 and (%s) then\n        go()\n    end\nend\n"
        game = line % " or ".join("env(Kind, Right) == %d" % n for n in (22, 37, 38, 155, 157))
        a = line % "env(Kind, Right) == 22 or env(Kind, Right) == 37 or env(Kind, Right) == 38 or (env(Kind, Right) == 155 or env(Kind, Right) == 162) or env(Kind, Right) == 157"
        b = (line % " or ".join("env(Kind, Right) == %d" % n for n in (22, 37, 157, 38, 155))).replace("Kind,", '"\u7a2e\u985e",').replace("Act_R2)", "1)")
        for mods in ((a, b), (b, a)):
            out, report = self.merge(*mods, game)
            got = out.replace('"\u7a2e\u985e",', "Kind,").replace("Act_R2)", "1)").split(" and (")[1].split(") then")[0]
            self.assertEqual(got.replace("env(Kind, Right) == ", ""), "22 or 37 or 157 or 38 or (155 or 162)")
            self.assertEqual(report.conflicts, 0)
            self.assertIn("the conditions of A and B in one line", report.lines[0])

    def test_conditions_that_do_not_combine(self):
        game = GAME.replace("if a then", "if a or b or c then")
        for a, b in (("if a or b or c or x then", "if a or b or c or y then"),   # one place
                     ("if g and a or b or c then", "if a or b or c or x then"),  # an `and`: what it guards is unclear
                     ("if a or x or c then", "if a or y or c then")):
            out, report = self.merge(*(game.replace("if a or b or c then", c) for c in (a, b)), game)
            self.assertIn(b, out)
            self.assertEqual(report.conflicts, 1)


class LostNames(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merger-test-")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def put(self, folder, model, script=None):
        root = os.path.join(self.dir, folder, "dvdroot_ps4")
        synth.write(os.path.join(root, "chr", "c0000.anibnd.dcx"),
                    synth.dcx(synth.bnd([(0, "N:\\x\\Behaviors\\c0000.hkx", model)])))
        if script:
            synth.write(os.path.join(root, "action", "script", "c0000.hks"), script)

    def merge(self, *mods):
        out = os.path.join(self.dir, "out")
        text = io.StringIO()
        with redirect_stdout(text), redirect_stderr(text):
            code = merger.main(["merge", "--game", os.path.join(self.dir, "game"), "--out", out, "--log", out + ".log"] +
                               [a for m in mods for a in ("--mod", os.path.join(self.dir, m))])
        self.assertEqual(code, 0, text.getvalue())
        return [line for line in text.getvalue().splitlines() if line.startswith("WARNING") or "no merged script" in line]

    def test_the_merge_says_when_a_name_of_the_script_is_gone(self):
        script = b'function Act()\n    hkbSetVariable("Gun", 1) -- "Axe"\nend\n'
        self.put("game", graph())
        self.put("A", graph(("Speed", "Moon", "Gun"), ("one",)), script)
        self.put("B", graph(("Speed", "Moon", "Axe"), ("two",)))
        self.put("C", graph(clips=("three",)))
        self.assertEqual(self.merge("A", "C"), [])
        shutil.rmtree(os.path.join(self.dir, "out"))
        warning, = self.merge("A", "B")  # both add a variable: the table is B's
        self.assertTrue(warning.startswith(
            'WARNING this merge will not work right: action\\script\\c0000.hks uses the variable "Gun" of A, and the merged '
            'chr\\c0000.anibnd.dcx does not have it.'), warning)
        shutil.rmtree(os.path.join(self.dir, "out"))
        self.assertEqual(self.merge("B", "A"), ['INFO chr\\c0000.anibnd.dcx: without the variable "Axe" of B, which no '
                                                'merged script uses'])

    def test_a_cut_name(self):
        def files(*models):
            return [synth.dcx(synth.bnd([(0, "N:\\x\\c0000.hkx", m)])) for m in models]
        game, mod, cut = files(graph(), graph(("Speed", "Moon", "Gun"), events=EVENTS + ("W_Gun",)),
                               graph(("Speed", "Moon", "Gu"), events=EVENTS + ("W_Gun",)))
        self.assertEqual(lost_names("chr/c0000.anibnd.dcx", game, [("A", mod)], cut), [("variable", "Gun", "A", "Gu")])
        self.assertEqual(lost_names("chr/c0000.anibnd.dcx", game, [("A", mod)], mod), [])
        self.assertIn(("event", "W_Gun"), graph_names(graph(events=("W_Gun",))))

    def test_script_texts(self):
        self.assertEqual(script_texts(b"act(\"a b\", 'c') -- \"d\"\n"), {"a b", "c"})
        self.assertIn("W_Gun", script_texts(b"\x1bLuaQ\0\x06\0\0\0W_Gun\0"))


if __name__ == "__main__":
    unittest.main()
