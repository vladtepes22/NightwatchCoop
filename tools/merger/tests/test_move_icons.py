"""Two mods' new icons in one slot (move_icons.py). Synthetic files only."""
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
from common import containers  # noqa: E402
import merger  # noqa: E402
from merge_any import unpack  # noqa: E402
from merge_icons import tiled  # noqa: E402
from merge_tpf import tpf_read  # noqa: E402

SHEET, TYPE = "MENU_Icon_01001", "EQUIP_PARAM_WEAPON_ST"
OLD, RED, BLUE, GREEN = (synth.bc7(*c, 127) for c in ((50, 50, 50), (120, 0, 0), (0, 0, 120), (0, 120, 0)))
SHEETS, PARAMS = "menu/common.tpf.dcx", "param/gameparam/gameparam.parambnd.dcx"
LARGE = "menu/menu_knowledge_%05d.tpf.dcx"


def weapons(rows):
    """rows = {row id: icon id}"""
    return synth.bnd([(0, "N:\\x\\EquipParamWeapon.param", synth.param(TYPE, 8, [
        (i, struct.pack("<iHH", i * 10, icon, 0), "") for i, icon in sorted(rows.items())]))])


def sheet(icons):
    """icons = {icon id: block}"""
    blocks = {}
    for icon, block in icons.items():
        line, column = divmod(icon - 1000, 12)
        blocks.update({(column * 20 + x, line * 20 + y): block for y in range(3, 17) for x in range(3, 17)})
    return synth.icon_sheet(SHEET, blocks)


def large(icon, letter):
    entry = bytearray(0x24)
    struct.pack_into("<4B2H", entry, 8, 0x66, 0, 1, 0, 400, 400)
    from merge_tpf import tpf_write
    return tpf_write({"header": b"TPF\0" + bytes(8) + b"\x04\x03\x01\x00", "wide": True,
                      "entries": [["MENU_Knowledge_%05d" % icon, bytes(entry), letter * 32]]})


GAME_ROWS, GAME_ICONS = {100: 1001, 200: 1002}, {1001: OLD, 1002: OLD}


def mod(rows=None, icons=None, pictures=None):
    """The game's files with more rows and icons; `pictures`: {icon id: letter} of the large ones."""
    out = {SHEETS: sheet({**GAME_ICONS, **(icons or {})})}
    if rows is not None:
        out[PARAMS] = weapons({**GAME_ROWS, **rows})
    out.update({LARGE % i: large(i, letter) for i, letter in (pictures or {}).items()})
    return out


class MoveIcons(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merger-test-")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def merge(self, *mods, game_icons=None, **game):
        """A whole merge. Returns {row id: (icon id, its block, the large picture's letter or None)}, the log lines, and
        the files of the result."""
        root = tempfile.mkdtemp(dir=self.dir)
        base = {SHEETS: sheet(game_icons or GAME_ICONS), PARAMS: weapons(GAME_ROWS),
                "paramdef/paramdef.paramdefbnd.dcx": synth.bnd([(0, "N:\\x\\W.paramdef", synth.paramdef(
                    TYPE, [("s32", "price", 4), ("u16", "iconId", 2), ("u16", "pad", 2)]))]), **game}
        for name, files in (("CUSA03173", base),) + mods:
            for rel, data in files.items():
                synth.write(os.path.join(root, name, "dvdroot_ps4", rel), synth.dcx(data))
        out, stdout, stderr = os.path.join(root, "Merged"), io.StringIO(), io.StringIO()
        args = ["merge", "--game", os.path.join(root, "CUSA03173"), "--out", out, "--log", out + ".log"]
        for name, _ in mods:
            args += ["--mod", os.path.join(root, name)]
        with redirect_stdout(stdout), redirect_stderr(stderr):
            code = merger.main(args)
        self.assertEqual(code, 0, stderr.getvalue())
        self.assertEqual([e for e in os.listdir(out) if e.startswith(".")], [])
        files = {k: unpack(merger.read(path))[0] for k, (_, path) in merger.game_files(out).items()}
        picture = tpf_read(files[SHEETS])["entries"][0][2]
        rows = {}
        for i, body, _ in containers.Param(containers.bnd4_read(files[PARAMS])["entries"][0][3]).rows:
            icon = struct.unpack_from("<H", body, 4)[0]
            line, column = divmod(icon - 1000, 12)
            at = tiled(column * 20 + 10, line * 20 + 10, 256) * 16
            own = {e[0]: e[2] for e in tpf_read(files[LARGE % icon])["entries"]} if LARGE % icon in files else {}
            rows[i] = icon, picture[at:at + 16], own["MENU_Knowledge_%05d" % icon][:1].decode() if own else None
        return rows, stdout.getvalue().splitlines(), files

    def test_both_mods_keep_their_icons(self):
        a = ("A", mod({300: 1010, 301: 1010}, {1010: RED}, {1010: b"a"}))
        b = ("B", mod({400: 1010}, {1010: BLUE}, {1010: b"b"}))
        for order in ((a, b), (b, a)):
            rows, lines, _ = self.merge(*order)
            self.assertEqual([rows[i][1:] for i in (100, 300, 301, 400)],
                             [(OLD, None), (RED, "a"), (RED, "a"), (BLUE, "b")])
            stays, goes = (400, 300) if order[-1] is b else (300, 400)
            self.assertEqual((rows[stays][0], rows[goes][0]), (1010, 1003))
            self.assertFalse([x for x in lines if x.startswith("CONFLICT")], lines)
            self.assertIn("goes to the free slot 1003", "\n".join(lines))

    def test_left_over_drawing_gives_way(self):
        a, b = ("A", mod({300: 1010}, {1010: RED}, {1010: b"a"})), ("B", mod({400: 1002}, {1010: BLUE}, {1010: b"b"}))
        for order in ((a, b), (b, a)):
            rows, lines, _ = self.merge(*order)
            self.assertEqual(rows[300], (1010, RED, "a"))
            self.assertFalse([x for x in lines if x.startswith("CONFLICT")], lines)

    def test_one_item_two_drawings_stays_a_conflict(self):
        """The same new item in both mods, an item of the game, and a mod that only repaints: the later mod wins."""
        for a, b, row in ((mod({300: 1010}, {1010: RED}), mod({300: 1010}, {1010: BLUE}), 300),
                          (mod({300: 1010}, {1002: RED}), mod({400: 1011}, {1002: BLUE}), 200),
                          (mod({300: 1010}, {1010: RED}), mod(None, {1010: BLUE}), 300)):
            rows, lines, _ = self.merge(("A", a), ("B", b))
            self.assertEqual(rows[row][:2], (GAME_ROWS.get(row, 1010), BLUE))
            self.assertEqual(1, sum(x.startswith("CONFLICT") for x in lines), lines)

    def test_a_mod_built_on_another_moves_with_it(self):
        rows, lines, _ = self.merge(("A", mod({300: 1010}, {1010: RED}, {1010: b"a"})),
                                    ("A more", mod({300: 1010, 310: 1010}, {1010: GREEN})),
                                    ("B", mod({400: 1010}, {1010: BLUE}, {1010: b"b"})))
        self.assertEqual([rows[i] for i in (300, 310, 400)], [(1003, GREEN, "a"), (1003, GREEN, "a"), (1010, BLUE, "b")])

    def test_three_mods(self):
        rows, _, _ = self.merge(*((n, mod({i: 1010}, {1010: c}, {1010: n.lower().encode()}))
                                  for n, i, c in (("A", 300, RED), ("B", 400, GREEN), ("C", 500, BLUE))))
        self.assertEqual([rows[i][1:] for i in (300, 400, 500)], [(RED, "a"), (GREEN, "b"), (BLUE, "c")])
        self.assertEqual(rows[500][0], 1010)

    def test_slots(self):
        """Slots the game draws, an item uses or that have a large picture are not free; one with a left-over drawing is
        the last choice; with none left the later mod wins."""
        full = {i: OLD for i in range(1001, 1072) if i not in (1010, 1020, 1021, 1022)}
        a = {**full, 1010: RED, 1020: GREEN}
        left = mod({300: 1010, 301: 1021}, a, {1020: b"x"})
        b = mod({400: 1010}, {**full, 1010: BLUE})
        rows, _, files = self.merge(("A", left), ("B", b), game_icons=full, **{LARGE % 1022: large(1022, b"g")})
        self.assertEqual((rows[300][:2], rows[400][:2]), ((1020, RED), (1010, BLUE)))
        self.assertNotIn(LARGE % 1020, files)
        rows, lines, _ = self.merge(("A", mod({300: 1010, 301: 1021, 302: 1020}, a)), ("B", b), game_icons=full,
                                    **{LARGE % 1022: large(1022, b"g")})
        self.assertEqual((rows[300][:2], rows[400][:2]), ((1010, BLUE), (1010, BLUE)))
        self.assertTrue(any("no free slot" in x for x in lines) and any(x.startswith("CONFLICT") for x in lines), lines)

    def test_unreadable_files_leave_the_icons_alone(self):
        a = mod({300: 1010}, {1010: RED}, {1010: b"a"})
        a[LARGE % 1010] = large(1011, b"a")  # names another picture
        rows, lines, _ = self.merge(("A", a), ("B", mod({400: 1010}, {1010: BLUE}, {1010: b"b"})))
        self.assertEqual((rows[300], rows[400]), ((1010, BLUE, "b"), (1010, BLUE, "b")))
        self.assertTrue(any(x.startswith("INFO icons two mods put in one slot stay there") for x in lines), lines)


if __name__ == "__main__":
    unittest.main()
