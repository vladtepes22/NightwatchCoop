"""patches/coop-sites.json (written by tests/test_coop_sites.cpp --write-json from the table in
gpu/shim/party/coop_sites.h) and the patch check built on it: an enabled XML patch that writes over a required co-op
hook site is reported by name, a harmless one is not. The game itself is checked by the C++ test (BB_TEST_EBOOT)."""
from paths import ROOT
import tempfile
import unittest
from pathlib import Path

import patches

BASE = patches.EBOOT_BASE


def xml_with(patches_by_name):
    rows = []
    for name, lines in patches_by_name.items():
        body = ''.join(f'<Line Type="bytes" Address="{hex(BASE + off)}" Value="{value}"/>' for off, value in lines)
        rows.append(f'<Metadata Name="{name}" AppVer="01.09" isEnabled="true"><PatchList>{body}</PatchList></Metadata>')
    f = tempfile.NamedTemporaryFile('w', suffix='.xml', delete=False, encoding='utf-8')
    f.write('<Patch>' + ''.join(rows) + '</Patch>')
    f.close()
    return f.name


class CoopSites(unittest.TestCase):
    def test_file_is_read(self):
        sites = patches.coop_sites()
        self.assertGreater(len(sites), 5)
        for s in sites:
            self.assertTrue(s['name'] and s['feature'])
            self.assertGreater(s['len'], 0)
        self.assertEqual(len({s['name'] for s in sites}), len(sites))
        self.assertEqual(patches.coop_sites(ROOT / 'no-such-file.json'), [])

    def test_overlapping_patch_is_named(self):
        site = next(s for s in patches.coop_sites() if s['required'])
        path = xml_with({'Overlap': [(site['off'] + 1, '90')],            # inside the hook's bytes
                         'Edge': [(site['off'] + site['len'] - 1, '90')], # its last byte
                         'Before': [(site['off'] - 1, '90')],             # the byte before: untouched
                         'After': [(site['off'] + site['len'], '90')],    # the byte after: untouched
                         'Far': [(0x100, '90')]})
        try:
            report = patches.coop_site_report(path, ['Overlap', 'Edge', 'Before', 'After', 'Far', 'Unknown'])
        finally:
            Path(path).unlink()
        self.assertEqual([n for n, _ in report], ['Overlap', 'Edge'])
        self.assertIn(site['name'], report[0][1])

    def test_optional_sites_are_not_reported(self):
        optional = next(s for s in patches.coop_sites() if not s['required'])
        path = xml_with({'Optional': [(optional['off'], '90')]})
        try:
            report = patches.coop_site_report(path, ['Optional'])
        finally:
            Path(path).unlink()
        self.assertEqual(report, [])

    def test_shipped_patches_leave_the_sites_alone(self):
        import xml.etree.ElementTree as ET
        names = [m.get('Name') for m in ET.parse(ROOT / 'patches/Bloodborne.xml').getroot().iter('Metadata')
                 if m.get('AppVer') == '01.09']
        self.assertEqual(patches.coop_site_report(ROOT / 'patches/Bloodborne.xml', names), [])


if __name__ == '__main__':
    unittest.main()
