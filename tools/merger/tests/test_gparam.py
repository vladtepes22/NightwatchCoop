"""Lighting files (merge_gparam.py) on synthetic files."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth  # noqa: E402
from common import MergeError, Report  # noqa: E402
from merge_any import Context, kind_of, merge_payload  # noqa: E402
from merge_gparam import merge_gparam, read_gparam, write_gparam  # noqa: E402


def f(value):
    return struct.pack("<f", value)


def color(*value):
    return struct.pack("<4f", *value)


def light(sets, **more):
    """sets = {id: (sharpness, colour red)}: a group with a float, a byte and a vector, and one with a single set."""
    return synth.gparam({
        "LightSet": {"Sharpness": (9, {i: f(s) for i, (s, _) in sets.items()}),
                     "Enable": (11, {i: b"\1" for i in sets}),
                     "Color": (14, {i: color(c, 0, 0, 1) for i, (_, c) in sets.items()})},
        "Fog": {"Alpha": (9, {0: f(more.pop("fog", 0.5))}), "Id": (more.pop("kind", 3), {0: more.pop("value", f(4))})},
        "Snow": {"Rate": (9, {})}}, **more)


BASE = {0: (0.1, 1), 10: (0.2, 2), 100: (0.3, 3)}


def values(data, group, param):
    return {k[0]: v for k, v in read_gparam(data)["groups"][group]["params"][param]["values"].items()}


class Gparam(unittest.TestCase):
    def merge(self, base, *mods):
        report = Report("m.gparam.dcx")
        self.taken = None
        out, self.taken = merge_gparam("", base, list(mods), report)
        return out, report

    def test_layout(self):
        data = light(BASE, block=b"x" * 68, lists={0: (100, 0, 10), 7: (0,)}, notes={("LightSet", 10): "indoor"})
        self.assertEqual(kind_of("m.gparam", data), "gparam")
        self.assertEqual(write_gparam(read_gparam(data)), data)
        head = struct.unpack_from("<18i", data, 8)
        self.assertEqual((head[0], head[2], head[4], head[11]), (3, 3, 0x50, 2))
        self.assertEqual(data[head[8]:head[8] + 12], f(0.1) + f(0.2) + f(0.3))
        self.assertEqual(data[head[8] + 12:head[8] + 16], b"\1\1\1\0")  # each param's values start on 4 bytes
        self.assertEqual(struct.unpack_from("<3i", data, head[9]), (0, 10, 100))
        self.assertEqual(self.merge(data)[0], data)

    def test_values_and_new_sets_of_both(self):
        base = light(BASE, lists={0: (100, 0, 10)})
        a = light({**BASE, 10: (0.9, 2)}, fog=0.7, lists={0: (100, 0, 10)})
        b = light({0: (0.1, 1), 10: (0.2, 8), 50: (0.5, 5), 100: (0.3, 3)}, lists={0: (100, 0, 10, 50)},
                  notes={("LightSet", 50): "cave"})
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            out, report = self.merge(base, *mods)
            self.assertEqual(report.lines, [])
            self.assertEqual(self.taken, 6)
            self.assertEqual(values(out, 0, 0), {0: f(0.1), 10: f(0.9), 50: f(0.5), 100: f(0.3)})
            self.assertEqual(list(values(out, 0, 2)), [0, 10, 50, 100])
            self.assertEqual(values(out, 0, 2)[10], color(8, 0, 0, 1))
            self.assertEqual(values(out, 1, 0), {0: f(0.7)})
            model = read_gparam(out)
            self.assertEqual(model["groups"][0]["comments"][50, 0], "cave")
            self.assertEqual(model["lists"][0, 0], (100, 0, 10, 50))

    def test_clash_and_rounding(self):
        base = light(BASE)
        a, b = light({**BASE, 0: (0.5, 1)}), light({**BASE, 0: (0.6, 1)})
        out, report = self.merge(base, ("A", a), ("B", b))
        self.assertEqual(values(out, 0, 0)[0], f(0.6))
        self.assertEqual(report.lines, ["CONFLICT m.gparam.dcx LightSet set 0 LightSet Sharpness: A 0.5, B 0.6 -> "
                                        "B wins"])
        rounded = struct.pack("<I", struct.unpack("<I", f(0.1))[0] + 6)
        c = light({**BASE, 0: (struct.unpack("<f", rounded)[0], 1)})
        out, report = self.merge(base, ("A", a), ("C", c))
        self.assertEqual((values(out, 0, 0)[0], report.lines), (f(0.5), []))
        out, _ = self.merge(base, ("C", c), ("D", light(BASE, fog=1)))
        self.assertEqual(values(out, 0, 0)[0], rounded)

    def test_removed_sets(self):
        base = light(BASE)
        without = light({0: (0.1, 1), 100: (0.3, 3)})
        out, report = self.merge(base, ("A", without), ("B", light(BASE, fog=1)))
        self.assertEqual((list(values(out, 0, 0)), report.lines), ([0, 100], []))
        edit = light({**BASE, 10: (0.9, 2)})
        out, report = self.merge(base, ("A", without), ("B", edit))
        self.assertEqual([values(out, 0, i)[10] for i in range(3)], [f(0.9), b"\1", color(2, 0, 0, 1)])
        self.assertEqual(report.lines, ["CONFLICT m.gparam.dcx LightSet set 10: A removes it, B changes it -> B wins"])
        out, report = self.merge(base, ("B", edit), ("A", without))
        self.assertEqual((list(values(out, 0, 2)), report.conflicts), ([0, 100], 1))

    def test_new_set_of_two_mods_is_one_piece(self):
        a, b = light({**BASE, 200: (0.7, 7)}), light({**BASE, 200: (0.8, 7)})
        out, report = self.merge(light(BASE), ("A", a), ("B", b))
        self.assertEqual(values(out, 0, 0)[200], f(0.8))
        self.assertEqual(report.lines, ["CONFLICT m.gparam.dcx LightSet new set 200: A adds it, B adds it with other "
                                        "values (1 value) -> B wins"])
        self.assertEqual(self.merge(light(BASE), ("A", a), ("B", light({**BASE, 200: (0.7, 7)}, fog=1)))[1].lines, [])

    def test_corrected_type(self):
        a = light(BASE, kind=9)
        out, report = self.merge(light(BASE), ("A", a), ("B", light(BASE, value=f(6))))
        param = read_gparam(out)["groups"][1]["params"][1]
        self.assertEqual((param["type"], param["values"], report.lines), (9, {(0, 0): f(6)}, []))
        with self.assertRaises(MergeError):  # A also changes the value: B's may be in another unit
            self.merge(light(BASE), ("A", light(BASE, kind=9, value=f(5))), ("B", light(BASE, value=f(6))))

    def test_file_the_game_does_not_have(self):
        out, report = self.merge(None, ("A", light({0: (0.1, 1), 5: (0.5, 5)})), ("B", light(BASE)))
        self.assertEqual((list(values(out, 0, 0)), report.lines), ([0, 5, 10, 100], []))

    def test_refused(self):
        data = light(BASE)
        head = struct.unpack_from("<18i", data, 8)
        for at, value in ((8, b"\5"), (head[7] + 8, b"\x0d")):  # another version, a type the game does not use
            broken = data[:at] + value + data[at + 1:]
            with self.assertRaises(MergeError):
                read_gparam(broken)
        other = synth.gparam({"LightSet": {"Sharpness": (9, {0: f(1)})}})
        with self.assertRaises(MergeError):
            merge_payload(Report("m"), "", "m.gparam", data, [("A", other), ("B", light(BASE, fog=1))], Context({}), {})
        with self.assertRaises(MergeError):
            merge_payload(Report("m"), "", "m.gparam", data, [("A", data[:200]), ("B", light(BASE, fog=1))],
                          Context({}), {})

    def test_in_a_binder(self):
        def binder(data):
            return synth.bnd([(0, "N:\\param\\m.gparam", data)])
        report, counts = Report("m.gparambnd.dcx"), {}
        out = merge_payload(report, "", "m.gparambnd", binder(light(BASE)),
                            [("A", binder(light(BASE, fog=1))), ("B", binder(light({**BASE, 0: (4, 1)})))],
                            Context({}), counts)
        self.assertEqual((report.lines, counts["light values"], counts["merged inner files"]), ([], 2, 1))
        self.assertIn(light({**BASE, 0: (4, 1)}, fog=1), out)


if __name__ == "__main__":
    unittest.main()
