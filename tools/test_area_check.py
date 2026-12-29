import argparse
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import area_check as ac  # noqa: E402


def wline(place, b, e, fps, valid=1, reason='-', frames=30, npass=1):
    return (f'[area-check] window {place} pass {npass} begin_qpc_ms {b} end_qpc_ms {e} frames {frames} fps {fps} '
            f'p50_ms 10.0 p99_ms 12.0 low1_fps 80.0 low01_fps 70.0 max_ms 15.0 valid {valid} reason {reason} '
            f'pos 1.0 2.0 3.0')


def write(path, text, **kw):
    path.write_text(text, encoding='utf-8', newline='\n', **kw)


def pm_csv(path, rows):
    lines = ['Application,CPUStartQPCTimeInMs,MsBetweenPresents,MsGPUBusy']
    lines += [f'{app},{t},{ms},{busy}' for app, t, ms, busy in rows]
    path.write_bytes(('\n'.join(lines) + '\n').encode('utf-8-sig'))


def frames(app, start, n, ms, busy):
    return [(app, start + i * 1.0, ms, busy) for i in range(n)]


class ParseVariant(unittest.TestCase):
    def test_base(self):
        self.assertEqual(ac.parse_variant('base'), {'name': 'base', 'env': {}})

    def test_one_env(self):
        self.assertEqual(ac.parse_variant('nocrumbs:BB_BREADCRUMBS=0'),
                         {'name': 'nocrumbs', 'env': {'BB_BREADCRUMBS': '0'}})

    def test_two_env(self):
        v = ac.parse_variant('x:A=1; B = two ;')
        self.assertEqual(v, {'name': 'x', 'env': {'A': '1', 'B': 'two'}})


class Stats(unittest.TestCase):
    def test_low_fps(self):
        ms = [10.0, 10.0, 10.0, 20.0]
        self.assertAlmostEqual(ac.low_fps(ms, 0.25), 50.0)
        self.assertAlmostEqual(ac.low_fps(ms, 0.5), 1000.0 / 15.0)
        self.assertAlmostEqual(ac.low_fps(ms, 0.001), 50.0)  # at least one frame
        self.assertAlmostEqual(ac.low_fps(ms, 1.0), 1000.0 / 12.5)

    def test_pct(self):
        v = [1, 2, 3, 4, 5]
        self.assertEqual(ac.pct(v, 0.0), 1)
        self.assertEqual(ac.pct(v, 0.5), 3)
        self.assertEqual(ac.pct(v, 0.99), 5)
        self.assertEqual(ac.pct([7], 0.99), 7)


class AnalyzeRun(unittest.TestCase):
    def test_analyze(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            write(d / 'game.log', '\n'.join([
                'noise line',
                wline('lamp', '1000.0', '2000.0', '99.5'),
                wline('small', '3000.0', '4000.0', '40.0', valid=0, reason='enemy', frames=10),
                '[area-check] skip bridge pass 1: no lamp found',
                '[area-check] finished',
            ]) + '\n')
            rows = frames('bb-probe.exe', 1000.0, 30, 10.0, 4.0)
            rows += [('bb-probe.exe', 500.0, 100.0, 50.0), ('bb-probe.exe', 2000.0, 100.0, 50.0),  # outside (end exclusive)
                     ('other.exe', 1005.0, 1000.0, 900.0)]  # another application
            rows += frames('BB-PROBE.EXE', 3000.0, 10, 10.0, 4.0)  # case-insensitive, only 10 frames
            pm_csv(d / 'presentmon.csv', rows)
            out = ac.analyze_run(d)
            self.assertTrue(out['finished'])
            self.assertEqual(out['skips'], [['bridge', '1', 'no lamp found']])
            self.assertEqual(len(out['windows']), 2)
            w = out['windows'][0]
            self.assertEqual((w['place'], w['pass'], w['valid'], w['reason']), ('lamp', 1, True, '-'))
            self.assertEqual(w['engine']['fps'], 99.5)
            p = w['presented']
            self.assertEqual(p['frames'], 30)
            self.assertAlmostEqual(p['fps'], 100.0)
            self.assertAlmostEqual(p['gpu_busy_ms'], 4.0)
            self.assertAlmostEqual(p['gpu_busy_pct'], 40.0)
            self.assertAlmostEqual(p['p50_ms'], 10.0)
            s = out['windows'][1]
            self.assertFalse(s['valid'])
            self.assertEqual(s['reason'], 'enemy')
            self.assertNotIn('presented', s)
            self.assertTrue((d / 'run.json').exists())
            self.assertEqual(json.loads((d / 'run.json').read_text(encoding='utf-8'))['finished'], True)

    def test_exactly_20_frames_not_presented_21_is(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            write(d / 'game.log', wline('a', '0.0', '100.0', '50.0') + '\n')
            pm_csv(d / 'presentmon.csv', frames('bb-probe.exe', 1.0, 20, 10.0, 1.0))
            self.assertNotIn('presented', ac.analyze_run(d)['windows'][0])
            pm_csv(d / 'presentmon.csv', frames('bb-probe.exe', 1.0, 21, 10.0, 1.0))
            self.assertIn('presented', ac.analyze_run(d)['windows'][0])

    def test_missing_files_and_unfinished(self):
        with tempfile.TemporaryDirectory() as td:
            out = ac.analyze_run(Path(td))
            self.assertEqual(out, {'finished': False, 'windows': [], 'skips': [], 'settles': []})

    def test_bad_csv_rows_ignored(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            write(d / 'game.log', wline('a', '0.0', '100.0', '50.0') + '\n')
            rows = frames('bb-probe.exe', 1.0, 25, 10.0, 1.0)
            rows.append(('bb-probe.exe', 'NA', 10.0, 1.0))
            rows.append(('bb-probe.exe', 5.5, 10.0, ''))  # empty GPU busy counts as 0
            pm_csv(d / 'presentmon.csv', rows)
            p = ac.analyze_run(d)['windows'][0]['presented']
            self.assertEqual(p['frames'], 26)


def make_run(session, name, variant, places, finished=True, extra_log=()):
    """places: list of (place, begin, fps, valid, reason). 30 frames of 1000/fps ms inside each window."""
    d = session / name
    d.mkdir()
    write(d / 'variant.json', json.dumps({'name': variant, 'env': {}}))
    log, rows = [], []
    for place, b, fps, valid, reason in places:
        log.append(wline(place, b, b + 1000.0, fps, valid=valid, reason=reason))
        rows += frames('bb-probe.exe', b, 30, 1000.0 / fps, 5.0)
    log += list(extra_log)
    if finished:
        log.append('[area-check] finished')
    write(d / 'game.log', '\n'.join(log) + '\n')
    pm_csv(d / 'presentmon.csv', rows)


class Report(unittest.TestCase):
    def test_report(self):
        with tempfile.TemporaryDirectory() as td:
            s = Path(td)
            A, B, C = 1000.0, 3000.0, 5000.0
            make_run(s, '01-base', 'base', [('alpha', A, 100.0, 1, '-'), ('beta', B, 50.0, 1, '-')])
            make_run(s, '02-fast', 'fast', [('alpha', A, 106.0, 1, '-'), ('beta', B, 60.0, 1, '-')])
            make_run(s, '03-fast', 'fast', [('alpha', A, 106.0, 1, '-'), ('beta', B, 60.0, 1, '-')])
            make_run(s, '04-base', 'base', [('alpha', A, 110.0, 1, '-'), ('beta', B, 50.0, 1, '-'),
                                            ('gamma', C, 30.0, 0, 'loading')],
                     extra_log=['[area-check] skip delta pass 1: no lamp'])
            make_run(s, 'warmup', 'base', [('alpha', A, 1.0, 0, 'warmupbad')])
            (s / 'notarun').mkdir()
            with contextlib.redirect_stdout(io.StringIO()):
                ac.report(s)
            text = (s / 'report.md').read_text(encoding='utf-8')
            rows = {l.split('|')[1].strip(): l for l in text.splitlines() if l.startswith('| ') and not l.startswith('| Place')}
            self.assertIn('Runs: base 2, fast 2', text)
            # alpha: base median 105 [100..110], fast 106; +1% is inside the base's 9.5% spread
            self.assertIn('105.0 [100.0..110.0]', rows['alpha'])
            self.assertIn('106.0 [106.0..106.0]', rows['alpha'])
            self.assertIn('+1.0% (noise)', rows['alpha'])
            # beta: base spread 0, +20% is real
            self.assertIn('+20.0%', rows['beta'])
            self.assertNotIn('(noise)', rows['beta'])
            self.assertIn('| 5.00 |', rows['beta'])  # GPU busy median
            # gamma: only an invalid window
            self.assertIn('no valid window', rows['gamma'])
            self.assertIn('fast vs base', text)
            # warmup ignored
            self.assertNotIn('warmupbad', text)
            self.assertNotIn('warmup', text)
            # left out
            self.assertIn('## Left out', text)
            self.assertIn('- 04-base: gamma window not counted (loading)', text)
            self.assertIn('- 04-base: delta skipped (no lamp)', text)
            self.assertNotIn('did not finish', text)
            res = json.loads((s / 'results.json').read_text(encoding='utf-8'))
            self.assertEqual(len(res['base|alpha']['fps']), 2)

    def test_no_left_out_section_when_clean_and_unfinished(self):
        with tempfile.TemporaryDirectory() as td:
            s = Path(td)
            make_run(s, '01-base', 'base', [('alpha', 1000.0, 100.0, 1, '-')])
            with contextlib.redirect_stdout(io.StringIO()):
                ac.report(s)
            self.assertNotIn('Left out', (s / 'report.md').read_text(encoding='utf-8'))
            make_run(s, '02-base', 'base', [('alpha', 1000.0, 100.0, 1, '-')], finished=False)
            with contextlib.redirect_stdout(io.StringIO()):
                ac.report(s)
            t = (s / 'report.md').read_text(encoding='utf-8')
            self.assertIn('- 02-base: the run did not finish', t)


if __name__ == '__main__':
    unittest.main()


class Waits(unittest.TestCase):
    def cool(self, cap, target, temps):
        now, left = [0.0], list(temps)

        def sleep(seconds):
            now[0] += seconds
        return ac.cool_down(cap, target, temp=lambda: left.pop(0) if len(left) > 1 else left[0],
                            clock=lambda: now[0], sleep=sleep)

    def test_cooldown_ends_at_the_first_runs_temperature(self):
        self.assertEqual(self.cool(90, 50, [60, 55, 50, 49]), 6)
        self.assertEqual(self.cool(90, 50, [50, 52, 50, 50]), 6)  # one cool reading is not enough

    def test_cooldown_cap(self):
        self.assertEqual(self.cool(90, 50, [60]), 90)
        self.assertEqual(self.cool(90, None, [40]), 90)  # nothing to go by
        self.assertEqual(self.cool(90, 50, [None]), 90)

    def test_settles_and_a_mixed_session(self):
        with tempfile.TemporaryDirectory() as folder:
            session = Path(folder)
            for name, settled in (('01-new', '[area-check] settled lamp in 4.2 s: quiet (3 compiles, 1.0 MB read, 2 new textures)\n'
                                             '[area-check] settled woods in 15.0 s: cap: files or textures still streamed in (0 x)\n'),
                                  ('02-old', '')):
                run = session / name
                run.mkdir()
                write(run / 'variant.json', json.dumps({'name': name[3:], 'env': {}}))
                write(run / 'game.log', settled + wline('lamp', 0, 1, 90) + '\n[area-check] finished\n')
            self.assertEqual(ac.analyze_run(session / '01-new')['settles'][0][:2], ['lamp', 4.2])
            with self.assertRaises(SystemExit) as refused:
                ac.report(session)
            self.assertIn('quiet: 01-new; fixed: 02-old', str(refused.exception))
            self.assertFalse((session / 'report.md').exists())
            with contextlib.redirect_stdout(io.StringIO()):
                ac.report(session, mixed_settle=True)
            text = (session / 'report.md').read_text(encoding='utf-8')
            self.assertIn('9.6 s median, 15.0 s longest; the whole settle at woods', text)
            self.assertIn('NOT the same settle on both sides (--mixed-settle): 02-old', text)

    def test_quiet_only_where_asked_and_known(self):
        a = argparse.Namespace(settle=15.0, window=20.0, passes=1)
        spec = lambda quiet, supported: ac.area_spec(a, [{'id': 'lamp'}], quiet, supported)
        self.assertEqual(spec(0, True), 'lamp,settle=15,window=20,passes=1,quiet=0')
        self.assertEqual(spec(True, True), 'lamp,settle=15,window=20,passes=1,quiet=3')
        self.assertEqual(spec(True, False), 'lamp,settle=15,window=20,passes=1')  # an older engine refuses the item
        with tempfile.TemporaryDirectory() as folder:
            probe = Path(folder) / 'engine' / 'out' / 'bb-probe.exe'
            probe.parent.mkdir(parents=True)
            probe.write_bytes(b'x[area-check] %s y settling %.0f s')
            self.assertFalse(ac.quiet_supported(Path(folder)))
            probe.write_bytes(b'x[area-check] %s y settled %s in %.1f s')
            self.assertTrue(ac.quiet_supported(Path(folder)))


class Bbhost(unittest.TestCase):
    def test_places_from_rules(self):
        ps = ac.load_places()
        self.assertEqual(len(ps), 16)  # 15 + save-spot (e54b74e0c)
        by = {p['id']: p for p in ps}
        self.assertEqual(ac.place_block(by['central-yharnam']), '18010000')
        self.assertEqual(ac.place_block(by['hunters-dream']), '15000000')
        v = ac.place_view(by['cleric-beast'])
        self.assertAlmostEqual(v[0], -154.847, places=2)
        self.assertIsNone(ac.place_view(by['moonside-lake']))

    def test_tour(self):
        ps = ac.pick_places('cleric-beast', ac.load_places())
        t = ac.bbhost_tour(ps, 15, 20)
        self.assertIn('travel 2412951 18010000 cleric-beast\n', t)
        self.assertIn('warp cleric-beast:view -154.847 -26.970 34.453 -2.3562 1.0\n', t)
        self.assertLess(t.index('mark cleric-beast:measure\n'), t.index('hold 20.0'))

    def test_windows_from_marks(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / 'clock.json').write_text(json.dumps({'epoch_s': 1000.0, 'qpc_ms': 50000.0}))
            mark = '[bbhost] plugin: mapval mark {}:{} {} 18010000 {} -27.021 34.453 yaw -2.356 hp 793 loading {}\n'
            log = (mark.format('cleric-beast', 'measure', 1010.0, -154.847, 0) +
                   mark.format('cleric-beast', 'measured', 1030.0, -154.847, 0) +
                   mark.format('cleric-beast', 'measure', 1100.0, -140.0, 0) +
                   mark.format('cleric-beast', 'measured', 1120.0, -140.0, 0))
            wins, skips, done = ac.bbhost_windows(log, d, ac.load_places())
            self.assertEqual(wins[0][2:6], (60000.0, 80000.0, True, '-'))
            self.assertEqual(wins[1][4:6], (False, 'not-at-view'))
            self.assertFalse(done)
