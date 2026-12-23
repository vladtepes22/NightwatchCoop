"""Models and textures, clips and events that belong together. Synthetic files only."""
import os
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import synth  # noqa: E402
from common import containers  # noqa: E402
import merger  # noqa: E402
from merge_any import Context, unpack  # noqa: E402
from merge_tae import arg_sizes, read_anims  # noqa: E402
from merge_tpf import tpf_read  # noqa: E402
from test_movesets import pack  # noqa: E402

DIFFUSE, GLOW = "g_DiffuseTexture", "g_EmissiveTexture"
UVS = [(u, v) for u in range(0, 2000, 200) for v in range(0, 2000, 200)]
MOVED = [(u + 90, v) for u, v in UVS]


def body(uvs=UVS, shader="C.mtd"):
    return shader, [(DIFFUSE, "body_a"), (DIFFUSE, "body_n")], 1.0, uvs


def fur(uvs=UVS):
    return "C.mtd", [(DIFFUSE, "fur_a")], 1.0, uvs


def eyes(glow=1.0):
    return "C_em.mtd", [(DIFFUSE, "eyes_a"), (GLOW, "eyes_em")], glow, UVS


GAME = [body(), fur(), eyes()]
NAMES = ("body_a", "body_n", "fur_a", "eyes_a", "eyes_em")


def clip(seconds, pose=0):
    return pack(bytes(0x10) + struct.pack("<f3i", seconds, 0, pose, 0), [], [], [(0, "hkaSplineCompressedAnimation")])


class Folder(unittest.TestCase):
    """A game and mods on disk, merged file by file as the merger does."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="merger-test-")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def merge(self, key, game, *mods):
        """`game` {file: bytes}, `mods` (name, {file: bytes}); returns (the merged file or None, log lines)."""
        root = tempfile.mkdtemp(dir=self.dir)
        for name, files in (("CUSA03173", game),) + mods:
            for rel, data in files.items():
                synth.write(os.path.join(root, name, "dvdroot_ps4", rel), synth.dcx(data))
        listed = [(name, merger.game_files(os.path.join(root, name))) for name, _ in mods]
        report = merger.merge_one(key, merger.Game(os.path.join(root, "CUSA03173")), listed, Context(None),
                                  os.path.join(root, "out"))
        with open(os.path.join(root, "out", "dvdroot_ps4", key), "rb") as f:
            return unpack(f.read())[0], report.lines


def character(materials=GAME, dummies=(1,), textures=None, extra=(), **more):
    """A chrbnd; `textures`: {name: letter} over the game's (small, 16 bytes; a mod's are 32 bytes)."""
    painted = [(n, (textures or {}).get(n, b"")) for n in list(NAMES) + sorted(set(textures or {}) - set(NAMES))]
    files = [(0, "N:\\c\\c1.tpf", synth.tpf([(n, c * 32 if c else b"." * 16) for n, c in painted])),
             (1, "N:\\c\\c1.flver", synth.flver(materials, dummies, **more))]
    return synth.bnd(files + [(2 + i, "N:\\c\\" + n, d) for i, (n, d) in enumerate(extra)])


def content(binder):
    """({texture: its letter}, the model's bytes)"""
    files = {e[2][5:]: e[3] for e in containers.bnd4_read(binder)["entries"]}
    return {e[0]: e[2][:1].decode() for e in tpf_read(files["c1.tpf"])["entries"]}, files["c1.flver"]


ALL_A, ALL_B = {n: b"a" for n in NAMES}, {n: b"b" for n in NAMES}
KEY = "chr/c1.chrbnd.dcx"


class ModelTests(Folder):
    def both(self, a, b, game=None, key=KEY):
        """The merge with A before B, and with B before A."""
        game = {key: game or character()}
        first = self.merge(key, game, ("A", {key: a}), ("B", {key: b}))
        second = self.merge(key, game, ("B", {key: b}), ("A", {key: a}))
        return first, second

    def test_a_texture_file_the_game_does_not_have(self):
        """Nothing in it fits the other mod's model: the file goes, the rest merges."""
        model = character(materials=[body(shader="NEW.mtd"), fur(), eyes()])
        extra = character(extra=[("extra.tpf", synth.tpf([("body_a", b"a" * 32)]))])
        merged, lines = self.merge(KEY, {KEY: character()}, ("A", {KEY: extra}), ("B", {KEY: model}))
        self.assertEqual(content(merged), content(model))
        self.assertNotIn("extra.tpf", " ".join(e[2] for e in containers.bnd4_read(merged)["entries"]))
        self.assertEqual(1, sum(x.startswith("CONFLICT") for x in lines), lines)

    def test_a_loose_texture_file_the_game_does_not_have(self):
        model = character(materials=[body(shader="NEW.mtd"), fur(), eyes()])
        loose = "chr/c1_2.tpf.dcx"
        root = os.path.join(self.dir, "loose")
        for name, rel, data in (("CUSA03173", KEY, character()), ("A", loose, synth.tpf([("body_a", b"a" * 32)])),
                                ("B", KEY, model)):
            synth.write(os.path.join(root, name, "dvdroot_ps4", rel), synth.dcx(data))
        mods = [(n, merger.game_files(os.path.join(root, n))) for n in ("A", "B")]
        report = merger.merge_one(loose, merger.Game(os.path.join(root, "CUSA03173")), mods, Context(None),
                                  os.path.join(root, "out"))
        self.assertFalse(report.written)
        self.assertFalse(os.path.exists(os.path.join(root, "out")))
        self.assertTrue(report.lines[-1].startswith("LEFT OUT "), report.lines)

    def test_harmless_model_changes_merge_as_before(self):
        paint = character(textures=ALL_B)
        for what in ({"dummies": (1, 2, 3)}, {"bones": ("root", "new")}, {"shift": 0.5},
                     {"materials": GAME[:2]}, {"materials": [body(), fur([(u + 1, v - 1) for u, v in UVS]), eyes()]},
                     {"materials": [GAME[2], GAME[0], GAME[1]]}):
            model = synth.flver(what.get("materials", GAME), what.get("dummies", (1,)),
                                **{k: v for k, v in what.items() if k in ("bones", "shift")})
            for out, lines in self.both(character(**what), paint):
                self.assertEqual(content(out), ({n: "b" for n in NAMES}, model), what)
                self.assertFalse([line for line in lines if line.startswith("CONFLICT")], what)

    def test_a_new_layout_brings_its_textures(self):
        # Another mod's paint for the game's body does not go on the new body; its fur and eyes still do.
        for new in (body(MOVED), body(shader="C_sss.mtd")):
            mod = character([new, fur(), eyes()], (1, 2), {"body_a": b"a"})
            for out, lines in self.both(mod, character(textures=ALL_B)):
                painted, model = content(out)
                self.assertEqual(painted, {"body_a": "a", "body_n": ".", "fur_a": "b", "eyes_a": "b", "eyes_em": "b"})
                self.assertEqual(model, synth.flver([new, fur(), eyes()], (1, 2)))
                conflicts = [line for line in lines if line.startswith("CONFLICT")]
                self.assertEqual(len(conflicts), 1, lines)
                self.assertIn("textures body_a, body_n: ", conflicts[0])
                self.assertIn("-> A's model with the textures it was made with wins", conflicts[0])

    def test_later_paint_for_everything_the_model_changed_brings_the_games_model_back(self):
        glowing = ("C_em.mtd", [(DIFFUSE, "body_a"), (GLOW, "body_em")], 1.0, UVS)
        mod = character([glowing, fur(), eyes(0.25)], textures={**ALL_A, "body_em": b"a"})
        (paint_last, lines), (model_last, _) = self.both(mod, character(textures=ALL_B))
        self.assertEqual(content(paint_last), ({n: "b" for n in NAMES}, synth.flver(GAME, (1,))))
        # What B left alone is the game's, not A's paint for the model that is gone. The fur is the same in both.
        (partly, _), _ = self.both(mod, character(textures={"body_a": b"b", "eyes_a": b"b"}))
        self.assertEqual(content(partly)[0],
                         {"body_a": "b", "body_n": ".", "fur_a": "a", "eyes_a": "b", "eyes_em": "."})
        self.assertEqual([line for line in lines if line.startswith("CONFLICT")][0],
                         "CONFLICT chr\\c1.chrbnd.dcx c1.flver and its textures: A changes the model and paints for it, "
                         "B paints for the game's model -> the game's model with B's textures wins")
        # The body's bumps are not drawn by A's model.
        self.assertEqual(content(model_last), ({n: "a" for n in NAMES + ("body_em",)},
                                               synth.flver([glowing, fur(), eyes(0.25)], (1,))))

    def test_a_glow_map_keeps_the_strength_it_was_painted_for(self):
        mod = character([body(), fur(), eyes(0.25)], textures={"eyes_em": b"a"})
        for out, _ in self.both(mod, character(textures={"eyes_a": b"b"})):
            self.assertEqual((content(out)[0]["eyes_a"], content(out)[0]["eyes_em"]), ("b", "a"))
        (paint_last, _), (model_last, _) = self.both(mod, character(textures={"eyes_em": b"b"}))
        self.assertEqual((content(paint_last)[0]["eyes_em"], content(paint_last)[1]), ("b", synth.flver(GAME, (1,))))
        self.assertEqual((content(model_last)[0]["eyes_em"], content(model_last)[1]),
                         ("a", synth.flver([body(), fur(), eyes(0.25)], (1,))))

    def test_the_model_stays_when_other_files_need_it_or_only_a_part_is_repainted(self):
        changed = [body(MOVED), fur(), eyes(0.25)]
        game = character(extra=[("c1.hkx", b"ragdoll")])
        for mod, paint in ((character(changed, (1, 2), ALL_A, [("c1.hkx", b"ragdoll")]), ALL_B),
                           (character(changed, (1,), ALL_A, [("c1.hkx", b"new")]), ALL_B),
                           (character(changed, (1,), ALL_A, [("c1.hkx", b"ragdoll")]), {"body_a": b"b"})):
            later = character(textures=paint, extra=[("c1.hkx", b"ragdoll")])
            (out, _), _ = self.both(mod, later, game)
            painted, model = content(out)
            self.assertEqual([painted[n] for n in ("body_a", "body_n", "eyes_a", "eyes_em")], ["a"] * 4)
            self.assertNotEqual(model, synth.flver(GAME, (1,)))

    def test_a_deleted_texture_the_new_model_draws_stays(self):
        less = synth.bnd([(0, "N:\\c\\c1.tpf", synth.tpf([(n, b"b" * 32) for n in NAMES if n != "body_a"])),
                          (1, "N:\\c\\c1.flver", synth.flver(GAME, (1,)))])
        for out, _ in self.both(character([body(MOVED)] + GAME[1:], (1, 2)), less):
            self.assertEqual(content(out)[0]["body_a"], ".")

    def test_parts_with_new_textures_of_other_names(self):
        key = "parts/wp_a_1.partsbnd.dcx"
        more = character(GAME + [("C.mtd", [(DIFFUSE, "gem_a")], 1.0, MOVED)], textures={"gem_a": b"a"})
        for out, lines in self.both(more, character(textures={"fur_a": b"b", "rope_a": b"b"}), key=key):
            painted, _ = content(out)
            self.assertEqual((painted["gem_a"], painted["fur_a"], painted["rope_a"]), ("a", "b", "b"))
            self.assertFalse([line for line in lines if line.startswith("CONFLICT")])

    def test_two_new_models(self):
        ours, theirs = [body(MOVED), fur(), eyes()], [body(), fur(MOVED), eyes()]
        (out, _), _ = self.both(character(ours, textures={"body_a": b"a", "eyes_a": b"a"}),
                                character(theirs, textures={"fur_a": b"b"}))
        painted, model = content(out)
        self.assertEqual(model, synth.flver(theirs, (1,)))
        self.assertEqual((painted["body_a"], painted["fur_a"], painted["eyes_a"]), (".", "b", "a"))

    def test_unreadable_model_merges_as_before(self):
        broken = character(textures=ALL_A).replace(b"FLVER\0L\0", b"FLVER\0B\0")
        (out, lines), _ = self.both(broken, character(textures=ALL_B))
        self.assertEqual(content(out)[0], {n: "b" for n in NAMES})
        self.assertTrue(any("not checked for pieces that belong together" in line for line in lines), lines)

    def test_textures_beside_the_binder(self):
        big = "chr/c1_2.tpf.dcx"
        game = {KEY: character(), big: synth.tpf([("mane_a", b"." * 16), ("horn_a", b"." * 16)])}
        mane = "C.mtd", [(DIFFUSE, "mane_a")], 1.0, UVS
        horn = "C.mtd", [(DIFFUSE, "horn_a")], 1.0, UVS
        game[KEY] = character(GAME + [mane, horn])
        paint = {big: synth.tpf([("mane_a", b"b" * 32), ("horn_a", b"b" * 32)])}
        # New bones: the model stays. Only one mod ships each file, and still the mane is not B's.
        moved = {KEY: character(GAME + [mane[:3] + (MOVED,), horn], (1, 2))}
        out, lines = self.merge(big, game, ("A", moved), ("B", paint))
        self.assertEqual([e[2][:1] for e in tpf_read(out)["entries"]], [b".", b"b"])
        self.assertEqual(len([line for line in lines if line.startswith("CONFLICT")]), 1, lines)
        self.assertEqual(self.merge(KEY, game, ("A", moved), ("B", paint))[0], moved[KEY])
        # The same bones, everything new repainted: B's textures and the game's model.
        moved = {KEY: character(GAME + [mane[:3] + (MOVED,), horn])}
        self.assertEqual(self.merge(big, game, ("A", moved), ("B", paint))[0], paint[big])
        out, lines = self.merge(KEY, game, ("A", moved), ("B", paint))
        self.assertEqual(out, game[KEY])
        self.assertEqual(len([line for line in lines if line.startswith("CONFLICT")]), 1, lines)


class ClipTests(Folder):
    KEY = "chr/c1.anibnd.dcx"
    EVENTS = [(1, 0.5, 0.6, b"\1"), (7, 2.0, 3.0, b"\2"), (9, 2.5, 3.0, b"\3")]
    SHORT = [(1, 0.5, 0.6, b"\1"), (7, 1.0, 1.5, b"\2")]

    def binder(self, events, *made):
        return {self.KEY: synth.bnd([(0, "N:\\c\\c1.tae", synth.tae({3000: events, 3001: self.EVENTS})),
                                     (1, "N:\\c\\a000_003000.hkx", clip(*made))])}

    def result(self, *mods):
        out, lines = self.merge(self.KEY, self.binder(self.EVENTS, 3.0), *mods)
        entries = containers.bnd4_read(out)["entries"]
        tae = entries[0][3]
        return tae, entries[1][3], lines

    def events(self, tae):
        return [(e[0][0], round(struct.unpack("<f", e[1])[0], 2)) for e in
                read_anims(tae, arg_sizes(tae, []))[3000].signature[1]]

    def test_only_sorted_events_are_no_change_beside_another_mods_edit(self):
        sorted_only = self.binder(self.EVENTS[::-1], 3.0)
        for mods in ((("A", self.binder(self.SHORT, 1.5)), ("B", sorted_only)),
                     (("B", sorted_only), ("A", self.binder(self.SHORT, 1.5)))):
            tae, hkx, lines = self.result(*mods)
            self.assertEqual((self.events(tae), hkx), ([(1, 0.5), (7, 1.0)], clip(1.5)))
            self.assertFalse([line for line in lines if line.startswith("CONFLICT")])

    def test_the_clip_goes_with_the_events_that_win(self):
        more = self.binder(self.EVENTS + [(16, 0.0, 0.5, b"")], 3.0)
        tae, hkx, lines = self.result(("A", self.binder(self.SHORT, 1.5)), ("B", more))
        self.assertEqual((len(self.events(tae)), hkx), (4, clip(3.0)))
        self.assertTrue(any("a000_003000.hkx: the game's clip (3.00 s), not A's (1.50 s)" in line for line in lines))
        tae, hkx, _ = self.result(("B", more), ("A", self.binder(self.SHORT, 1.5)))
        self.assertEqual((len(self.events(tae)), hkx), (2, clip(1.5)))

    def test_a_clip_of_the_same_length_or_without_own_events_stays(self):
        more = self.binder(self.EVENTS + [(16, 0.0, 0.5, b"")], 3.0)
        for events, made in ((self.SHORT, (3.0, 7)), (self.EVENTS, (1.5,))):
            self.assertEqual(self.result(("A", self.binder(events, *made)), ("B", more))[1], clip(*made))


if __name__ == "__main__":
    unittest.main()
