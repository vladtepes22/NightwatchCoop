"""shader_tour.py: when a run is ended from outside, the progress file, the settings (no game run)."""
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

import shader_tour as st


class ShaderTour(unittest.TestCase):
    def test_watch(self):
        w = st.Watch(0, 100, 300)
        self.assertIsNone(w.step('World warper: tour: warping to Dream, row 1 (m21)\n', 90))
        self.assertIsNone(w.step('World warper: curve: 60 s\n', 180))
        self.assertIn('no progress for 100 s at Dream', w.step('World warper: curve: 120 s\n', 191))
        w = st.Watch(0, 100, 300)
        for now in range(0, 300, 50):
            self.assertIsNone(w.step('World warper: row 1: enemy\n', now))
        self.assertIn('over 300 s', w.step('World warper: row 1: enemy\n', 301))

    def test_crash_ends_the_run_soon(self):
        w = st.Watch(0, 100, 300)
        self.assertIsNone(w.step('guest fault at 0x1\n', 10))
        self.assertIn('crashed at the start: guest fault', w.step('', 31))

    def test_progress_and_settings(self):
        with tempfile.TemporaryDirectory() as tmp:
            state = Path(tmp) / 'state.txt'
            self.assertEqual(st.finished_places(state), (0, False))
            state.write_text('todorig 0\nstart 1\ndone 1 0 0\nstart 2\nskip 2 no load\nremo 5\ntod 1 1 0\nfinished\n')
            self.assertEqual(st.finished_places(state), (3, True))
            ini = Path(tmp) / 'bbport.ini'
            ini.write_text('# x\nfullscreen=1\nupscaler=off\n')
            st.set_ini(ini, ['fullscreen=0', 'new=1'])
            self.assertEqual(ini.read_text(), '# x\nfullscreen=0\nupscaler=off\nnew=1\n')

    def test_another_game_or_a_full_disk_stops_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            a = types.SimpleNamespace(work=Path(tmp), yield_to=[], min_free_gb=0, max_gb=1)
            for program, blocked in ((tmp + r'\NightwatchCoop\engine\out\bb-probe.exe', None),
                                     (r'C:\elsewhere\bb-probe.exe', 'another Nightwatch game')):
                with mock.patch.object(st, 'game_pids', return_value=[7]), \
                        mock.patch.object(st, 'program_of', return_value=program):
                    self.assertEqual(st.in_the_way(a), blocked)
                    slashes = types.SimpleNamespace(work=tmp.replace('\\', '/').upper(), yield_to=[])
                    self.assertEqual(st.in_the_way(slashes), blocked)
            self.assertIsNone(st.disk_trouble(a))
            a.min_free_gb = 10**9
            self.assertIn('GB free', st.disk_trouble(a))
            (Path(tmp) / 'x').write_bytes(b'12')
            a.min_free_gb, a.max_gb = 0, 0
            self.assertIn('--max-gb', st.disk_trouble(a))

    def test_the_tour_is_joined_by_the_lab(self):
        """The shipped catalog and then the tour are seeded into one cache, and its export replaces the shipped folder of
        this vendor only."""
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            game = st.catalog_intake.GAME
            shipped, cache = tmp / 'pkg' / 'engine' / 'shader-catalog', tmp / 'root' / 'user' / 'cache' / game
            for folder, vendor in ((shipped / game, '10DE'), (shipped / 'amd' / game, '1002'), (cache, '')):
                folder.mkdir(parents=True)
                (folder / 'profile.bin').write_text('p')
                (folder / 'a_0.bbs').write_text('shipped')
                (folder / 'gpu.txt').write_text(f'vendor {vendor} device 1')
            cache.with_suffix('.vkcache').write_text('v')

            def export(lab, source, out):
                out.mkdir()
                (out / 'gpu.txt').write_text('vendor 10DE device 2')
                (out / 'a_0.bbs').write_text('joined')
                (out / 'profile.bin').write_text('p')
                return True, ''
            seed = mock.Mock(return_value=types.SimpleNamespace(stdout='', returncode=0))
            a = types.SimpleNamespace(work=tmp / 'work', package=tmp / 'pkg', game='G', lab=Path('lab.exe'))
            a.work.mkdir()
            with mock.patch.object(st.catalog_intake, 'export', export), mock.patch('builtins.print'), \
                    mock.patch.object(st.catalog_intake, 'check', return_value=(True, '')), \
                    mock.patch.object(st.subprocess, 'run', seed):
                self.assertEqual(st.compare(a, tmp / 'root'), 0)
            joined = a.work / 'catalog'
            self.assertEqual([c.args[0][2] for c in seed.call_args_list],
                             [str(joined / game), str(a.work / 'tour-catalog')])
            self.assertEqual((joined / game / 'a_0.bbs').read_text(), 'joined')
            self.assertEqual((joined / game / 'gpu.txt').read_text(), 'vendor 10DE device 1')
            self.assertEqual((joined / 'amd' / game / 'a_0.bbs').read_text(), 'shipped')

    def test_runs_go_on_and_stop(self):
        """main() with the game replaced: resumes after a crash, stops after three starts lost at one place, at another
        game, and starts nothing for a finished tour."""
        def tour(results, blockers=(), finished=False):
            with tempfile.TemporaryDirectory() as tmp:
                user = Path(tmp) / 'root' / 'user'
                user.mkdir(parents=True)
                if finished:
                    (user / st.STATE).write_text('finished\n')
                run = mock.Mock(side_effect=results)
                argv = ['shader_tour.py', '--package', tmp, '--save', tmp, '--work', tmp, '--min-free-gb', '0']
                with mock.patch('sys.argv', argv), mock.patch('builtins.print'), \
                        mock.patch.multiple(st, prepare=lambda a: user.parent, one_run=run, compare=lambda a, root: 0,
                                            stuck_games=lambda: [], in_the_way=mock.Mock(side_effect=[*blockers, *[None] * 9])):
                    st.main()
                return run.call_count
        crash, end = ('crashed', 'A', False), ('exit 0', 'B', True)
        self.assertEqual(tour([crash, crash, ('crashed', 'B', False), end]), 4)
        self.assertEqual(tour([crash] * 9), 3)
        self.assertEqual(tour([('made room for x', 'A', False)] * 9, [None, 'x']), 1)
        self.assertEqual(tour([('disk: full', 'A', False)] * 9), 1)
        self.assertEqual(tour([], finished=True), 0)


if __name__ == '__main__':
    unittest.main()
