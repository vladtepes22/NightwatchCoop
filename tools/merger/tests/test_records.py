"""Independent edits, collisions and structural fallbacks on small fixtures."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
from common import MergeError, Report, containers
from merge_any import merge_payload
from merge_emevd import read_events, write_events
from merge_msb import merge_msb
from merge_param import Paramdefs, merge_param
from merge_tae import merge_tae, arg_sizes, read_anims


def script(lines, calls=(), bindings=b""):
    meta = (b"EVD\0\0\xff\0\0\xcc\0\0\0", b"", bytes(8), bytes(8))
    trigger = tuple((2000, 0, struct.pack("<ii", 0, i), 0xffffffff) for i in calls)
    events = {0: (0, trigger, b""), 1: (1, tuple((1, 2, struct.pack("<i", i), 0xffffffff)
                                               for i in lines), bindings)}
    return write_events(meta, events)


def points(x=0, y=0, z=0):
    out = bytearray(224)
    out[:4] = b"MSB "
    struct.pack_into("<ii4q", out, 16, 1, 3, 56, 96, 160, 0)
    out[56:84] = "POINT_PARAM_ST".encode("utf-16-le")
    for pos in (96, 160):
        struct.pack_into("<q", out, pos, 48)
        out[pos + 48] = 65  # repeated names
    struct.pack_into("<ii", out, 116, x, y)
    struct.pack_into("<i", out, 180, z)
    return bytes(out)


class RecordTests(unittest.TestCase):
    def setUp(self):
        self.report = Report("fixture")

    def test_instructions_and_initializers(self):
        base = script([1, 2], [1])
        a, b = script([3, 2], [1, 2]), script([1, 4], [3, 1])
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            out = merge_payload(self.report, "", "test.emevd", base, mods, None, {})
            self.assertEqual(out, script([3, 4], [3, 1, 2]))
        self.assertEqual(self.report.conflicts, 0)

    def test_moved_instructions_are_not_mixed(self):
        """A takes the first instruction out and adds one at the end: as many lines, each one slot up. B's edit of the
        second must not land among A's moved lines: the event is the later mod's as a whole."""
        def event(*lines):
            meta = (b"EVD\0\0\xff\0\0\xcc\0\0\0", b"", bytes(8), bytes(8))
            return write_events(meta, {7: (0, tuple((1, op, struct.pack("<i", v), 0xffffffff) for op, v in lines), b"")})
        base = event((1, 10), (2, 20), (3, 30))
        a, b = event((2, 20), (3, 30), (4, 40)), event((1, 10), (2, 25), (3, 30))
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            report = Report("fixture")
            self.assertEqual(merge_payload(report, "", "test.emevd", base, mods, None, {}), mods[-1][1])
            self.assertEqual(report.conflicts, 1)
        # Two values for one instruction that stayed in its place are still settled line by line.
        c, d = event((1, 11), (2, 21), (3, 30)), event((1, 10), (2, 22), (3, 33))
        report = Report("fixture")
        self.assertEqual(merge_payload(report, "", "test.emevd", base, [("C", c), ("D", d)], None, {}),
                         event((1, 11), (2, 22), (3, 33)))
        self.assertEqual(report.conflicts, 1)

    def test_first_parameter_and_invalid_target(self):
        good = struct.pack("<QQQII", 0, 0, 0, 4, 0)
        data = script([2], bindings=good)
        self.assertEqual(write_events(*read_events(data)), data)
        with self.assertRaises(MergeError):
            read_events(script([], bindings=good))

    def test_map_positions(self):
        a, b = points(x=1), points(y=2, z=3)
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            out = merge_payload(self.report, "", "x.msb", points(), mods, None, {})
            self.assertEqual(out, points(1, 2, 3))
        self.assertEqual(self.report.conflicts, 0)
        with self.assertRaises(MergeError):
            merge_msb(points(), [("A", a), ("B", b + bytes(8))], self.report)

    def test_gem_mask_and_plain_integer(self):
        kind = "WEAPON_GEN_PARAM_ST"
        fields = [("u8", "equipableGemSegmentMask", 1), ("u8", "level", 1)]
        defs = Paramdefs(synth.bnd([(0, "test.paramdef", synth.paramdef(kind, fields))]))
        def table(value):
            return synth.param(kind, 2, [(10, bytes([value, value]), "")])
        out, _ = merge_param("test", table(1), [("A", table(0)), ("B", table(3))], self.report, defs)
        self.assertEqual(containers.Param(out).rows[0][1], bytes([2, 3]))
        self.assertEqual(self.report.conflicts, 1)

    def test_event_timing_and_arguments(self):
        def table(t, arg):
            return synth.tae({10: [(10, 0., t, bytes(4)), (20, 1., 2., struct.pack("<i", arg))]})
        base, a, b = table(1., 10), table(0.5, 10), table(1., 20)
        sizes = arg_sizes(base, [a, b])
        for mods in ([("A", a), ("B", b)], [("B", b), ("A", a)]):
            result, _ = merge_tae("test", base, mods, self.report)
            self.assertEqual(read_anims(result, sizes)[10].signature[:3],
                             read_anims(table(0.5, 20), sizes)[10].signature[:3])
        self.assertEqual(self.report.conflicts, 0)
