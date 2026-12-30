"""The QA harness itself (tools/qa.py, tools/smoke-coop.py, tools/qa_scenarios.json): layer choice from
touched paths, ctest parsing, ordered per-role log expects, the crash-line scan and the scenario rows."""
import importlib.util
import json
import re
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock
from pathlib import Path

sys.dont_write_bytecode = True  # no __pycache__ beside the repo's tools/
TOOLS = Path(__file__).resolve().parents[2] / 'tools'
sys.path.insert(0, str(TOOLS))  # the tools import each other (artifacts.py)


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, TOOLS / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


qa = load('qa', 'qa.py')
coop = load('smoke_coop', 'smoke-coop.py')
smoke = load('smoke_game', 'smoke-game.py')
import qa_covers  # noqa: E402
import smoke_common  # noqa: E402


class LayerChoice(unittest.TestCase):
    def test_party_change_needs_native_and_coop_only(self):
        self.assertEqual(qa.layers_for(['engine/gpu/shim/party/party_b2.cpp']), ['native', 'coop'])
        self.assertEqual(qa.layers_for(['engine/gpu/shim/net/party_link.cpp']), ['native', 'coop'])

    def test_other_engine_change_needs_the_solo_smoke(self):
        self.assertEqual(qa.layers_for(['engine/gpu/shim/bbgpu.cpp']), ['native', 'smoke'])
        self.assertEqual(qa.layers_for(['engine/src/probe.c']), ['native', 'smoke'])
        self.assertEqual(qa.layers_for(['engine/start/party.cpp']), ['native', 'smoke'])

    def test_tests_launcher_scripts_docs(self):
        self.assertEqual(qa.layers_for(['engine/tests/test_lamp_travel.cpp']), ['native'])
        self.assertEqual(qa.layers_for(['engine/gpu/cmake/SeamlessTests.cmake']), ['native'])
        self.assertEqual(qa.layers_for(['launcher/windows/BloodborneLauncher/Views/SeamlessPage.cs']), ['launcher'])
        self.assertEqual(qa.layers_for(['engine/scripts/patches.py', 'engine/tests/test_content.py']), ['python'])
        self.assertEqual(qa.layers_for(['tools/package-seamless.ps1']), ['smoke'])
        for name in ('smoke-game.py', 'smoke-coop.py', 'smoke_common.py', 'qa.py', 'qa_scenarios.json'):
            self.assertEqual(qa.layers_for(['tools/' + name]), ['python'], name)
        self.assertEqual(qa.layers_for(['engine/docs/party/items.md', 'README.md']), [])

    def test_either_side_of_a_world_needs_a_world(self):
        self.assertEqual(qa.layers_for(['tools/randomizer/generate.py']), ['python', 'generator', 'world'])
        self.assertEqual(qa.layers_for(['tools/randomizer/tests/test_randomizer.py']), ['python', 'generator', 'world'])
        for name in ('BloodborneLauncher/Core/Randomizer.cs', 'BloodborneLauncher/Core/WorldCode.cs',
                     'BloodborneLauncher/Core/Paths.cs', 'BloodborneLauncher/Views/RandomizerPage.cs',
                     'SeamlessTests/RandomizerTests.cs', 'SeamlessTests/Program.cs'):
            self.assertEqual(qa.layers_for(['launcher/windows/' + name]), ['python', 'launcher', 'world'], name)
        self.assertEqual(qa.layers_for(['launcher/windows/BloodborneLauncher/Core/WorldSaves.cs']), ['launcher'])

    def test_a_merge_makes_a_world_from_the_tree(self):
        self.assertEqual(qa.LEVELS['merge'], ['native', 'python', 'tools', 'worker', 'relay', 'launcher', 'world'])
        self.assertIn('generator', qa.LEVELS['release'])
        self.assertIn('world', qa.LEVELS['release'])

    def test_every_suite_runs_at_merge_and_release(self):
        for layer in ('tools', 'worker', 'relay'):
            self.assertIn(layer, qa.LEVELS['merge'])
            self.assertIn(layer, qa.LEVELS['release'])
        self.assertEqual(set(qa.LEVELS['release']), set(qa.LAYERS))

    def test_tool_suites_by_path(self):
        self.assertEqual(qa.layers_for(['tools/online-worker/src/index.js']), ['worker'])
        self.assertEqual(qa.layers_for(['tools/relay-server/relay.js']), ['relay'])
        for name in ('tools/area_check.py', 'tools/test_area_check.py', 'tools/catalog_intake.py',
                     'tools/merger/merge_param.py', 'tools/merger/tests/test_merger.py'):
            self.assertEqual(qa.layers_for([name]), ['tools'], name)
        self.assertEqual(qa.layers_for(['engine/gpu/shim/area_check_rules.h']), ['native', 'tools', 'smoke'])
        for name in qa.TOOLS_TESTS:
            self.assertTrue((TOOLS.parent / name).exists(), name)

    def test_layers_come_in_run_order(self):
        layers = qa.layers_for(['launcher/x.cs', 'engine/gpu/shim/party/x.cpp', 'engine/scripts/x.py'])
        self.assertEqual(layers, ['native', 'python', 'launcher', 'coop'])


class World(unittest.TestCase):
    """The generator (tools/randomizer) and the launcher (Core/Randomizer.cs) agree on a world's folder and on the
    generator's major, read from both sources: no game files needed (the `world` layer makes a real one)."""
    LAUNCHER = TOOLS.parent / 'launcher' / 'windows' / 'BloodborneLauncher' / 'Core' / 'Randomizer.cs'

    def generator(self, expression):
        import subprocess
        out = subprocess.run([sys.executable, '-I', '-B', '-c',
                              f'import sys; sys.path.insert(0, sys.argv[1]); import generate, seedcode; print({expression})',
                              str(qa.GENERATOR)], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr[-400:])
        return out.stdout.strip()

    def test_the_launcher_knows_the_folder_the_generator_writes(self):
        source = self.LAUNCHER.read_text(encoding='utf-8')
        pattern = re.search(r'Regex WorldName = new\(@"([^"]+)"', source)
        self.assertIsNotNone(pattern, 'Randomizer.cs: no WorldName pattern')
        for code in ('R2-0M000-01G74-ZY', 'R2' + '-AD2XE' * 60):
            name = self.generator(f'generate.folder_name({code!r}, "227291f8" + "0" * 56)')
            self.assertRegex(name, pattern.group(1), 'the launcher would not list this folder as a world')

    def test_one_generator_major(self):
        major = re.search(r'const int GeneratorMajor = (\d+);', self.LAUNCHER.read_text(encoding='utf-8'))
        self.assertIsNotNone(major, 'Randomizer.cs: no GeneratorMajor')
        self.assertEqual(self.generator('seedcode.GENERATOR_MAJOR'), major.group(1))

    def test_a_package_made_from_another_generator_is_named(self):
        tree = {'randomizer.py': b'a', 'generate.py': b'b'}
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            for name, data in {'randomizer.py': b'a', 'generate.py': b'old', 'stamp.py': b'c', '_x.py': b'd'}.items():
                (Path(folder) / name).write_bytes(data)
            self.assertEqual(qa.generator_difference(folder, tree), 'changed generate.py; extra stamp.py')
            (Path(folder) / 'generate.py').write_bytes(b'b')
            (Path(folder) / 'stamp.py').unlink()
            self.assertEqual(qa.generator_difference(folder, tree), '')
        self.assertIn('randomizer.py', qa.generator_modules())
        self.assertFalse([n for n in qa.generator_modules() if n.startswith(('_', 'test_'))])


class Pytest(unittest.TestCase):
    def test_counts(self):
        out = 'x\nFAILED tests/test_a.py::test_b - AssertionError\n3 failed, 150 passed, 19 skipped, 2 warnings, 16 errors in 33.62s\n'
        self.assertEqual(qa.parse_pytest(out), (True, '188 tests: 150 passed, 3 failed, 16 errors, 19 skipped'))
        self.assertEqual(qa.parse_pytest('===== 70 passed in 92.23s (0:01:32) =====\n'), (True, '70 tests: 70 passed'))

    def test_nothing_ran(self):
        self.assertEqual(qa.parse_pytest('no tests ran in 0.01s\n'), (True, '0 tests: none ran'))
        self.assertEqual(qa.parse_pytest('No module named pytest'), (False, 'no pytest summary'))


class Ctest(unittest.TestCase):
    def test_all_passed(self):
        self.assertEqual(qa.parse_ctest('...\n100% tests passed out of 65\n'), (True, 'ctest 65/65'))

    def test_failures_are_named(self):
        out = ('96% tests passed, 2 tests failed out of 65\n\nThe following tests FAILED:\n'
               '\t  4 - party-link-test (Failed)\n\t 12 - map-page-test (Timeout)\n')
        self.assertEqual(qa.parse_ctest(out), (True, 'ctest 63/65: party-link-test, map-page-test'))

    def test_no_summary(self):
        self.assertEqual(qa.parse_ctest('ninja: error: loading build.ninja'), (False, 'no ctest summary'))


class Expects(unittest.TestCase):
    LOGS = {'host': 'cooperators 0 -> 1\ncooperators 1 -> 0\ncooperators 0 -> 1\n',
            'guest': 'guest_leave: Party > Leave pressed\nguest_rejoin: Party > Rejoin pressed\n'}

    def test_in_order_per_role(self):
        rows = coop.check_expects([('host', 'cooperators 0 -> 1'), ('guest', 'Leave pressed'),
                                   ('host', 'cooperators 1 -> 0'), ('host', 'cooperators 0 -> 1')], self.LOGS)
        self.assertTrue(all(r['passed'] for r in rows))
        self.assertEqual(rows[1]['line'], 'guest_leave: Party > Leave pressed')

    def test_a_line_is_not_matched_twice(self):
        rows = coop.check_expects([('host', 'cooperators 0 -> 1')] * 3, self.LOGS)
        self.assertEqual([r['passed'] for r in rows], [True, True, False])

    def test_order_matters_within_a_role(self):
        rows = coop.check_expects([('guest', 'Rejoin pressed'), ('guest', 'Leave pressed')], self.LOGS)
        self.assertEqual([r['passed'] for r in rows], [True, False])

    def test_missing_role_log(self):
        self.assertFalse(coop.check_expects([('guest', 'x')], {'host': 'x'})[0]['passed'])

    def test_forbid_per_role_and_any(self):
        rows = coop.check_forbids([('guest', 'cooperators'), ('host', 'cooperators 1 -> 0'), ('any', 'Rejoin')],
                                  self.LOGS)
        self.assertEqual([r['passed'] for r in rows], [True, False, False])
        self.assertEqual(rows[1]['line'], 'cooperators 1 -> 0')
        self.assertEqual(rows[2]['line'], 'guest_rejoin: Party > Rejoin pressed')

    def test_expect_argument(self):
        self.assertEqual(coop.parse_expect('host:a:b'), ('host', 'a:b'))
        self.assertEqual(coop.parse_expect('guest2:x'), ('guest2', 'x'))
        with self.assertRaises(Exception):
            coop.parse_expect('spectator:x')


class Party(unittest.TestCase):
    def status(self, *remote):
        return {'state': 'joined', 'members': [{'local': True, 'connected': True, 'in_world': True}] +
                [{'connected': True, 'in_world': w} for w in remote]}

    def test_host_waits_for_every_guest(self):
        self.assertTrue(coop.joined(self.status(True, True), 2))
        self.assertFalse(coop.joined(self.status(True, False), 2))
        self.assertTrue(coop.joined(self.status(True, False)))
        self.assertFalse(coop.joined({'state': 'hosting', 'members': []}))

    def test_a_read_during_the_games_write_does_not_end_the_session(self):
        with tempfile.TemporaryDirectory() as folder:
            path, now = Path(folder) / 'party_status.json', [0.0]
            status = coop.StatusFile(path, clock=lambda: now[0])
            self.assertEqual(status.read(), {})
            path.write_text(json.dumps(self.status(True)))
            self.assertTrue(coop.joined(status.read()))
            path.write_text('')
            now[0] = 1.0
            self.assertTrue(coop.joined(status.read()))
            now[0] = 3.5
            self.assertFalse(coop.joined(status.read()))

    def test_guest_roles(self):
        self.assertEqual(coop.guest_roles(1), ['guest'])
        self.assertEqual(coop.guest_roles(3), ['guest', 'guest2', 'guest3'])
        self.assertTrue(set(coop.guest_roles(4)) < set(coop.ROLES))


class CrashLines(unittest.TestCase):
    def test_engine_faults_fail(self):
        for line in ['Guest fault (signal 11) at guest offset 0xebc0cb, address 0x28',
                     'uncaught C++ exception: std::bad_alloc',
                     'vkQueueSubmit: VK_ERROR_DEVICE_LOST', 'STOP: guest raised debug exception code=0x1',
                     'Party: Session lost', '[WATCHDOG] Boot stalled for 20 s']:
            self.assertTrue(re.search(coop.CRASH_RX, line), line)
            self.assertTrue(re.search(qa.CRASH_RX, line), line)
            self.assertTrue(coop.CRASH_BYTES_RX.search(b'x\n' + line.encode() + b'\n'), line)  # the live early stop

    def test_benign_lines_pass(self):
        for line in ["[coop] Party: host gone: waiting for it to come back (its crash restart) up to 180 s",
                     'Crash reports: another module replaced the unhandled exception filter (an overlay?); set again',
                     'BB_LOG_CXX_EXCEPTIONS=1', 'C++ exception, thread 4242:']:
            self.assertIsNone(re.search(coop.CRASH_RX, line), line)
            self.assertIsNone(re.search(qa.CRASH_RX, line), line)


class SmokeVerdict(unittest.TestCase):
    """When a smoke run may end: never before everything is proven and the tail is over; a failure ends it early."""
    BOOT = f'{smoke.HEADLESS}; x\n{smoke.MUTED}\n'
    ARRIVED = f'[coop] Party: {smoke.ARRIVED[0]} world up\n'

    def test_ends_after_the_tail(self):
        v = smoke.Verdict(True)
        self.assertIsNone(v.step(self.BOOT, True, 10))
        self.assertIsNone(v.step(self.ARRIVED, True, 50))
        self.assertIsNone(v.step('', True, 50 + smoke.TAIL_SECONDS - 0.1))
        self.assertIn('everything proven', v.step('', True, 50 + smoke.TAIL_SECONDS))

    def test_every_proof_is_needed(self):
        for text, ready in ((self.BOOT, True), (self.ARRIVED, True), (self.BOOT + self.ARRIVED, False)):
            v = smoke.Verdict(True)
            v.step(text, ready, 0)
            self.assertIsNone(v.step('', ready, 1000), (text, ready))

    def test_a_crash_in_the_tail_fails(self):
        v = smoke.Verdict(True)
        v.step(self.BOOT + self.ARRIVED, True, 50)
        self.assertIsNone(v.step('Guest fault (signal 11) at guest offset 0x1\n', True, 60))
        self.assertIn('failed: Guest fault', v.step('', True, 65))
        self.assertEqual(len(v.crashes), 1)

    def test_a_script_that_gave_up_fails(self):
        v = smoke.Verdict(True)
        v.step(self.BOOT + 'newgame: GAVE UP; x\n' + self.ARRIVED, True, 50)
        self.assertFalse(v.progressed)
        self.assertIn('failed', v.step('', True, 55))

    def test_a_soak_and_a_plain_run_take_their_whole_time(self):
        for v in (smoke.Verdict(True, soak=True), smoke.Verdict(False)):
            v.step(self.BOOT + self.ARRIVED, True, 0)
            self.assertIsNone(v.step('', True, 10000))


class WarmCache(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.out, self.game, self.mods = self.root / 'out', self.root / 'game', self.root / 'mods'
        for path, text in ((self.out / 'bb-start.exe', 'a'), (self.out / 'bb-probe.exe', 'b'),
                           (self.game / 'eboot.bin', 'c'), (self.mods / 'm' / 'x.dcx', 'd')):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)

    def key(self, mods=None):
        return smoke_common.warm_key(self.out, self.out / 'bb-probe.exe', self.game, mods)

    def test_another_engine_game_or_mod_is_another_entry(self):
        keys = [self.key(), self.key(self.mods)]
        (self.mods / 'm' / 'x.dcx').write_text('dd')
        keys.append(self.key(self.mods))
        (self.out / 'bb-probe.exe').write_text('B')
        keys.append(self.key())
        (self.out / 'bb-start.exe').write_text('A')
        keys.append(self.key())
        (self.game / 'eboot.bin').write_text('cc')
        keys.append(self.key())
        self.assertEqual(len(set(keys)), len(keys))
        self.assertEqual(self.key(), keys[-1])

    def test_kept_parts_seed_the_next_run_as_copies(self):
        entry, first, second = self.root / 'warm' / 'k', self.root / 'run1', self.root / 'run2'
        (first / 'engine-assets').mkdir(parents=True)
        (first / 'engine-assets' / 'a.gfx').write_text('menu')
        (first / 'user').mkdir()
        (first / 'user' / 'party_tables.txt').write_text('tables')
        second.mkdir()
        self.assertEqual(smoke_common.warm_seed(entry, second), [])
        self.assertEqual(smoke_common.warm_keep(entry, first, ['engine-assets', 'party_tables.txt', 'cache']),
                         ['engine-assets', 'party_tables.txt'])
        self.assertEqual(smoke_common.warm_seed(entry, second), ['engine-assets', 'party_tables.txt'])
        (second / 'engine-assets' / 'a.gfx').write_text('changed')
        self.assertEqual((entry / 'engine-assets' / 'a.gfx').read_text(), 'menu')
        self.assertEqual(smoke_common.warm_seed(entry, second), [])  # what a run has stays
        self.assertFalse(list(self.root.rglob('*.part')))

    def test_old_entries_go(self):
        import os
        for i in range(smoke_common.KEEP + 2):
            (self.root / 'warm' / f'{i}').mkdir(parents=True)
            os.utime(self.root / 'warm' / f'{i}', (i + 1, i + 1))
        (self.root / 'user').mkdir()
        (self.root / 'user' / 'party_tables.txt').write_text('t')
        smoke_common.warm_keep(self.root / 'warm' / '1', self.root, ['party_tables.txt'])
        left = {p.name for p in (self.root / 'warm').iterdir()}
        self.assertEqual(len(left), smoke_common.KEEP)
        self.assertIn('1', left)

    def test_a_game_that_exited_but_stays_listed_is_named(self):
        lines = smoke_common.stuck_games(listed=lambda: [(7, 11226), (8, 9000)], alive=lambda pid: pid == 8,
                                          wait=lambda _: None)
        leaving = iter([[(7, 11226)], [(7, 11226)], []])
        self.assertEqual(smoke_common.stuck_games(lambda: next(leaving), lambda pid: False, lambda _: None), [])
        self.assertEqual(len(lines), 1)
        self.assertIn('pid 7', lines[0])
        self.assertIn('11.0 GB', lines[0])

    def test_a_log_is_followed_by_whole_lines(self):
        log = self.root / 'session.log'
        follow = smoke_common.LogFollower(log)
        self.assertEqual(follow.poll(), '')
        log.write_bytes(b'one\nVK_ERR')
        self.assertEqual(follow.poll(), 'one\n')
        with log.open('ab') as f:
            f.write(b'OR_DEVICE_LOST\n')
        self.assertEqual(follow.poll(), 'VK_ERROR_DEVICE_LOST\n')


class JoinGate(unittest.TestCase):
    """The guests get the host's code once the host is in its world."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.code, self.join, self.status = (self.root / n for n in ('host-code.txt', 'join-code.txt', 's.json'))
        self.gate = coop.JoinGate(self.code, self.join, self.status)

    def host(self, in_world):
        self.status.write_text(json.dumps({'members': [{'local': True, 'in_world': in_world}]}))

    def test_waits_for_the_hosts_world(self):
        self.assertFalse(self.gate.poll())
        self.code.write_text('internet=X')
        self.assertFalse(self.gate.poll())
        self.host(False)
        self.assertFalse(self.gate.poll())
        self.host(True)
        self.assertTrue(self.gate.poll())
        self.assertEqual(self.join.read_text(), 'internet=X')

    def test_a_host_that_never_arrives_is_not_waited_for_for_ever(self):
        self.code.write_text('internet=X')
        self.assertFalse(self.gate.poll())
        self.gate.seen_at -= coop.JOIN_AFTER
        self.assertTrue(self.gate.poll())


class Covers(unittest.TestCase):
    """What a release or a change may leave out: only what nothing changed for, never on doubt."""
    ROWS = {'join': {'about': 'a', 'covers': ['engine/gpu/shim/party/*'], 'expect': []},
            'deaths': {'about': 'b', 'covers': ['@session'], 'host': 'host_die@20'},
            'relaykill': {'about': 'c', 'covers': ['@relay']},
            'new': {'about': 'd'},
            'five': {'about': 'e', 'by_hand': 'memory'}}

    def pick(self, paths, reference='v1', before=None, everything=False):
        return qa_covers.pick_rows(self.ROWS, paths, reference, self.ROWS if before is None else before, everything)

    def test_only_a_covered_change_runs_a_row(self):
        run, skipped = self.pick(['README.md', 'engine/gpu/shim/party/party_b2.cpp'])
        self.assertEqual(run['deaths'], 'engine/gpu/shim/party/party_b2.cpp')
        self.assertEqual(skipped, {'relaykill': 'unchanged since v1', 'five': 'by hand only (memory)'})
        self.assertIn('relaykill', self.pick(['tools/relay-server/relay.js'])[0])
        self.assertNotIn('relaykill', self.pick(['tools/relay-server/DEPLOY.md', 'tools/relay-server/test/relay.test.js'])[0])

    def test_co_op_code_no_row_names_runs_the_broad_rows(self):
        run, skipped = self.pick(['engine/gpu/shim/party/coop_hooks.cpp', 'engine/gpu/shim/net/party_rudp.cpp'])
        self.assertEqual(run['deaths'], "engine/gpu/shim/party/coop_hooks.cpp is in no row's covers (2 such files)")
        self.assertIn('relaykill', skipped)
        self.assertIn('deaths', self.pick(['engine/gpu/shim/party/notes.md'])[1])

    def test_join_and_a_row_without_covers_always_run(self):
        run, _ = self.pick([])
        self.assertEqual(run, {'join': 'always', 'new': 'names no covers'})

    def test_no_reference_or_all_runs_every_row_but_the_by_hand_ones(self):
        for run, skipped in (self.pick([], reference=None), self.pick([], everything=True)):
            self.assertEqual(set(run), set(self.ROWS) - {'five'})
            self.assertEqual(set(skipped), {'five'})

    def test_a_changed_row_runs_a_reworded_one_does_not(self):
        before = dict(self.ROWS, deaths=dict(self.ROWS['deaths'], host='host_die@10'),
                      relaykill={'about': 'other words'})
        self.assertEqual(set(self.pick([], before=before)[0]), {'join', 'new', 'deaths'})
        self.assertEqual(self.pick([], before={})[0]['relaykill'], 'the row changed since v1')
        run, _ = qa_covers.pick_rows(self.ROWS, [], 'v1', None)  # the reference has no readable row file
        self.assertIn('relaykill', run)

    def test_patterns(self):
        self.assertTrue(qa_covers.matches('a/b/party_b2_ops.h', 'a/b/party_b2*'))
        self.assertFalse(qa_covers.matches('a/b/c/x.h', 'a/b/*'))
        self.assertTrue(qa_covers.matches('a/b/c/x.h', 'a/**'))
        self.assertFalse(qa_covers.matches('a/bxh', 'a/b.h'))

    def test_slow_layers(self):
        left_out = lambda paths, **kw: set(qa_covers.pick_layers(qa.LAYERS, paths, kw.pop('ref', 'v1'), **kw))
        self.assertEqual(left_out(['README.md']), {'gpu', 'generator', 'world', 'worker'})
        self.assertEqual(left_out(['tools/randomizer/generate.py']), {'gpu', 'worker'})
        self.assertEqual(left_out(['engine/gpu/shadps4/video_core/x.cpp']), {'generator', 'world', 'worker'})
        self.assertNotIn('world', left_out(['README.md'], package=True))
        self.assertEqual(left_out(['README.md'], everything=True), set())
        self.assertEqual(left_out(['README.md'], ref=None), set())
        self.assertEqual(set(qa_covers.pick_layers(['worker'], [], 'v1')), {'worker'})

    def test_release_tag(self):
        ids = {'HEAD': 'c3', 'v3^{commit}': 'c3', 'v2^{commit}': 'c2'}

        def git(*args):
            return ids[args[-1]] + '\n' if args[0] == 'rev-parse' else tags
        tags = 'v3\nv2\n'
        self.assertEqual(qa_covers.release_tag(git), 'v2')  # a tag on HEAD compares with the release before
        tags = 'v2\n'
        self.assertEqual(qa_covers.release_tag(git), 'v2')
        ids['v2.1-beta.1^{commit}'] = 'c2b'
        tags = 'v2.1-beta.1\nv2\n'
        self.assertEqual(qa_covers.release_tag(git), 'v2')  # a beta is no reference
        tags = ''
        self.assertIsNone(qa_covers.release_tag(git))

    def test_the_real_rows_name_code_that_exists(self):
        rows = json.loads((TOOLS / 'qa_scenarios.json').read_text(encoding='utf-8'))
        root = TOOLS.parent
        for name, row in rows.items():
            self.assertTrue(row.get('covers') or row.get('by_hand'), name)
            for pattern in qa_covers.expand(row.get('covers', [])):
                self.assertTrue(list(root.glob(pattern)), f'{name}: {pattern} names no file')
        for layer, covers in qa_covers.LAYER_COVERS.items():
            for pattern in covers:
                self.assertTrue(next(root.glob(pattern + '/*' if pattern.endswith('**') else pattern), None), f'{layer}: {pattern}')


class KilledGame(unittest.TestCase):
    """A row's "kill": the killed game is out of the run, and the others keep their own names."""

    class Child:
        def __init__(self, code=None):
            self.code = code

        def poll(self):
            return self.code

    def run_of_three(self):
        games = {seed: self.Child() for seed in ('host', 'guest', 'guest2')}
        return games, list(games.values())

    def test_its_line_in_the_other_games_log_is_the_moment(self):
        kills = {'host': ['guest', 'outage over']}
        self.assertEqual(coop.due_kills(kills, {'host': 'outage over', 'guest': 'outage'}), [])
        self.assertEqual(coop.due_kills(kills, {'host': '', 'guest': 'Party: outage over: survived'}), ['host'])

    def test_a_killed_game_does_not_end_the_run(self):
        games, children = self.run_of_three()
        killed = coop.take_game(games, children, 'host')
        killed.code = 1
        self.assertEqual(coop.exited_games(games), [])
        self.assertEqual(children, [games['guest'], games['guest2']])

    def test_a_game_that_exits_after_a_kill_is_named_right(self):
        games, children = self.run_of_three()
        coop.take_game(games, children, 'host').code = 1
        children[1].code = 3
        self.assertEqual(coop.exited_games(games), ['guest2'])


class SideBySide(unittest.TestCase):
    """What qa.py runs at the same time, and what must have the PC to itself."""

    def spans(self, layers, native='PASS', left_out=()):
        run = qa.Run(types.SimpleNamespace(label='t', level='release', only=None))
        run.left_out = dict(left_out)
        times, lock = {}, threading.Lock()

        def layer(name):
            def body():
                with lock:
                    times[name] = [time.monotonic(), None]
                time.sleep(0.05)
                if name == 'native':
                    run.cpu_free.set()
                    time.sleep(0.05)  # its gpu tests
                times[name][1] = time.monotonic()
                run.results[name] = {'status': native if name == 'native' else 'PASS', 'summary': '', 'seconds': 0}
                return True
            return body
        with tempfile.TemporaryDirectory() as folder, mock.patch('builtins.print'):
            run.dir = Path(folder)
            for name in qa.LAYERS:
                setattr(run, name, layer(name))
            run.report = lambda *a: None
            self.assertEqual(run.execute(layers), native == 'PASS')
        return times, run.results

    def overlap(self, times, a, b):
        return times[a][0] < times[b][1] and times[b][0] < times[a][1]

    def test_release(self):
        times, _ = self.spans(list(qa.LAYERS))
        self.assertEqual(set(times), set(qa.LAYERS))
        for alone in ('build', 'python', 'generator', 'smoke', 'coop'):
            for other in set(qa.LAYERS) - {alone}:
                self.assertFalse(self.overlap(times, alone, other), (alone, other))
        self.assertTrue(self.overlap(times, 'native', 'launcher'))
        self.assertTrue(self.overlap(times, 'tools', 'worker'))
        self.assertFalse(self.overlap(times, 'launcher', 'world'))  # one build output

    def test_an_unchanged_layer_is_left_out_without_failing(self):
        times, results = self.spans(['worker', 'generator'], left_out={'generator': 'unchanged since v1'})
        self.assertEqual(set(times), {'worker'})
        self.assertEqual(results['generator']['status'], 'UNCHANGED')

    def test_no_native_layer_holds_nothing_up(self):
        times, _ = self.spans(['worker', 'tools', 'world'])
        self.assertEqual(set(times), {'worker', 'tools', 'world'})

    def test_no_game_after_a_native_failure(self):
        times, results = self.spans(['native', 'python', 'smoke', 'coop'], native='FAIL')
        self.assertEqual(set(times), {'native', 'python'})
        self.assertEqual(results['smoke']['status'], 'SKIP')


class FailureNote(unittest.TestCase):
    """What an agent reads on a failure instead of two ~450 KB session logs."""
    LOGS = {'host': '[coop] Party: [1] cooperators 0 -> 1\n[coop] Net: send -> x\n',
            'guest': ('[coop] Party: [1] guest_leave: Party > Leave pressed\n[coop] Party perf: tick 1 ms\n'
                      '[coop] Net: recv <- y\n[coop] Party: [2] left the session\n')}

    def note(self, expects, logs=None, crashes=None, joined=60):
        logs = logs or self.LOGS
        return coop.failure_note(coop.check_expects(expects, logs), logs, crashes or {}, joined, {})

    def test_missing_line_after_the_last_match(self):
        note = self.note([('host', 'cooperators 0 -> 1'), ('guest', 'Leave pressed'), ('guest', 'Rejoin pressed')])
        self.assertEqual(note[0], '== guest')
        self.assertIn('  missing: Rejoin pressed', note)
        self.assertIn('  last match: [coop] Party: [1] guest_leave: Party > Leave pressed', note)
        # Only party lines after the match: no net trace, no perf table, nothing already matched.
        self.assertEqual(note[-1], '    [coop] Party: [2] left the session')
        self.assertFalse(any('Net:' in l or 'perf' in l or 'host' in l for l in note))

    def test_a_passing_role_stays_out(self):
        self.assertEqual(self.note([('host', 'cooperators 0 -> 1')]), [])

    def test_crash_lines_and_short_join(self):
        logs = dict(self.LOGS, host=self.LOGS['host'] + 'uncaught C++ exception: std::bad_alloc\n')
        note = self.note([('host', 'cooperators')], logs, {'host': 1}, joined=4)
        self.assertEqual(note[0], 'joined only 4 s (needs 15)')
        self.assertIn('== host (1 crash lines)', note)
        self.assertIn('  crash: uncaught C++ exception: std::bad_alloc', note)
        self.assertIn('== guest', note)  # a short join shows every role's party lines

    def test_empty_log_shows_the_harness(self):
        rows = coop.check_expects([('guest', 'x')], {'host': '', 'guest': ''})
        note = coop.failure_note(rows, {'guest': ''}, {}, 60, {'guest': 'a\nThe host did not publish a code.\n'})
        self.assertEqual(note[-1], '  The host did not publish a code.')

    def test_repeats_collapse(self):
        lines = ['[coop] Party: [13:16:50.741] roster: A', 'x', '[coop] Party: [13:16:55.002] roster: A', 'y', 'y', 'z']
        self.assertEqual(coop.last_distinct(lines, 3), ['[coop] Party: roster: A (x2)', 'y (x2)', 'z'])
        self.assertEqual(coop.last_distinct(lines, 2), ['y (x2)', 'z'])

    def test_how_the_run_ended_comes_first(self):
        rows = coop.check_expects([('host', 'nope')], self.LOGS)
        self.assertEqual(coop.failure_note(rows, self.LOGS, {}, 60, {}, 'the deadline')[0], 'run ended: the deadline')

    def test_qa_pick_caps_lines(self):
        self.assertEqual(qa.pick('FAIL: a\nok\nFAIL: b\nFAIL: c\n', '^FAIL', 2), ['FAIL: a', 'FAIL: b'])


class Scenarios(unittest.TestCase):
    def test_rows_are_well_formed(self):
        rows = json.loads((TOOLS / 'qa_scenarios.json').read_text(encoding='utf-8'))
        self.assertTrue({'join', 'core'} <= set(rows))
        for name, row in rows.items():
            self.assertTrue(row.get('about'), name)
            self.assertTrue(row['expect'], name)
            roles = ['host'] + coop.guest_roles(row.get('guests', 1))
            for role, pattern, *flags in row['expect']:
                self.assertIn(role, roles, name)
                self.assertLessEqual(set(flags), {'anywhere'}, name)
                re.compile(pattern)
            for role, pattern in row.get('forbid', []):
                self.assertIn(role, roles + ['any'], name)
                re.compile(pattern)
            for role in roles:
                self.assertIsInstance(row.get(role, ''), str)
                self.assertIsInstance(row.get(role + '_env', {}), dict)



if __name__ == '__main__':
    unittest.main()
