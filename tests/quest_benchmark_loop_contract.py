#!/usr/bin/env python3
"""Matrix summaries must remain downstream of sealed native run evidence."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import quest_benchmark_loop as matrix
import quest_matrix_rows as matrix_rows
import quest_profile_collection_contract as fixtures
from quest_process_control import CommandOutcome, GroupRetirementError


class QuestBenchmarkLoopContract(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.QuestProfileCollectionContract()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.apk = self.fixture.fixture.base / 'candidate.apk'
        self.apk.write_bytes(b'offline matrix fixture')
        # No test in this module may reach a native child. Individual probes
        # replace the typed host seam, rather than the old subprocess.run API.
        self.enterContext(patch.object(matrix, 'run_bounded',
            return_value=CommandOutcome(0, 'exited', .01)))
        self.enterContext(patch.object(matrix.subprocess, 'Popen',
            side_effect=AssertionError('matrix contract attempted a native launch')))

    def prepare(self):
        root = self.fixture.prepare()
        fixtures.collector.collect(root)
        return root

    def test_alternating_sweeps_keep_cases_and_reverse_position(self):
        scales, details = ['native', '0.75', 'native'], ['high', 'low', 'high']
        first = matrix.ordered_cases(scales, details, 0, True)
        second = matrix.ordered_cases(scales, details, 1, True)
        self.assertEqual(first, [('native', 'high', 'native'), ('native', 'low', 'native'),
                                 ('0.75', 'high', 'native'), ('0.75', 'low', 'native')])
        self.assertEqual(second, first[::-1])
        self.assertEqual(matrix.ordered_cases(scales, details, 2, True), first)
        self.assertEqual(matrix.ordered_cases(scales, details, 1, False), first)
        self.assertEqual(scales, ['native', '0.75', 'native'])

    def test_scene_sweep_retains_fixed_output_and_alternates(self):
        cases = matrix.ordered_cases(['native'], ['high'], 0, True, ['native', '0.75'])
        self.assertEqual(cases, [('native', 'high', 'native'), ('native', 'high', '0.75')])
        self.assertEqual(matrix.ordered_cases(['native'], ['high'], 1, True,
                                             ['native', '0.75']), cases[::-1])

    def test_build_pairs_reverse_without_losing_identity(self):
        candidate, control = Path('new.apk'), Path('old.apk')
        first = matrix.ordered_builds(candidate, control, 0)
        self.assertEqual(first, [('candidate', candidate), ('control', control)])
        self.assertEqual(matrix.ordered_builds(candidate, control, 1), first[::-1])
        self.assertEqual(matrix.ordered_builds(candidate, None, 1), [('candidate', candidate)])

    def test_paired_runner_pins_each_build_and_reverses_launch_order(self):
        root = self.fixture.fixture.base
        candidate, control = root / 'new.apk', root / 'old.apk'
        candidate.write_bytes(b'candidate')
        control.write_bytes(b'control')
        observed = []
        def launch(*args, **kwargs):
            env = kwargs['env']
            self.assertEqual(env['MDOJO_QUEST_SKIP_BUILD'], '1')
            observed.append(Path(env['MDOJO_QUEST_TEST_APK']))
            self.assertEqual(kwargs['seconds'], 180)
            self.assertEqual(kwargs['grace_seconds'], 5)
            self.assertEqual(len(kwargs['stop_files']), 3)
            return CommandOutcome(0, 'exited', .01)
        def summarize(run, budget, *, comparison_policy=None, content_comparison=False,
                      geometry_comparison=False):
            self.assertIsNone(comparison_policy)
            self.assertFalse(content_comparison)
            self.assertFalse(geometry_comparison)
            apk = observed[-1]
            return {'room': 'room01', 'apkSha256': matrix.digest(apk),
                    'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                    'room01sRenderRecipe': 'auto', 'presentationPlan': None,
                    'gpu': {'averageMs': 10., 'p95Ms': 11.}, 'gpuP95WithinBudget': True}
        with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=launch), \
             patch.object(matrix, 'summarize', side_effect=summarize), \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(candidate),
                 '--control-apk', str(control), '--details', 'high', '--scales', 'native',
                 '--repeats', '2']), \
             patch.dict(matrix.os.environ, {'MDOJO_QUEST_TEST_APK': '/stale.apk'}):
            self.assertEqual(matrix.main(), 0)
        self.assertEqual(observed, [candidate, control, control, candidate])
        import json
        report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
        self.assertEqual([r['variant'] for r in report['runs']],
                         ['candidate', 'control', 'control', 'candidate'])
        self.assertEqual(report['pinnedApks'], {'candidate': matrix.digest(candidate),
                                               'control': matrix.digest(control)})

    def test_changed_control_is_rejected_before_install(self):
        root = self.fixture.fixture.base
        candidate, control = root / 'new.apk', root / 'old.apk'
        candidate.write_bytes(b'candidate')
        control.write_bytes(b'control')
        def launch(*args, **kwargs):
            self.assertEqual(Path(kwargs['env']['MDOJO_QUEST_TEST_APK']), candidate)
            control.write_bytes(b'changed during candidate run')
            return CommandOutcome(0, 'exited', .01)
        row = {'room': 'room01', 'apkSha256': matrix.digest(candidate),
               'runControl': {'status': 'complete', 'cleanup': 'stopped'},
               'room01sRenderRecipe': 'auto', 'presentationPlan': None,
               'gpu': {'averageMs': 10., 'p95Ms': 11.}, 'gpuP95WithinBudget': True}
        with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=launch) as launches, \
             patch.object(matrix, 'summarize', return_value=row), \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(candidate),
                 '--control-apk', str(control), '--details', 'high', '--scales', 'native']):
            self.assertEqual(matrix.main(), 1)
            self.assertEqual(launches.call_count, 1)
        import json
        report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
        self.assertEqual(report['status'], 'failed')
        self.assertEqual(len(report['runs']), 1)
        self.assertIn('pinned matrix APK changed', report['error'])

    def test_control_requires_explicit_candidate(self):
        with patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--control-apk', 'absent.apk']):
            with self.assertRaises(SystemExit) as error:
                matrix.main()
            self.assertEqual(error.exception.code, 2)

    def test_geometry_policy_requires_mode_and_default_v1_rejects_current_producer(self):
        from room01s_geometry_comparison import FADE_POLICY
        base_args = ['quest_benchmark_loop.py', '--apk', str(self.apk), '--room', 'room01s',
                     '--room01s-content', 'lean', '--room01s-renders', 'direct2',
                     '--details', 'high', '--scales', 'native', '--eye-resolution', 'panel',
                     '--repeats', '3', '--alternate-order']
        for extra in (['--room01s-geometry-policy', FADE_POLICY],
                      ['--compare-room01s-geometry']):
            with self.subTest(extra=extra), patch.object(sys, 'argv', base_args + extra), \
                 patch.object(matrix, 'run_bounded') as launch:
                with self.assertRaises(SystemExit) as error:
                    matrix.main()
                self.assertEqual(error.exception.code, 2)
                launch.assert_not_called()

    def test_explicit_geometry_v2_routes_policy_through_matrix_and_closure(self):
        import json
        from room01s_geometry_comparison import FADE_POLICY
        root = self.fixture.fixture.base
        apk = root / 'geometry.apk'
        apk.write_bytes(b'fixture APK only')
        sha = matrix.digest(apk)
        roles = []
        def launch(*args, **kwargs):
            env = kwargs['env']
            self.assertEqual(env['MDOJO_QUEST_TEST_APK'], str(apk))
            self.assertEqual(env['MDOJO_QUEST_SKIP_BUILD'], '1')
            roles.append(env['MDOJO_QUEST_ROOM01S_GEOMETRY'])
            return CommandOutcome(0, 'exited', .01)
        def summarize(run, budget, **kwargs):
            self.assertTrue(kwargs['geometry_comparison'])
            self.assertEqual(kwargs['geometry_policy'], FADE_POLICY)
            role = roles[-1]
            return {'run': str(run.relative_to(root)), 'runId': run.name,
                    'room': 'room01s', 'room01sGeometry': role,
                    'room01sContent': 'lean' if role == 'imported' else None,
                    'room01sRenderRecipe': 'direct2', 'eyeResolution': 'panel',
                    'apkSha256': sha, 'benchmarkSha256': 'b' * 64,
                    'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                    'geometryEligibility': {'policy': FADE_POLICY, 'eligible': True},
                    'presentationPlan': {'effectivePath': 'direct', 'samples': 2},
                    'gpu': {'averageMs': 6., 'p95Ms': 7.}, 'gpuP95WithinBudget': True}
        def collect(rows, **kwargs):
            self.assertEqual(kwargs['policy'], FADE_POLICY)
            self.assertEqual(kwargs['pinned_sha'], sha)
            self.assertEqual([row['geometryEligibility']['policy'] for row in rows],
                             [FADE_POLICY, FADE_POLICY])
            return ({'policy': FADE_POLICY, 'admitted': True, 'reasons': [],
                     'cohortReasons': [], 'wholeFrame': {}}, ('control', 'shell'))
        def close(report, **kwargs):
            self.assertEqual(report['geometryComparisonPolicy'], FADE_POLICY)
            self.assertEqual(len(report['runs']), 6)
            self.assertEqual(len(report['geometryPairs']), 3)
            self.assertTrue(all(pair['policy'] == FADE_POLICY for pair in report['geometryPairs']))
            return {'status': 'complete', 'comparisonPolicy': FADE_POLICY}
        args = ['quest_benchmark_loop.py', '--apk', str(apk), '--room', 'room01s',
                '--room01s-content', 'lean', '--room01s-renders', 'direct2', '--details', 'high',
                '--scales', 'native', '--eye-resolution', 'panel', '--repeats', '3',
                '--alternate-order', '--compare-room01s-geometry', '--room01s-geometry-policy', FADE_POLICY]
        with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=launch), \
             patch.object(matrix, 'summarize', side_effect=summarize) as row_reader, \
             patch.object(matrix, 'collect_geometry_pair', side_effect=collect) as pairing, \
             patch.object(matrix, 'close_geometry_cohort', side_effect=close) as closure, \
             patch.object(sys, 'argv', args):
            self.assertEqual(matrix.main(), 0)
        self.assertEqual(roles, ['imported', 'shell-v1', 'shell-v1', 'imported', 'imported', 'shell-v1'])
        self.assertEqual((row_reader.call_count, pairing.call_count, closure.call_count), (6, 3, 1))
        report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
        self.assertTrue(report['geometryComparisonAdmitted'])
        self.assertEqual(report['geometryCohort']['comparisonPolicy'], FADE_POLICY)

    def test_geometry_row_with_wrong_policy_stops_before_next_launch(self):
        import json
        from room01s_geometry_comparison import POLICY, FADE_POLICY
        root = self.fixture.fixture.base
        apk = root / 'geometry.apk'
        apk.write_bytes(b'fixture APK only')
        row = {'runId': 'first', 'room': 'room01s', 'room01sGeometry': 'imported',
               'room01sContent': 'lean', 'room01sRenderRecipe': 'direct2',
               'eyeResolution': 'panel', 'apkSha256': matrix.digest(apk),
               'benchmarkSha256': 'b' * 64,
               'runControl': {'status': 'complete', 'cleanup': 'stopped'},
               'geometryEligibility': {'policy': POLICY, 'eligible': True, 'reasons': []},
               'presentationPlan': {'effectivePath': 'direct', 'samples': 2},
               'gpu': {'averageMs': 6., 'p95Ms': 7.}, 'gpuP95WithinBudget': True}
        args = ['quest_benchmark_loop.py', '--apk', str(apk), '--room', 'room01s',
                '--room01s-content', 'lean', '--room01s-renders', 'direct2', '--details', 'high',
                '--scales', 'native', '--eye-resolution', 'panel', '--repeats', '3',
                '--alternate-order', '--compare-room01s-geometry', '--room01s-geometry-policy', FADE_POLICY]
        with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', return_value=CommandOutcome(0, 'exited', .01)) as launch, \
             patch.object(matrix, 'summarize', return_value=row), \
             patch.object(matrix, 'collect_geometry_pair') as pair, patch.object(sys, 'argv', args):
            self.assertEqual(matrix.main(), 1)
            launch.assert_called_once()
            pair.assert_not_called()
        report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
        self.assertEqual(report['status'], 'failed')
        self.assertFalse(report['geometryComparisonAdmitted'])
        self.assertEqual(len(report['runs']), 1)
        self.assertIn('geometry', report['error'])

    def test_exceptional_unconfirmed_retirement_publishes_failed_summary(self):
        root = self.fixture.fixture.base
        apk = root / 'candidate.apk'
        apk.write_bytes(b'fixture APK')
        failure = GroupRetirementError(OSError('primary poll failure'))
        with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=failure) as launch, \
             patch.object(matrix, 'summarize') as summarize, \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(apk),
                                        '--details', 'high', '--scales', 'native', '--repeats', '2']):
            self.assertEqual(matrix.main(), 1)
            launch.assert_called_once()
            summarize.assert_not_called()
        report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
        self.assertEqual(report['status'], 'failed')
        self.assertEqual(report['runs'], [])
        self.assertIn('activeRun', report)
        self.assertNotIn('activeProcessOutcome', report)
        self.assertIn('group retirement unconfirmed', report['error'])
        self.assertIn('OSError: primary poll failure', report['error'])

    def test_terminal_process_outcome_never_launches_the_next_run(self):
        import json
        for reason, code, expected_status in (('timeout', 124, 'failed'),
                                              ('launch-error', 127, 'failed'),
                                              ('stop-file', 130, 'stopped'),
                                              ('signal', 143, 'stopped')):
            root = self.fixture.fixture.base / reason
            root.mkdir()
            apk = root / 'candidate.apk'
            apk.write_bytes(b'fixture APK')
            outcome = CommandOutcome(code, reason, .01)
            with self.subTest(reason=reason), patch.object(matrix, 'ROOT', root), \
                 patch.object(matrix.os, 'chdir'), \
                 patch.object(matrix, 'run_bounded', return_value=outcome) as launch, \
                 patch.object(matrix, 'summarize') as summarize, \
                 patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--details', 'high',
                                            '--scales', 'native', '--repeats', '2', '--apk', str(apk)]):
                self.assertEqual(matrix.main(), 130 if expected_status == 'stopped' else 1)
                launch.assert_called_once()
                summarize.assert_not_called()
            report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
            self.assertEqual(report['status'], expected_status)
            self.assertEqual(report['runs'], [])
            self.assertEqual(report['activeProcessOutcome']['reason'], reason)

    def test_successful_exit_without_confirmed_cleanup_cannot_publish_a_row(self):
        import json
        for index, cleanup in enumerate((None, {'status': 'running', 'cleanup': 'stopped'},
                                         {'status': 'complete', 'cleanup': 'failed'})):
            root = self.fixture.fixture.base / f'cleanup-{index}'
            root.mkdir()
            with self.subTest(cleanup=cleanup), patch.object(matrix, 'ROOT', root), \
                 patch.object(matrix.os, 'chdir'), \
                 patch.object(matrix, 'run_bounded', return_value=CommandOutcome(0, 'exited', .01)) as launch, \
                 patch.object(matrix, 'summarize', return_value={'runControl': cleanup}), \
                 patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--details', 'high',
                                            '--scales', 'native', '--repeats', '2', '--apk', str(self.apk)]):
                self.assertEqual(matrix.main(), 1)
                launch.assert_called_once()
            report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
            self.assertEqual(report['status'], 'failed')
            self.assertEqual(report['runs'], [])
            self.assertIn('stop-confirmed operational receipt', report['error'])

    def test_ineligible_recipe_row_is_retained_before_the_next_launch(self):
        import json
        from room01s_recipe_comparison import ASSIGNMENT_POLICY, CONTENT_POLICY
        for policy, reason in (
                (ASSIGNMENT_POLICY, 'recipe-requires-known-room-deck-material-assignments'),
                (CONTENT_POLICY, 'recipe-requires-known-room-deck-texture-content')):
            root = self.fixture.fixture.base / policy
            root.mkdir()
            apk = root / 'pinned.apk'
            apk.write_bytes(b'fixture APK only')
            row = {'runId': 'ineligible-control', 'room': 'room01s',
                   'eyeResolution': 'panel', 'room01sContent': 'reference',
                   'apkSha256': matrix.digest(apk), 'benchmarkSha256': 'b' * 64, 'room01sRenderRecipe': 'composite-fxaa',
                   'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                   'gpu': {'averageMs': 6., 'p95Ms': 7.},
                   'recipeEligibility': {'policy': policy, 'eligible': False,
                       'facts': None, 'reasons': [reason]}}
            args = ['quest_benchmark_loop.py', '--room', 'room01s',
                    '--apk', str(apk), '--details', 'high', '--repeats', '3', '--alternate-order',
                    '--room01s-renders', 'composite-fxaa', 'direct2', '--compare-room01s-recipes']
            if policy == CONTENT_POLICY:
                args += ['--room01s-comparison-policy', policy]
            with self.subTest(policy=policy), patch.object(matrix, 'ROOT', root), \
                 patch.object(matrix.os, 'chdir'), \
                 patch.object(matrix, 'run_bounded', return_value=CommandOutcome(0, 'exited', .01)) as launch, \
                 patch.object(matrix, 'summarize', return_value=row) as summarize, \
                 patch.object(matrix, 'admit') as pair_admission, patch.object(sys, 'argv', args):
                self.assertEqual(matrix.main(), 1)
                launch.assert_called_once()
                self.assertEqual(summarize.call_args.kwargs['comparison_policy'], policy)
                pair_admission.assert_not_called()
            report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
            self.assertEqual(report['status'], 'failed')
            self.assertFalse(report['comparisonAdmitted'])
            self.assertEqual(len(report['runs']), 1)
            self.assertEqual(report['runs'][0]['gpu'], row['gpu'])
            self.assertEqual(report['runs'][0]['recipeEligibility'], row['recipeEligibility'])
            self.assertEqual(report['recipePairs'], [])

    def test_content_policy_summary_copies_facts_and_preserves_fallback_failure(self):
        import json
        from room01s_recipe_comparison import CONTENT_POLICY
        from texture_content_policy_contract import recipe_snapshot
        admitted = recipe_snapshot('content-control', 'composite-fxaa')
        root = self.fixture.fixture.base
        run = root / 'content-summary'
        (run / 'benchmark').mkdir(parents=True)
        (run / 'benchmark/run.json').write_text('{}')
        verified = {'request': {'apkSha256': 'a' * 64, 'graphicsDetail': 'high',
                               'room': 'room01s', 'eyeScale': 'native', 'eyeResolution': 'panel',
                               'schema': 'mdojoxr.questAutomationRequest.v4'},
                    'gpu': admitted['profile']['metrics'], 'eyeExtent': [2064, 2208], 'score': 0}
        with patch.object(matrix_rows, 'ROOT', root), patch.object(matrix_rows, 'check', return_value=verified), \
             patch.object(matrix_rows, 'admit', return_value=admitted):
            (run / 'gfx-profile.json').write_text(json.dumps(admitted['profile']))
            row = matrix.summarize(run, 13.8889, comparison_policy=CONTENT_POLICY)
            eligibility = row['recipeEligibility']
            self.assertTrue(eligibility['eligible'], eligibility['reasons'])
            self.assertEqual(eligibility['policy'], CONTENT_POLICY)
            content = admitted['profile']['metadata']['scene']['adoption']['textureContent']
            self.assertEqual(eligibility['facts']['textureContent'], content)
            content['room']['textures'][0]['sourceDecodeSucceeded'] = False
            self.assertTrue(eligibility['facts']['textureContent']['room']['textures'][0]['sourceDecodeSucceeded'])
            (run / 'gfx-profile.json').write_text(json.dumps(admitted['profile']))
            failed = matrix.summarize(run, 13.8889, comparison_policy=CONTENT_POLICY)
        self.assertFalse(failed['recipeEligibility']['eligible'])
        self.assertIsNone(failed['recipeEligibility']['facts'])
        self.assertEqual(failed['recipeEligibility']['reasons'],
                         ['recipe-requires-successful-room-deck-texture-decode'])
        self.assertEqual(failed['gpu'], row['gpu'])

    def test_panel_matrix_rejects_scaled_eye_or_scene_before_launch(self):
        for option in ('--scales', '--scene-scales'):
            with self.subTest(option=option), \
                 patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(self.apk), '--eye-resolution', 'panel',
                                           option, '0.75']), \
                 patch.object(matrix, 'run_bounded') as launch:
                with self.assertRaises(SystemExit) as error:
                    matrix.main()
                self.assertEqual(error.exception.code, 2)
                launch.assert_not_called()

    def test_panel_default_launch_uses_unscaled_extents(self):
        def probe(*args, **kwargs):
            env = kwargs['env']
            self.assertEqual(env['MDOJO_QUEST_EYE_RESOLUTION'], 'panel')
            self.assertEqual(env['MDOJO_QUEST_EYE_SCALE'], 'native')
            self.assertEqual(env['MDOJO_QUEST_SCENE_SCALE'], 'native')
            raise OSError('fixture stops before launching any device')
        with patch.object(matrix, 'ROOT', self.fixture.fixture.base), \
             patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=probe) as launch, \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--eye-resolution', 'panel',
                                       '--details', 'high', '--apk', str(self.apk)]), \
             patch.dict(matrix.os.environ, {'MDOJO_QUEST_EYE_RESOLUTION': 'recommended'}):
            self.assertEqual(matrix.main(), 1)
            launch.assert_called_once()

    def test_panel_matrix_rejects_a_recommended_result(self):
        with patch.object(matrix, 'ROOT', self.fixture.fixture.base), \
             patch.object(matrix.os, 'chdir'), patch.object(matrix, 'run_bounded',
                 return_value=CommandOutcome(0, 'exited', .01)), \
             patch.object(matrix, 'summarize', return_value={'room': 'room01',
                                                            'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                                                            'room01sRenderRecipe': 'auto',
                                                            'eyeResolution': 'recommended'}), \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--eye-resolution', 'panel',
                                       '--details', 'high', '--apk', str(self.apk)]):
            self.assertEqual(matrix.main(), 1)
        import json
        report = json.loads(next((self.fixture.fixture.base / 'build/audit/quest-matrix')
                                 .glob('*/summary.json')).read_text())
        self.assertEqual(report['error'], 'matrix selected eye resolution mismatch')
        self.assertEqual(report['runs'], [])

    def test_budget_boundary_and_identity(self):
        root = self.prepare()
        with patch.object(matrix, 'ROOT', root.parent):
            result = matrix.summarize(root, 7.0)
            self.assertTrue(result['gpuP95WithinBudget'])
            self.assertEqual(result['detail'], 'high')
            self.assertEqual(result['room'], 'room01')
            self.assertEqual(result['eyeExtent'], [32, 24])
            self.assertEqual(result['apkSha256'], matrix.digest(root / 'candidate.apk'))
            self.assertFalse(matrix.summarize(root, 6.9)['gpuP95WithinBudget'])

    def test_changed_capture_cannot_be_summarized(self):
        root = self.prepare()
        (root / 'left-eye.ppm').write_bytes(b'changed after collection')
        with self.assertRaises(ValueError):
            matrix.summarize(root, 14)

    def test_changed_receipt_cannot_be_summarized(self):
        root = self.prepare()
        self.fixture.fixture.mutate(root, 'gfx-profile.json', ['metrics', 'p95Ms'], 1)
        with self.assertRaises(ValueError):
            matrix.summarize(root, 14)

    def test_missing_benchmark_cannot_be_promoted(self):
        root = self.prepare()
        (root / 'benchmark/run.json').unlink()
        with self.assertRaises(OSError):
            matrix.summarize(root, 14)

    def test_astra_summary_retains_room_and_recipe_digest(self):
        root = self.fixture.prepare(selected_room='forest-astra')
        fixtures.collector.collect(root)
        with patch.object(matrix, 'ROOT', root.parent):
            result = matrix.summarize(root, 14)
        self.assertEqual(result['room'], 'forest-astra')
        self.assertEqual(len(result['sceneRecipeSha256']), 64)

    def test_matrix_explicit_room_overrides_inherited_environment(self):
        for room in ('forest-astra', 'room01s'):
            def probe(*args, **kwargs):
                self.assertEqual(kwargs['env']['MDOJO_QUEST_ROOM'], room)
                self.assertEqual(kwargs['env']['MDOJO_QUEST_EYE_RESOLUTION'], 'recommended')
                self.assertEqual(kwargs['env']['MDOJO_QUEST_SCENE_SCALE'], 'native')
                raise OSError('fixture stops before launching any device')
            with self.subTest(room=room), \
                 patch.object(matrix, 'ROOT', self.fixture.fixture.base / room), \
                 patch.object(matrix.os, 'chdir'), \
                 patch.object(matrix, 'run_bounded', side_effect=probe) as launch, \
                 patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--room', room,
                                           '--eye-resolution', 'recommended',
                                           '--details', 'high', '--scales', '0.5', '--apk', str(self.apk)]), \
                 patch.dict(matrix.os.environ, {'MDOJO_QUEST_ROOM': 'room01'}):
                self.assertEqual(matrix.main(), 1)
                launch.assert_called_once()

    def test_room01s_defaults_to_unscaled_panel_and_rejects_implicit_scaling(self):
        def probe(*args, **kwargs):
            env = kwargs['env']
            self.assertEqual(env['MDOJO_QUEST_ROOM'], 'room01s')
            self.assertEqual(env['MDOJO_QUEST_EYE_RESOLUTION'], 'panel')
            self.assertEqual(env['MDOJO_QUEST_EYE_SCALE'], 'native')
            self.assertEqual(env['MDOJO_QUEST_SCENE_SCALE'], 'native')
            raise OSError('fixture stops before launching any device')
        with patch.object(matrix, 'ROOT', self.fixture.fixture.base), \
             patch.object(matrix.os, 'chdir'), \
             patch.object(matrix, 'run_bounded', side_effect=probe) as launch, \
             patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--room', 'room01s',
                                       '--details', 'high', '--apk', str(self.apk)]), \
             patch.dict(matrix.os.environ, {'MDOJO_QUEST_EYE_RESOLUTION': 'recommended',
                                            'MDOJO_QUEST_EYE_SCALE': '0.5'}):
            self.assertEqual(matrix.main(), 1)
            launch.assert_called_once()
        for option in ('--scales', '--scene-scales'):
            with self.subTest(option=option), \
                 patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(self.apk), '--room', 'room01s',
                                           option, '0.75']), \
                 patch.object(matrix, 'run_bounded') as launch:
                with self.assertRaises(SystemExit) as error:
                    matrix.main()
                self.assertEqual(error.exception.code, 2)
                launch.assert_not_called()


class QuestMatrixDetailContract(unittest.TestCase):
    """Exercise CLI planning against a fake child, with no native/device work."""

    FIXED_PROC2B = ('room03b', 'room04b1', 'room04b3')

    def test_room05c_recipe_forwarding_is_explicit_and_gated(self):
        from quest_room03b2 import ROOM05C_URI
        parent = matrix.ROOT / 'build/audit/quest-matrix-detail-contract'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            root = Path(temp)
            apk = root / 'candidate.apk'
            apk.write_bytes(b'fixture')
            seen = []
            def launch(_command, **kwargs):
                seen.append(dict(kwargs['env']))
                return CommandOutcome(1, 'exited', .01)
            for explicit in (None, ROOM05C_URI):
                run_root = root / ('explicit' if explicit else 'default')
                run_root.mkdir()
                args = ['matrix', '--apk', str(apk), '--room', 'room05c-flow',
                        '--details', 'high', '--scales', 'native']
                if explicit:
                    args += ['--room05c-recipe', explicit]
                with patch.object(matrix, 'ROOT', run_root), patch.object(matrix.os, 'chdir'), \
                        patch.object(matrix, 'run_bounded', side_effect=launch), \
                        patch.dict(matrix.os.environ, {'MDOJO_QUEST_ROOM05C_RECIPE': 'stale'}), \
                        patch.object(sys, 'argv', args), redirect_stdout(io.StringIO()), \
                        redirect_stderr(io.StringIO()):
                    self.assertEqual(matrix.main(), 1)
                self.assertEqual(seen[-1]['MDOJO_QUEST_ROOM'], 'room05c-flow')
                self.assertEqual(seen[-1]['MDOJO_QUEST_ROOM01S_RENDER'], 'direct4')
                if explicit is None:
                    self.assertNotIn('MDOJO_QUEST_ROOM05C_RECIPE', seen[-1])
                else:
                    self.assertEqual(seen[-1]['MDOJO_QUEST_ROOM05C_RECIPE'], explicit)
            for room, uri in (('room01', ROOM05C_URI), ('room05c-flow', ''),
                              ('room05c-flow', ROOM05C_URI + '&seed=3')):
                with self.subTest(room=room, uri=uri), \
                        patch.object(sys, 'argv', ['matrix', '--apk', str(apk), '--room', room,
                                                  '--room05c-recipe', uri]), \
                        patch.object(matrix, 'run_bounded') as launch, redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit):
                        matrix.main()
                    launch.assert_not_called()

    def test_room03m_matrix_uri_forwarding_and_prelaunch_rejection(self):
        from quest_room03m import URI, PANEL_STUDY_URI, PANEL_STUDY_V2_URI
        parent = matrix.ROOT / 'build/audit/quest-matrix-detail-contract'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            root = Path(temp)
            apk = root / 'candidate.apk'
            apk.write_bytes(b'fixture')
            seen = []
            def launch(_command, **kwargs):
                seen.append(dict(kwargs['env']))
                return CommandOutcome(0, 'exited', .01)
            def summarize(run, budget, **kwargs):
                return {'room': 'room03m', 'apkSha256': matrix.digest(apk),
                        'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                        'room01sRenderRecipe': 'direct4', 'eyeResolution': 'panel',
                        'presentationPlan': None, 'gpu': {'averageMs': 6., 'p95Ms': 7.},
                        'gpuP95WithinBudget': True}
            base = ['quest_benchmark_loop.py', '--apk', str(apk), '--room', 'room03m']
            for index, explicit in enumerate((None, PANEL_STUDY_URI, PANEL_STUDY_V2_URI)):
                run_root = root / ('case-' + str(index))
                run_root.mkdir()
                args = base + (['--room03m-recipe', explicit] if explicit else [])
                with patch.object(matrix, 'ROOT', run_root), patch.object(matrix.os, 'chdir'), \
                        patch.object(matrix, 'run_bounded', side_effect=launch), \
                        patch.object(matrix, 'summarize', side_effect=summarize), \
                        patch.object(matrix, 'validate_room03m_matrix_selection') as guard, \
                        patch.dict(matrix.os.environ, {'MDOJO_QUEST_ROOM03M_RECIPE': URI + '?cadence=2'}), \
                        patch.object(sys, 'argv', args), redirect_stdout(io.StringIO()):
                    self.assertEqual(matrix.main(), 0)
                    self.assertEqual(guard.call_args.args[2], explicit or URI)
                    if explicit is None:
                        self.assertNotIn('MDOJO_QUEST_ROOM03M_RECIPE', seen[-1])
                    else:
                        self.assertEqual(seen[-1]['MDOJO_QUEST_ROOM03M_RECIPE'], explicit)
            bad_root = root / 'mismatch'
            bad_root.mkdir()
            with patch.object(matrix, 'ROOT', bad_root), patch.object(matrix.os, 'chdir'), \
                    patch.object(matrix, 'run_bounded', side_effect=launch), \
                    patch.object(matrix, 'summarize', side_effect=summarize), \
                    patch.object(matrix, 'validate_room03m_matrix_selection',
                                 side_effect=ValueError('matrix selected Room03m recipe mismatch')), \
                    patch.object(sys, 'argv', base), redirect_stdout(io.StringIO()), \
                    redirect_stderr(io.StringIO()):
                self.assertEqual(matrix.main(), 1)
            report = json.loads(next((bad_root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
            self.assertEqual(report['status'], 'failed')
            self.assertEqual(report['runs'], [])
            for room, uri in (('room01', URI), ('room03m', ''),
                              ('room03m', URI + '?cadence=2&cadence=3')):
                with self.subTest(room=room, uri=uri), \
                        patch.object(sys, 'argv', ['matrix', '--apk', str(apk), '--room', room,
                                                  '--room03m-recipe', uri]), \
                        patch.object(matrix, 'run_bounded') as launch, redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as caught:
                        matrix.main()
                    self.assertEqual(caught.exception.code, 2)
                    launch.assert_not_called()

    def test_room03m_matrix_guard_checks_admitted_scene_and_bytes(self):
        from proc2a_rooms_identity_contract import room03m_fixture
        from quest_room03m import URI
        parent = matrix.ROOT / 'build/audit/quest-matrix-detail-contract'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            root = Path(temp)
            (root / 'benchmark').mkdir()
            scene = room03m_fixture(2, follow_stream=True)
            receipt = root / 'benchmark/run.json'
            receipt.write_text(json.dumps({'observed': {'metadata': {'scene': scene}}}))
            row = {'benchmarkSha256': matrix.digest(receipt),
                   'sceneRecipeSha256': matrix.scene_identity_digest(scene)}
            matrix.validate_room03m_matrix_selection(root, row, scene['recipe']['uri'])
            with self.assertRaisesRegex(ValueError, 'recipe mismatch'):
                matrix.validate_room03m_matrix_selection(root, row, URI)
            receipt.write_text(receipt.read_text() + ' ')
            with self.assertRaisesRegex(ValueError, 'changed after admission'):
                matrix.validate_room03m_matrix_selection(root, row, scene['recipe']['uri'])

    def run_matrix(self, room, extra=()):
        parent = matrix.ROOT / 'build/audit/quest-matrix-detail-contract'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            root = Path(temp)
            apk = root / 'candidate.apk'
            apk.write_bytes(b'offline matrix fixture; not a deployable APK')
            sha = matrix.digest(apk)
            launched = []

            def launch(command, **kwargs):
                env = kwargs['env']
                self.assertEqual(command[:2], ['bash', 'tools/quest_automated_test.sh'])
                self.assertEqual(env['MDOJO_QUEST_SKIP_BUILD'], '1')
                self.assertEqual(kwargs['seconds'], 180)
                self.assertEqual(kwargs['grace_seconds'], 5)
                launched.append((command[-1], dict(env)))
                return CommandOutcome(0, 'exited', .01)

            def summarize(run, budget, **kwargs):
                _, env = launched[-1]
                return {'room': room, 'apkSha256': sha,
                        'runControl': {'status': 'complete', 'cleanup': 'stopped'},
                        'room01sRenderRecipe': env['MDOJO_QUEST_ROOM01S_RENDER'],
                        'eyeResolution': env['MDOJO_QUEST_EYE_RESOLUTION'],
                        'presentationPlan': None, 'gpu': {'averageMs': 6., 'p95Ms': 7.},
                        'gpuP95WithinBudget': True}

            args = ['quest_benchmark_loop.py', '--apk', str(apk), '--room', room,
                    '--scales', 'native', *extra]
            with patch.object(matrix, 'ROOT', root), patch.object(matrix.os, 'chdir'), \
                    patch.object(matrix, 'run_bounded', side_effect=launch), \
                    patch.object(matrix, 'summarize', side_effect=summarize), \
                    patch.object(matrix.subprocess, 'Popen', side_effect=AssertionError('native launch')), \
                    patch.dict(matrix.os.environ, {'MDOJO_QUEST_STOP_FILE': ''}), \
                    patch.object(sys, 'argv', args), redirect_stdout(io.StringIO()):
                self.assertEqual(matrix.main(), 0)
            report = json.loads(next((root / 'build/audit/quest-matrix').glob('*/summary.json')).read_text())
            self.assertEqual(report['status'], 'complete')
            return launched, report

    def test_fixed_proc2b_defaults_launch_only_high(self):
        for room in self.FIXED_PROC2B:
            with self.subTest(room=room):
                launched, report = self.run_matrix(room)
                self.assertEqual([detail for detail, _ in launched], ['high'])
                self.assertEqual(len(report['runs']), 1)
                env = launched[0][1]
                self.assertEqual(env['MDOJO_QUEST_ROOM01S_RENDER'], 'direct4')
                self.assertEqual(env['MDOJO_QUEST_EYE_RESOLUTION'], 'panel')
                self.assertEqual(env['MDOJO_QUEST_EYE_SCALE'], 'native')
                self.assertEqual(env['MDOJO_QUEST_SCENE_SCALE'], 'native')

    def test_explicit_low_rejects_before_matrix_setup_or_launch(self):
        for room in (*self.FIXED_PROC2B, 'room03a'):
            for details in (['low'], ['high', 'low'], ['low', 'high']):
                args = ['quest_benchmark_loop.py', '--apk', 'unused.apk',
                        '--room', room, '--details', *details]
                with self.subTest(room=room, details=details), \
                        patch.object(sys, 'argv', args), \
                        patch.object(matrix, 'run_bounded') as launch, \
                        patch.object(matrix, 'digest') as digest, \
                        patch.object(matrix.os, 'chdir') as chdir, \
                        redirect_stderr(io.StringIO()) as error:
                    with self.assertRaises(SystemExit) as caught:
                        matrix.main()
                    self.assertEqual(caught.exception.code, 2)
                    self.assertIn('detail', error.getvalue().lower())
                    launch.assert_not_called()
                    digest.assert_not_called()
                    chdir.assert_not_called()

    def test_selectable_room_defaults_keep_both_details(self):
        for room in ('room03b2', 'room01'):
            with self.subTest(room=room):
                launched, _ = self.run_matrix(room)
                self.assertEqual([detail for detail, _ in launched], ['high', 'low'])

    def test_explicit_high_preserves_repeats(self):
        for room in self.FIXED_PROC2B:
            with self.subTest(room=room):
                launched, report = self.run_matrix(
                    room, ['--details', 'high', '--repeats', '2', '--alternate-order'])
                self.assertEqual([detail for detail, _ in launched], ['high', 'high'])
                self.assertEqual([row['repeat'] for row in report['runs']], [1, 2])
                self.assertEqual([row['sequence'] for row in report['runs']], [1, 2])

    def test_explicit_selectable_order_and_recipe_admission_are_preserved(self):
        launched, _ = self.run_matrix('room01', ['--details', 'low', 'high', 'low',
                                              '--repeats', '2', '--alternate-order'])
        self.assertEqual([detail for detail, _ in launched], ['low', 'high', 'high', 'low'])
        from quest_render_recipe import validate_recipe_request
        for room in self.FIXED_PROC2B:
            # Detail restrictions must not silently change named recipe policy.
            for recipe in ('auto', 'composite-fxaa', 'direct2', 'direct4'):
                validate_recipe_request(room, recipe)
        with self.assertRaises(ValueError):
            validate_recipe_request('room03b2', 'auto')


if __name__ == '__main__':
    unittest.main()
