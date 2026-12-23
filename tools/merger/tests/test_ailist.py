"""The AI script lists (.luainfo, .luagnl) on small fixtures: layout, additions, deletions, conflicts, damaged files."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
from common import MergeError, Report, containers
from merge_ailist import read_goals, read_names, write_goals, write_names
from merge_any import describe, merge_payload


def battle(goal, name, interrupt=True):
    return goal, int(interrupt), name, None


def logic(goal, name):
    return goal, 0x100, name + "_Logic", name + "_Interupt"


BASE = [battle(300, "Wolf300Battle"), logic(300, "Wolf300"), battle(100, "Crow100Battle", False)]


class AiListTests(unittest.TestCase):
    def merge(self, kind, base, *mods):
        """The merged entries of mods A, B, ... in that order; the report is self.report."""
        read, write = {"luainfo": (read_goals, write_goals), "luagnl": (read_names, write_names)}[kind]
        self.report, self.counts = Report("fixture"), {}
        data = merge_payload(self.report, "", "m99." + kind, None if base is None else write(base),
                             [("AB"[i], write(mod)) for i, mod in enumerate(mods)], None, self.counts)
        self.assertEqual(len(data) % 16, 0)
        return read(data)

    def test_layout(self):
        """The bytes of both files, spelled out."""
        info = (b"LUAI" + struct.pack("<3i", 1, 2, 0) + struct.pack("<ii2q", 7, 1, 64, 0)
                + struct.pack("<ii2q", 7, 0x100, 68, 72) + "A\0B\0C\0".encode("utf-16-le") + bytes(4))
        self.assertEqual(read_goals(info), [(7, 1, "A", None), (7, 0x100, "B", "C")])
        self.assertEqual(write_goals(read_goals(info)), info)
        names = struct.pack("<3q", 24, 30, 0) + "ab\0c\0".encode("utf-16-le") + bytes(14)
        self.assertEqual(read_names(names), ["ab", "c"])
        self.assertEqual(write_names(["ab", "c"]), names)
        self.assertEqual(read_goals(write_goals([])), [])
        self.assertEqual(read_names(write_names([])), [])

    def test_other_padding_reads(self):
        """Tools that add entries leave another number of zeros at the end."""
        self.assertEqual(read_names(write_names(["ab", "c"]) + bytes(6)), ["ab", "c"])
        self.assertEqual(read_goals(write_goals(BASE) + bytes(2)), BASE)

    def test_additions_of_both_mods(self):
        a, b = [battle(500, "Ape500Battle"), logic(500, "Ape500")], [battle(400, "Rat400Battle")]
        # Each block follows the entry it stood behind; an entry in the middle stays there.
        self.assertEqual(self.merge("luainfo", BASE, BASE + a, BASE[:1] + b + BASE[1:]), BASE[:1] + b + BASE[1:] + a)
        self.assertEqual(self.merge("luainfo", BASE, BASE + b, BASE + a), BASE + a + b)
        self.assertEqual(self.report.lines, [])
        self.assertEqual(describe(self.counts), "3 AI goals merged")
        self.assertEqual(self.merge("luagnl", ["z", "a"], ["z", "a", "n", "m"], ["z", "k", "a"]),
                         ["z", "k", "a", "n", "m"])
        self.assertEqual(describe(self.counts), "3 AI names merged")

    def test_same_order_as_the_scripts(self):
        """New goals stand in the order of the new scripts in the merged binder."""
        def binder(goals):
            files = [(i, "%06d_%s.lua" % (g[0], "logic" if g[1] >> 8 else "battle"), b"x") for i, g in enumerate(goals)]
            return synth.bnd(files + [(1000, "m99.luainfo", write_goals(goals))])
        mods = [("A", binder(BASE + [battle(500, "Ape500Battle"), battle(200, "Ox200Battle")])),
                ("B", binder(BASE + [battle(400, "Rat400Battle")]))]
        for order in (mods, mods[::-1]):
            out = merge_payload(Report("fixture"), "", "m99.luabnd", binder(BASE), order, None, {})
            entries = containers.bnd4_read(out)["entries"]
            goals = read_goals(entries[-1][3])
            self.assertEqual(len(goals), 6)
            self.assertEqual([e[2] for e in entries[:-1]],
                             ["%06d_%s.lua" % (g[0], "logic" if g[1] >> 8 else "battle") for g in goals])

    def test_same_addition_once(self):
        new = battle(500, "Ape500Battle")
        self.assertEqual(self.merge("luainfo", BASE, BASE + [new], BASE + [new, battle(1, "X")]),
                         BASE + [new, battle(1, "X")])
        self.assertEqual(self.report.conflicts, 0)
        self.assertEqual(self.merge("luagnl", ["a"], ["a", "n", "n"], ["a", "n", "m"]), ["a", "n", "m"])

    def test_deletions(self):
        # A new entry whose anchor is gone goes to the end.
        self.assertEqual(self.merge("luainfo", BASE, BASE[1:], BASE[:1] + [battle(400, "Rat400Battle")] + BASE[1:]),
                         BASE[1:] + [battle(400, "Rat400Battle")])
        self.assertEqual(self.report.conflicts, 0)
        self.assertEqual(self.merge("luagnl", ["a", "b", "c"], ["a", "c"], ["a", "b", "c", "d"]), ["a", "c", "d"])

    def test_conflicts(self):
        a, b = [battle(300, "Dog300Battle")] + BASE[1:], [battle(300, "Wolf300Battle", False)] + BASE[1:]
        self.assertEqual(self.merge("luainfo", BASE, a, b), b)
        self.assertEqual(self.report.lines, ['CONFLICT fixture goal 300 battle: A "Dog300Battle" with interrupt, '
                                             'B "Wolf300Battle" without interrupt -> B wins'])
        self.assertEqual(self.merge("luainfo", BASE, b, a), a)
        # A new id both mods use, a change against a deletion.
        c, d = BASE + [logic(500, "Ape500")], BASE[:1] + BASE[2:] + [logic(500, "Yak500")]
        e = BASE[:1] + [logic(300, "Fox300")] + BASE[2:]
        self.assertEqual(self.merge("luainfo", BASE, c, d), d)
        self.assertEqual(self.report.lines, ['CONFLICT fixture goal 500 logic: '
                                             'A "Ape500_Logic" interrupt "Ape500_Interupt", '
                                             'B "Yak500_Logic" interrupt "Yak500_Interupt" -> B wins'])
        self.assertEqual(self.merge("luainfo", BASE, d, e), e + [logic(500, "Yak500")])
        self.assertEqual(self.report.lines, ['CONFLICT fixture goal 300 logic: A deletes it, '
                                             'B "Fox300_Logic" interrupt "Fox300_Interupt" -> B wins'])
        self.assertEqual(self.merge("luainfo", BASE, e, d), d)
        self.assertEqual(self.report.conflicts, 1)

    def test_file_the_game_lacks(self):
        self.assertEqual(self.merge("luainfo", None, BASE[:2], BASE[1:]), [BASE[0], BASE[1], BASE[2]])
        self.assertEqual(self.merge("luagnl", None, ["b", "a"], ["b", "c"]), ["b", "c", "a"])

    def test_damaged_files(self):
        info, names = write_goals(BASE), write_names(["ab", "c"])
        bad_info = [b"", info[:20], info[:70], info[:-12], b"LUAX" + info[4:], info[:4] + b"\2" + info[5:],
                    info[:8] + b"\xff\xff\xff\xff" + info[12:], info + b"\1",
                    info[:24] + struct.pack("<q", 8) + info[32:],
                    write_goals(BASE + BASE[:1])]
        bad_names = [b"", names[:12], names[:26], names + b"\1", struct.pack("<2q", -4, 0) + names[16:],
                     struct.pack("<2q", 1 << 40, 0) + names[16:]]
        for kind, good, bad in (("luainfo", info, bad_info), ("luagnl", names, bad_names)):
            for i, data in enumerate(bad):
                with self.subTest(kind=kind, case=i), self.assertRaises(MergeError):
                    merge_payload(Report("fixture"), "", "m99." + kind, good, [("A", good), ("B", data)], None, {})

    def test_damaged_file_in_a_binder(self):
        """The later mod's whole list is taken and the log says why; the binder's other files still merge."""
        def binder(goals, names):
            return synth.bnd([(0, "m99.luainfo", goals), (1, "m99.luagnl", write_names(names))])
        report, counts = Report("fixture"), {}
        damaged = b"LUAX" + write_goals(BASE)[4:]
        out = merge_payload(report, "", "m99.luabnd", binder(write_goals(BASE), ["a"]),
                            [("A", binder(write_goals(BASE[1:]), ["a", "b"])), ("B", binder(damaged, ["a", "c"]))],
                            None, counts)
        entries = containers.bnd4_read(out)["entries"]
        self.assertEqual(entries[0][3], damaged)
        self.assertEqual(sorted(read_names(entries[1][3])), ["a", "b", "c"])
        self.assertEqual(report.conflicts, 1)
        self.assertIn("kept whole from B (unsupported luainfo header)", report.lines[1])


if __name__ == "__main__":
    unittest.main()
