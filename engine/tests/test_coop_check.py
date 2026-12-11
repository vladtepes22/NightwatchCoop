"""scripts/coop_check.py: the fingerprint and its comparison, and each check on fixture folders (clean, wrong eboot,
overlapping patch, broken save, busy port). Nothing here needs the game."""
from paths import ROOT
import json
import os
import tempfile
import time
import unittest
from pathlib import Path

import coop_check as cc


def fixture_out(patch_names=(), patch_hash='a' * 64, mods_hash='b' * 64):
    out = Path(tempfile.mkdtemp())
    (out / 'party_patch_hash.txt').write_text('\n'.join(['# x', f'hash {patch_hash}'] + [f'patch {n}' for n in patch_names]) + '\n')
    (out / 'party_mods.txt').write_text(f'# x\nhash {mods_hash}\n')
    return out


def fixture_xml(name, offset):
    base = 0x400000
    f = tempfile.NamedTemporaryFile('w', suffix='.xml', delete=False, encoding='utf-8')
    f.write(f'<Patch><Metadata Name="{name}" AppVer="01.09" isEnabled="true"><PatchList>'
            f'<Line Type="bytes" Address="{hex(base + offset)}" Value="90"/></PatchList></Metadata></Patch>')
    f.close()
    return f.name


class Fingerprint(unittest.TestCase):
    def test_sites_hash_ignores_line_endings(self):
        lf, crlf = Path(tempfile.mkdtemp()), Path(tempfile.mkdtemp())
        for root, nl in ((lf, b'\n'), (crlf, b'\r\n')):
            (root / 'patches').mkdir()
            (root / 'patches/coop-sites.json').write_bytes(nl.join([b'{', b'  "sites": []', b'}', b'']))
        out, game = fixture_out(), Path(tempfile.mkdtemp())
        a = cc.fingerprint(game, out, root=lf, image_hash='c' * 64)
        b = cc.fingerprint(game, out, root=crlf, image_hash='c' * 64)
        self.assertEqual(a['sites'], b['sites'])
        self.assertNotEqual(a['sites'], 'none')

    def test_line_roundtrip_and_compare(self):
        out = fixture_out()
        game = Path(tempfile.mkdtemp())
        mine = cc.fingerprint(game, out, image_hash='c' * 64)
        self.assertEqual(mine['patches'], 'a' * 64)
        self.assertEqual(mine['mods'], 'b' * 64)
        self.assertEqual(mine['params'], 'none')  # no gameparam in the fixture
        self.assertNotEqual(mine['sites'], 'none')
        line = cc.fingerprint_line(mine)
        self.assertEqual(line.count('|'), 5)
        theirs = cc.parse_line(line)
        self.assertEqual(cc.compare(mine, theirs), [])  # prefixes of the same values match
        self.assertIsNone(cc.parse_line('hello'))
        self.assertIsNone(cc.parse_line(line.replace('mods', 'mud')))
        self.assertIsNone(cc.parse_line(' | '.join(line.split(' | ')[:5])))  # a part missing

    def test_what_differs_is_named(self):
        out = fixture_out()
        mine = cc.fingerprint(Path(tempfile.mkdtemp()), out, image_hash='c' * 64)
        other_out = fixture_out(patch_hash='d' * 64, mods_hash='e' * 64)
        theirs = cc.fingerprint(Path(tempfile.mkdtemp()), other_out, image_hash='f' * 64)
        theirs['build'] = '0.8.1'
        text = ' '.join(cc.compare(mine, cc.parse_line(cc.fingerprint_line(theirs))))
        for word in ('bbport build differs', 'another game version', 'gameplay patches differ', 'gameplay mods differ'):
            self.assertIn(word, text)
        self.assertNotIn('game params differ', text)  # both 'none'
        self.assertNotIn('hook site table', text)


class Checks(unittest.TestCase):
    def test_game_clean_wrong_eboot_and_damaged(self):
        explain = lambda kind, title, version: f'{kind} {title} {version}'
        self.assertEqual(cc.check_game('g', lambda g: None, explain)['status'], cc.OK)
        wrong = cc.check_game('g', lambda g: ('wrong_eboot', 'CUSA03173', '01.09'), explain)
        self.assertEqual(wrong['status'], cc.FAIL)
        self.assertIn('wrong_eboot', wrong['what'])
        self.assertEqual(cc.check_game('g', lambda g: ('damaged_files', 'CUSA03173', '01.09'), explain)['status'], cc.WARN)
        self.assertEqual(cc.check_game('g', lambda g: ('missing_update', 'CUSA03173', '01.00'), explain)['status'], cc.WARN)
        self.assertEqual(cc.check_game(None)['status'], cc.WARN)

        def boom(g):
            raise OSError('gone')
        self.assertEqual(cc.check_game('g', boom, explain)['status'], cc.FAIL)

    def test_patches_over_a_co_op_hook(self):
        import patches
        site = next(s for s in patches.coop_sites() if s['required'])
        clean = fixture_xml('Harmless', 0x100)
        bad = fixture_xml('Overlapping', site['off'] + 1)
        try:
            out = fixture_out(['Overlapping'])
            res = cc.check_patches(out, bad)
            self.assertEqual(res['status'], cc.WARN)
            self.assertIn('Overlapping', res['what'])
            self.assertIn(site['name'], res['what'])
            self.assertEqual(cc.check_patches(fixture_out(['Harmless']), clean)['status'], cc.OK)
        finally:
            os.unlink(clean)
            os.unlink(bad)
        self.assertEqual(cc.check_patches(Path(tempfile.mkdtemp()))['status'], cc.SKIP)  # nothing prepared yet

    def test_save(self):
        now = time.time()
        user = Path(tempfile.mkdtemp())
        self.assertEqual(cc.check_save(None)['status'], cc.SKIP)
        self.assertEqual(cc.check_save(user)['status'], cc.WARN)  # no party save yet
        party = user / 'savedata_party' / 'slot0'
        party.mkdir(parents=True)
        (party / 'userdata0000').write_bytes(b'x' * 64)
        ok = lambda path: None
        res = cc.check_save(user, now, ok)
        self.assertEqual(res['status'], cc.WARN)  # readable, but no backup
        self.assertIn('no backup', res['what'])
        backup = user / 'save_backups' / 'party_sessions'
        backup.mkdir(parents=True)
        (backup / 'copy').write_bytes(b'x')
        self.assertEqual(cc.check_save(user, now + 3600, ok)['status'], cc.OK)
        old = cc.check_save(user, now + 40 * 86400, ok)
        self.assertEqual(old['status'], cc.WARN)
        self.assertIn('days old', old['what'])

        def broken(path):
            raise ValueError('not a save')
        res = cc.check_save(user, now, broken)
        self.assertEqual(res['status'], cc.FAIL)
        self.assertIn('userdata0000', res['what'])
        (party / 'userdata0000.bbtmp').write_bytes(b'x')
        self.assertIn('interrupted', cc.check_save(user, now, ok)['what'])
        # the save is never written: the files are as they were
        self.assertEqual((party / 'userdata0000').read_bytes(), b'x' * 64)

    def test_network(self):
        self.assertEqual(cc.check_network(0)['status'], cc.OK)  # port 0: any free one

        def busy(sock, port):
            raise OSError(10048, 'address in use')
        res = cc.check_network(9307, busy)
        self.assertEqual(res['status'], cc.WARN)
        self.assertIn('TCP 9307', res['what'])
        self.assertIn('UDP 9307', res['what'])

    def test_main_exit_codes_and_json(self):
        import contextlib
        import io
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = cc.main(['--json', '--port', '0', '--out', str(fixture_out())])
        self.assertEqual(code, 0)  # no game given is a warning, not a stop
        data = json.loads(buf.getvalue())
        self.assertEqual({c['id'] for c in data['checks']}, {'game', 'patches', 'save', 'network'})
        self.assertIn('bbport', data['line'])
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(cc.main(['--compare', 'not a line', '--port', '0']), 2)


if __name__ == '__main__':
    unittest.main()
