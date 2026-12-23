"""Icon sheets (merge_icons.py) on synthetic sheets: an icon is 20 x 20 blocks."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth  # noqa: E402
from common import Report  # noqa: E402
from merge_icons import _decoder, tiled  # noqa: E402
from merge_tpf import merge_tpf, tpf_read  # noqa: E402

SHEET = "MENU_Icon_01001"
OLD, RED, BLUE = synth.bc7(50, 50, 50, 127), synth.bc7(120, 0, 0, 127), synth.bc7(0, 0, 120, 127)


def area(x0, y0, x1, y1, block):
    return {(x, y): block for y in range(y0, y1) for x in range(x0, x1)}


def encoded_anew(blocks, step=0):
    """The whole sheet with other bytes for the same picture (or one `step` brighter), as an editor saves it."""
    out = {}
    for y in range(128):
        for x in range(256):
            old = blocks.get((x, y))
            out[x, y] = synth.bc7(0, 0, 0, 0, 5) if old is None else synth.bc7(50 + step, 50, 50, 127, 5) \
                if old == OLD else old
    return out


class Icons(unittest.TestCase):
    def merge(self, base, *mods, name=SHEET):
        report = Report("menu\\common.tpf.dcx")
        out, _ = merge_tpf("", synth.icon_sheet(name, base),
                           [(mod, synth.icon_sheet(name, blocks)) for mod, blocks in mods], report)
        data = tpf_read(out)["entries"][0][2]
        return lambda x, y: data[tiled(x, y, 256) * 16:][:16], report

    def test_decoder_and_difference(self):
        self.assertEqual(_decoder()(RED)[:4], _decoder()(synth.bc7(120, 0, 0, 127, 77))[:4])
        self.assertNotEqual(RED, synth.bc7(120, 0, 0, 127, 77))

    def test_reencoded_sheet_leaves_the_other_mods_icon(self):
        base = area(0, 0, 40, 20, OLD)
        new = {**base, **area(22, 2, 38, 18, RED)}  # A redraws icon 1001 and leaves its corners
        for step in (0, 3):
            again = encoded_anew(base, step)
            for order in ([("A", new), ("B", again)], [("B", again), ("A", new)]):
                at, report = self.merge(base, *order)
                self.assertEqual(at(25, 5), RED)
                self.assertEqual(at(20, 0), OLD)            # the whole icon is A's, its untouched blocks too
                self.assertEqual(at(5, 5), again[5, 5])     # what A leaves alone keeps B's bytes
                self.assertEqual(at(100, 90), again[100, 90])
                self.assertEqual(report.conflicts, 0)
                self.assertEqual(len(report.lines), 1 if step else 0, report.lines)
        self.assertIn("icon 1001 stays A's; B changes it no more than re-encoding does (at most 6 of 255", report.lines[0])

    def test_two_drawings_of_one_icon_never_mix(self):
        a, b = area(2, 2, 10, 18, RED), area(8, 8, 18, 16, BLUE)
        at, report = self.merge({}, ("A", a), ("B", b))
        self.assertEqual((at(9, 9), at(3, 3)), (BLUE, synth.bc7(0, 0, 0, 0)))
        self.assertEqual(report.lines, ["CONFLICT menu\\common.tpf.dcx texture MENU_Icon_01001 icon 1000: A redraws, "
                                        "B redraws -> B wins"])
        at, _ = self.merge({}, ("B", b), ("A", a))
        self.assertEqual((at(9, 9), at(15, 12)), (RED, synth.bc7(0, 0, 0, 0)))

    def test_same_drawing_encoded_twice_is_no_conflict(self):
        other = synth.bc7(120, 0, 0, 127, 9)
        at, report = self.merge({}, ("A", area(2, 2, 18, 18, RED)), ("B", area(2, 2, 18, 18, other)))
        self.assertEqual((at(9, 9), report.lines), (other, []))

    def test_icon_that_runs_over_its_border(self):
        a = area(22, 2, 38, 18, RED)
        b = area(2, 2, 22, 18, BLUE)  # icon 1000, two blocks too wide
        at, report = self.merge({}, ("A", a), ("B", b))
        self.assertEqual((at(20, 5), at(21, 5), at(22, 5), at(19, 5)), (synth.bc7(0, 0, 0, 0),) * 2 + (RED, BLUE))
        self.assertEqual(report.conflicts, 0)
        self.assertIn("icon 1001 (32 blocks) stays A's; what B has there is left out", report.lines[0])

    def test_faint_edit_stays_alone_and_is_named_when_it_loses(self):
        faint = area(0, 0, 20, 20, synth.bc7(53, 50, 50, 127))
        base = area(0, 0, 40, 20, OLD)
        at, _ = self.merge(base, ("A", {**base, **area(20, 0, 40, 20, RED)}), ("B", {**base, **faint}))
        self.assertEqual((at(5, 5), at(25, 5)), (synth.bc7(53, 50, 50, 127), RED))
        at, report = self.merge(base, ("A", {**base, **area(0, 0, 20, 20, RED)}), ("B", {**base, **faint}))
        self.assertEqual(at(5, 5), RED)
        self.assertEqual(len(report.lines), 1)

    def test_two_faint_edits_merge_per_block(self):
        base = area(0, 0, 20, 20, OLD)
        one, two = synth.bc7(53, 50, 50, 127), synth.bc7(50, 53, 50, 127)
        at, report = self.merge(base, ("A", {**base, **area(0, 0, 10, 20, one)}),
                                ("B", {**base, **area(5, 0, 20, 20, two)}))
        self.assertEqual((at(2, 2), at(7, 2), at(15, 2)), (one, two, two))
        self.assertIn("overlapping BC blocks = 100", report.lines[0])

    def test_other_textures_merge_per_block(self):
        at, report = self.merge({}, ("A", area(2, 2, 10, 18, RED)), ("B", area(8, 8, 18, 16, BLUE)),
                                name="MENU_Common_00001")
        self.assertEqual((at(9, 9), at(3, 3)), (BLUE, RED))
        self.assertIn("overlapping BC blocks = 16", report.lines[0])


if __name__ == "__main__":
    unittest.main()
