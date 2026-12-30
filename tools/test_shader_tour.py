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
