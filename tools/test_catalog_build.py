"""tools/catalog_build.py on small made-up catalogs: the lighter scene colour format, the other vendor, what is left out."""
import argparse
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import catalog_build as cb  # noqa: E402
import recipe_catalog as rc  # noqa: E402
import test_recipe_catalog as made  # noqa: E402

PS, VS, OTHER = 0x1111, 0x2222, 0x3333


def draws(color=cb.FULL, vendor='nvidia', clip=0, motion=0, program=PS):
    """The files of one pipeline: a pixel shader drawing to `color`, a vertex shader."""
    records = [made.stage(program, 0, made.pixel(color=color[:3] + color[4:] + b'\0', clip=clip, motion=motion), mask=1),
               made.stage(VS, 0, made.vertex(clip))]
    kind, key = made.pipeline(rc.hash_combine(program, 0), rc.hash_combine(VS, 0), motion=motion)
    key = bytearray(key)
    key[8 + 184:8 + 192] = color[:3] + color[4:] + b'\0'
    test = made.RecipeCatalogTest()
    return test.convert([*records, (kind, bytes(key))], vendor)


class CatalogBuildTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.count = 0

    def catalog(self, files):
        self.count += 1
        folder = Path(self.tmp.name) / str(self.count)
        folder.mkdir()
        for name, data in files.items():
            (folder / name).write_bytes(data)
        return cb.Catalog(folder)

    def rewrite(self, source, *known, same_vendor=True, nvidia=True):
        r = cb.Rewriter(source, same_vendor, nvidia, [cb.target_formats(known)])
        return self.catalog(r.run()), r.counts

    def test_an_option_pipeline_becomes_the_usual_one(self):
        usual, light = self.catalog(draws()), self.catalog(draws(cb.LIGHT))
        out, counts = self.rewrite(light, usual)
        (key,), (want,) = out.keys.values(), usual.keys.values()
        self.assertEqual(out.targets(key), {0: cb.FULL})
        self.assertEqual(key[8 + 48:], want[8 + 48:])
        self.assertEqual({s[4].identity() for s in out.shaders.values()}, {s[4].identity() for s in usual.shaders.values()})
        self.assertEqual(counts['pipelines of the lighter scene colour format, written with the usual one'], 1)

    def test_the_games_own_light_targets_stay(self):
        light = self.catalog(draws(cb.LIGHT))
        for known in ([], [self.catalog(draws(cb.LIGHT))], [self.catalog(draws(cb.LIGHT)), self.catalog(draws())]):
            out, _ = self.rewrite(light, *known)
            self.assertEqual([out.targets(k) for k in out.keys.values()], [{0: cb.LIGHT}])

    def test_clip_distance_flag_of_the_other_vendor(self):
        flag = lambda c: [s[4].runtime[rc.FS_CLIP] for s in c.shaders.values() if s[0] == PS]
        nvidia, amd = self.catalog(draws(clip=1)), self.catalog(draws(clip=1, vendor='amd'))
        self.assertEqual((flag(nvidia), flag(amd)), ([1], [0]))
        self.assertEqual(flag(self.rewrite(nvidia, same_vendor=False, nvidia=False)[0]), [0])
        self.assertEqual(flag(self.rewrite(amd, same_vendor=False, nvidia=True)[0]), [1])

    def test_generated_shaders_stay_with_their_vendor(self):
        files = {n: b + bytes(4) if n.endswith('.key') else b for n, b in draws().items()}
        self.assertEqual(len(self.rewrite(self.catalog(files))[0].keys), 1)
        self.assertEqual(len(self.rewrite(self.catalog(files), same_vendor=False)[0].keys), 0)

    def test_shaders_without_a_pipeline_are_left_out(self):
        files = {**{n: b for n, b in draws(program=OTHER).items() if not n.endswith('.key')}, **draws()}
        self.assertEqual({s[0] for s in self.rewrite(self.catalog(files))[0].shaders.values()}, {PS, VS})

    def test_recipes_this_engine_never_draws(self):
        ours = [self.catalog(draws()), self.catalog(draws(cb.LIGHT, program=OTHER))]
        for color, program, kept in ((cb.FULL, PS, 1), (cb.LIGHT, PS, 0), (cb.LIGHT, 0x4444, 1), (b'\x0a\x80\0\0\4\5\6\7', 0x4444, 0)):
            recipes = self.catalog(draws(color, program=program))
            cb.drawn_here(recipes, ours)
            self.assertEqual(len(recipes.keys), kept, (color, program))
            self.assertEqual(len(cb.used_files(recipes)), 5 * kept)

    def test_recipes_with_a_kind_of_texture_never_drawn(self):
        def one(kind, bound=1):
            catalog = self.catalog(draws())
            (value,) = (h for h, s in catalog.shaders.items() if s[0] == PS)
            spec = catalog.shaders[value][4]
            spec.images, spec.buffers, spec.bits = [bytes([kind]) + bytes(23)], [], (b'0' * 127) + (b'1' if bound else b'0')
            return catalog
        ours = [one(9)]
        for recipes, kept in ((one(9), 1), (one(13), 0), (one(9, bound=0), 0)):
            cb.drawn_here(recipes, ours)
            self.assertEqual(len(recipes.keys), kept)

    def test_an_option_pipeline_stays_with_its_vendor(self):
        out, _ = self.rewrite(self.catalog(draws(cb.LIGHT)), self.catalog(draws()), same_vendor=False, nvidia=False)
        self.assertEqual(len(out.keys), 0)

    def test_pipelines_no_start_builds(self):
        self.assertEqual([cb.never_built(self.catalog(draws(motion=m)).folder) for m in (0, 1)], [0, 0])
        files = draws(motion=1)
        (name,) = (n for n in files if n.endswith('.key'))
        key = bytearray(files[name])
        key[8 + 336] = 0
        folder = self.catalog({**files, name: bytes(key)}).folder
        self.assertEqual((cb.never_built(folder), len(list(folder.glob('*.key')))), (1, 0))

    def test_one_object_motion_format(self):
        files = draws(motion=1)
        (name,) = (n for n in files if n.endswith('.key'))
        old = bytearray(files[name])
        old[8 + 184 + 56:8 + 184 + 64] = bytes.fromhex('ce01000004050607')
        old[8 + 280 + 28] = 15
        both = self.catalog({**files, 'g_0x1.key': bytes(old)})
        twice, count = cb.one_motion_format(both.folder)
        self.assertEqual((twice, count['key']), (1, 1))
        self.assertEqual([p.read_bytes() for p in both.folder.glob('*.key')], [files[name]])
        self.assertNotIn(name if (both.folder / 'g_0x1.key').exists() else 'g_0x1.key', (both.folder / 'files.txt').read_text())

    def test_a_whole_build(self):
        """Every step in order, with a lab that copies instead of compiling: both vendors get every source."""
        class Lab(cb.Build):
            def lab(self, step, source, target=None, *_, fit=False):
                if step != '--check-catalog':
                    target.mkdir(parents=True, exist_ok=True)
                    for path in source.iterdir():
                        if path.name not in ('files.txt', 'gpu.txt'):
                            (target / path.name).write_bytes(path.read_bytes())

        root = Path(self.tmp.name)
        def folder(place, files, vendor):
            path = root / place
            path.mkdir(parents=True)
            for name, data in {**files, 'profile.bin': b'p', 'gpu.txt': f'vendor {vendor:04X} device 0001'.encode()}.items():
                (path / name).write_bytes(data)
            return path

        folder('shipped/CUSA03173', draws(), 0x10DE)
        folder('shipped/amd/CUSA03173', draws(vendor='amd'), 0x1002)
        added = folder('tour', draws(program=OTHER), 0x10DE)
        options = argparse.Namespace(lab=None, game=None, eboot=None, shipped=root / 'shipped', recipes=None, add=[added],
                                     reference=[], out=root / 'out', work=root / 'work')
        self.assertEqual(Lab(options).run(), 0)
        for place in ('CUSA03173', 'amd/CUSA03173'):
            out = cb.Catalog(root / 'out' / place)
            self.assertEqual({s[0] for s in out.shaders.values()}, {PS, OTHER, VS})
            self.assertEqual(len({out.shaders[out.stages(k)[0]][0] for k in out.keys.values()}), 2)
            self.assertEqual(cb.vendor_of(out.folder), 0x1002 if 'amd' in place else 0x10DE)

    def test_game_code_is_refused(self):
        good = self.catalog(draws()).folder
        cb.check_no_code(good)
        path = next(good.glob('*.bbs'))
        state = path.read_bytes()
        path.write_bytes(state + bytes(4))
        self.assertRaises(SystemExit, cb.check_no_code, good)
        path.write_bytes(state)
        (good / 'readme.txt').write_text('x')
        self.assertRaises(SystemExit, cb.check_no_code, good)


if __name__ == '__main__':
    unittest.main()
