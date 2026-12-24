"""Synthetic movesets. No external tools, mods or game files needed."""
import os
import struct
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth
from common import MergeError, Report
from havok import Packfile
from merge_any import Context, merge_inner
from merge_hks import line_hash, merge_lines, norm
from merge_hkx import Node, _new_children, merge_hkx
from merge_tae import merge_tae, read_anims, arg_sizes
from merge_tpf import merge_tpf


def pack(data, local, links, virtual):
    """Minimal two-section packfile, using independent fixup construction."""
    header = bytearray(192)
    header[:8] = bytes.fromhex("57e0e05710c0c010")
    struct.pack_into("<iBBxxi", header, 12, 11, 8, 1, 2)
    header[40:54] = b"hk_2014.1.0-r1"
    classes = bytearray()
    for name in dict.fromkeys(name for _, name in virtual):
        classes.extend(name.encode() + b"\0")
    classes.extend(bytes(-len(classes) % 16))
    struct.pack_into("<20s7i", header, 64, b"__classnames__", len(header), *([len(classes)] * 6))
    blob = bytearray(data)
    offsets = [len(blob)]
    for rows in (local, [(s, 1, t) for s, t in links],
                 [(o, 0, classes.index(name.encode())) for o, name in virtual]):
        for row in rows:
            blob.extend(struct.pack("<%di" % len(row), *row))
        blob.extend(b"\xff" * (-len(blob) % 16))
        offsets.append(len(blob))
    struct.pack_into("<20s7i", header, 128, b"__data__", len(header) + len(classes),
                     *offsets, offsets[-1], offsets[-1])
    return bytes(header + classes + blob)


def graph(*clips, value=0, room=128):
    data = bytearray(room)
    local, links, virtual = [(16, 64)], [], [(0, "hkbBehaviorGraph")]
    struct.pack_into("<II", data, 24, 1 + len(clips), 0x80000000 | max(7, 1 + len(clips)))
    data[48] = value
    for name in ("default", *clips):
        obj = len(data)
        virtual.extend([(obj, "hkbClipGenerator"), (obj + 96, "hkbClipTriggerArray")])
        links.extend([(64 + (len(virtual) - 3) * 4, obj), (obj + 16, obj + 96)])
        local.append((obj + 56, obj + 64))
        data.extend(bytes(128))
        data[obj + 64:obj + 64 + len(name)] = name.encode()
    return pack(data, local, links, virtual)


def project(*extra, value=0):
    names = ("a001_000001", *extra)
    data = bytearray(128)
    data[48] = value
    struct.pack_into("<II", data, 24, len(names), len(names))
    local = [(16, 64)]
    for i, name in enumerate(names):
        local.append((64 + 8 * i, len(data)))
        data.extend(("dir/" + name + ".hkx\0").encode())
    return pack(data, local, [], [(0, "hkbProjectStringData")])


class Movesets(unittest.TestCase):
    def setUp(self):
        self.report = Report("test")

    def test_graph_children_and_shared_additions(self):
        merged = merge_inner(self.report, "graph", "graph.hkx", graph(),
                             [("A", graph("one", "both")), ("B", graph("both", "two"))], Context({}), {})
        model = Packfile(merged)
        _, target, size, _ = next(model.pointer_arrays(0))
        clips = [model.global_[target + i * 8][1] for i in range(size)]
        self.assertEqual([model.name(o) for o in clips], ["default", "one", "both", "two"])
        self.assertEqual(len(model.objects), 9)
        for obj in clips:
            self.assertEqual(model.cls[model.global_[obj + 16][1]], "hkbClipTriggerArray")
        self.assertEqual(self.report.conflicts, 0)
        again, _ = merge_hkx("", graph(), [("AB", merged), ("A", graph("one"))], self.report)
        self.assertEqual(again, merged)

    def test_object_conflict_and_clip_limit(self):
        versions = [("A", graph("one", value=1)), ("B", graph("two", value=2))]
        merged, _ = merge_hkx("", graph(), versions, self.report)
        self.assertEqual(Packfile(merged).data.data[48], 2)
        self.assertEqual(self.report.conflicts, 1)
        with patch("merge_hkx.CLIP_LIMIT", 3), self.assertRaisesRegex(MergeError, "3 clips"):
            merge_hkx("", graph(), [("A", graph("one")), ("B", graph("two"))], self.report)

    def test_several_new_clips_of_one_name(self):
        def names(data):
            model = Packfile(data)
            _, target, size, _ = next(model.pointer_arrays(0))
            return [model.name(model.global_[target + i * 8][1]) for i in range(size)]
        for mods, wanted in (([("A", graph("x", "x", "one")), ("B", graph("two"))], ["default", "x", "x", "one", "two"]),
                             ([("A", graph("x")), ("B", graph("x", "x"))], ["default", "x", "x"]),
                             ([("A", graph("default", "x")), ("B", graph("x", "x", "x"))], ["default", "default", "x", "x", "x"])):
            merged, _ = merge_hkx("", graph(), mods, self.report)
            self.assertEqual(names(merged), wanted)
            again, _ = merge_hkx("", graph(), [("AB", merged), mods[0]], self.report)
            self.assertEqual(again, merged)
        self.assertEqual(self.report.conflicts, 0)

    def test_a_child_list_that_made_its_object_longer(self):
        many = ["n%d" % i for i in range(9)]  # ten children need 80 bytes from 64 on: past the game's 128
        merged, _ = merge_hkx("", graph(), [("A", graph(*many, room=144)), ("B", graph("two"))], self.report)
        model = Packfile(merged)
        _, target, size, _ = next(model.pointer_arrays(0))
        self.assertEqual([model.name(model.global_[target + i * 8][1]) for i in range(size)], ["default", *many, "two"])
        self.assertEqual(self.report.conflicts, 0)

    def test_a_new_clip_between_the_games(self):
        def node(*children, cls="CustomManualSelectorGenerator"):
            return Node(cls, b"", {}, {}, {8: children})
        def new(*children, **kind):
            return _new_children(node("a112_1", "a158_1", **kind), node(*children, **kind), str)
        self.assertEqual(new("a112_1", "a157_1", "a158_1", "a159_1"), {8: ("a157_1", "a159_1")})
        self.assertIsNone(new("a157_1", "a112_1", "a158_1"))             # the first one is what the game falls back to
        self.assertIsNone(new("a112_1", "a157_1"))                       # one of the game's is gone
        self.assertIsNone(new("a112_1", "a157_1", "a158_1", cls="hkbManualSelectorGenerator"))  # chosen by its place
        same = _new_children(node("a112_041000_0", "a158_041000_0"), node("a112_041000_0", "a158_041000_1", "a158_041000_0"), str)
        self.assertIsNone(same)                                          # it would come before the game's of that name

    def test_more_clips_than_the_game_has_room_for(self):
        mods = [("A", graph("one")), ("B", graph("two"))]
        merge_hkx("", graph(), mods, self.report)
        self.assertNotIn("NEEDS NIGHTWATCH", "".join(self.report.lines))
        with patch("merge_hkx.GAME_ROOM", 2):
            merge_hkx("", graph(), mods, self.report)
        self.assertIn("NEEDS NIGHTWATCH: 3 clips", self.report.lines[-1])

    def test_project_list(self):
        a, b = "a001_000002", "a002_000001"
        output, count = merge_hkx("", project(), [("A", project(a)), ("B", project(a, b))], self.report)
        self.assertEqual(count, 2)
        self.assertEqual(Packfile(output).animation_names()[-2], ["a001_000001", a, b])

    def test_project_list_with_another_edit_is_not_merged(self):
        """The list is rebuilt on the game's file: a mod's other edit in it must not vanish without a word."""
        plain, edited = ("A", project("a001_000002")), ("B", project("a002_000001", value=1))
        for mods in ([plain, edited], [edited, plain], [("A", project(value=1)), plain]):
            with self.assertRaisesRegex(MergeError, "changes more than the animation list"):
                merge_hkx("", project(), mods, self.report)
        # Our own output (the longer list and its strings behind the game's data) merges again.
        once, _ = merge_hkx("", project(), [plain, ("C", project("a003_000001"))], self.report)
        again, count = merge_hkx("", project(), [("AC", once), ("D", project("a004_000001"))], self.report)
        self.assertEqual(count, 3)
        self.assertEqual(Packfile(again).animation_names()[-2],
                         ["a001_000001", "a001_000002", "a003_000001", "a004_000001"])

    def test_blocks(self):
        def sheet(s):
            return synth.tpf([("sheet", b"".join(bytes([c]) * 16 for c in s))])
        output, _ = merge_tpf("", sheet(b"0000"), [("A", sheet(b"1100")), ("B", sheet(b"0220")),
                                                  ("C", sheet(b"0023"))], self.report)
        self.assertEqual(output, sheet(b"1223"))
        self.assertEqual(self.report.conflicts, 1)
        self.assertIn("B wins", self.report.lines[0])

    def test_incompatible_sheet(self):
        def sheet(s):
            return synth.tpf([("sheet", s * 16)])
        output, _ = merge_tpf("", sheet(b"00"), [("A", sheet(b"10")), ("B", sheet(b"022"))], self.report)
        self.assertEqual(output, sheet(b"022"))
        self.assertEqual(self.report.conflicts, 1)

    def test_new_animation_table(self):
        a = synth.tae({10: [(1, 0., 1., bytes(4))]})
        b = synth.tae({20: [(1, 0., 1., bytes(4))]})
        output, _ = merge_tae("", None, [("A", a), ("B", b)], self.report)
        self.assertEqual(set(read_anims(output, arg_sizes(a, [b]))), {10, 20})

    def test_weapon_conditions(self):
        x = "env(GetWeaponMotionCategory, Right) == "
        base = "if " + x + "1 or " + x + "2 then end\n"
        a = base.replace(x + "1", "(" + x + "1 or " + x + "3)")
        b = base.replace(x + "2", "(" + x + "2 or " + x + "4)")
        hashes = [line_hash(norm(base, None))]
        result = merge_lines("", "", hashes, [("A", "", a), ("B", "", b)], None, self.report)
        self.assertEqual(result, a.replace(x + "2", "(" + x + "2 or " + x + "4)"))
        self.assertEqual(self.report.conflicts, 0)
        other = b.replace("or", "and")
        self.assertEqual(merge_lines("", "", hashes, [("A", "", a), ("B", "", other)], None, self.report), other)
        self.assertEqual(self.report.conflicts, 1)
