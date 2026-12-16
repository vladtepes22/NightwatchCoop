"""Jump on L3 is not part of the party mods check (start/mods.cpp JumpL3Layer, BuildModsOverlay).

Runs out/bb-start.exe --test-mods on a stand-in game folder whose player script is a plain-text c0000.hks with the
dash-jump test: with BB_JUMP_L3=1 the overlay holds the changed script, and party_mods.txt is the same as with the
setting off (no gameplay mod: the zero hash). Windows only (junctions), needs out/bb-start.exe.
"""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
START = ROOT / 'out' / 'bb-start.exe'
OLD = 'env(ActionRequest, Arm_Rolling) == TRUE and env(GetSpEffectId, 390) == TRUE'
NEW = 'env(ActionRequest, Arm_L3) == TRUE and env(GetSpEffectId, 391) == TRUE'
SCRIPT = Path('dvdroot_ps4') / 'action' / 'script' / 'c0000.hks'


@unittest.skipUnless(START.is_file() and os.name == 'nt', 'needs out/bb-start.exe on Windows')
class JumpL3PartyTest(unittest.TestCase):
    def run_start(self, base: Path, jump: str) -> tuple[str, Path]:
        out = base / f'out-{jump}'
        env = dict(os.environ, BB_JUMP_L3=jump)
        env.pop('BB_GAME_UPDATE_DIR', None)
        result = subprocess.run([str(START), '--test-mods', str(base / 'game'), str(out), str(base / 'mods'),
                                 str(base / 'mods.json')], env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return (out / 'party_mods.txt').read_text(encoding='utf-8'), Path(result.stdout.strip().splitlines()[-1])

    def test_party_mods_file_ignores_the_setting(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            script = base / 'game' / SCRIPT
            script.parent.mkdir(parents=True)
            script.write_text(f'function A()\n    if x then\n    elseif {OLD} then\n    end\nend\n', newline='\n')
            (base / 'game' / 'eboot.bin').write_bytes(b'')
            (base / 'mods').mkdir()
            off, _ = self.run_start(base, '0')
            on, view = self.run_start(base, '1')
            self.assertEqual(on, off)
            self.assertIn('hash ' + '0' * 64, on)
            self.assertNotIn('Jump on L3', on)
            loaded = (view / SCRIPT).read_text(encoding='utf-8')
            self.assertIn(NEW, loaded)
            self.assertNotIn(OLD, loaded)


if __name__ == '__main__':
    unittest.main()
