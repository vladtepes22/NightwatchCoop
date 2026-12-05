import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import catalog_intake as ci  # noqa: E402


class CatalogIntakeTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def catalog(self, path, vendor, files):
        path.mkdir(parents=True)
        (path / 'profile.bin').write_bytes(b'P')
        (path / 'gpu.txt').write_text(f'vendor {vendor:04X} device 0001\n')
        for name, data in files.items():
            (path / name).write_bytes(data)
        return path

    def test_vendor_and_shipped_catalogs(self):
        nv = self.catalog(self.root / 'cat' / 'CUSA03173', 0x10DE, {})
        amd = self.catalog(self.root / 'cat' / 'amd' / 'CUSA03173', 0x1002, {})
        self.assertEqual(ci.vendor_of(nv), 0x10DE)
        self.assertEqual(ci.vendor_of(self.root), 0)
        self.assertEqual(ci.shipped_catalogs(self.root / 'cat'), {0x10DE: nv, 0x1002: amd})

    def test_merge_adds_new_keeps_shipped(self):
        target = self.catalog(self.root / 't', 0x10DE, {'a.meta': b'old', 'b.key': b'same'})
        source = self.catalog(self.root / 's', 0x10DE, {'a.meta': b'new', 'b.key': b'same', 'c.bbs': b'c'})
        (source / 'files.txt').write_text('x\n')
        self.assertEqual(ci.merge(source, target, dry_run=True), (1, 1, 1))
        self.assertFalse((target / 'c.bbs').exists())
        self.assertEqual(ci.merge(source, target, dry_run=False), (1, 1, 1))
        self.assertEqual((target / 'c.bbs').read_bytes(), b'c')
        self.assertEqual((target / 'a.meta').read_bytes(), b'old')
        self.assertEqual((target / 'profile.bin').read_bytes(), b'P')
        ci.write_files_list(target)
        self.assertEqual((target / 'files.txt').read_text().split(), ['a.meta', 'b.key', 'c.bbs', 'profile.bin'])

    def test_player_caches_from_folder_and_zip(self):
        cache = self.root / 'user' / 'cache' / 'CUSA03173'
        cache.mkdir(parents=True)
        (cache / 'profile.bin').write_bytes(b'P')
        self.assertEqual(ci.player_caches(cache, self.root), [cache])
        self.assertEqual(ci.player_caches(self.root / 'user', self.root), [cache])
        archive = self.root / 'player.zip'
        with zipfile.ZipFile(archive, 'w') as z:
            z.writestr('cache/CUSA03173/profile.bin', b'P')
        scratch = self.root / 'scratch'
        scratch.mkdir()
        found = ci.player_caches(archive, scratch)
        self.assertEqual([p.name for p in found], ['CUSA03173'])

    def test_zip_with_parent_path_is_refused(self):
        archive = self.root / 'bad.zip'
        with zipfile.ZipFile(archive, 'w') as z:
            z.writestr('../evil/profile.bin', b'P')
        with self.assertRaises(SystemExit):
            ci.player_caches(archive, self.root)


if __name__ == '__main__':
    unittest.main()
