#!/usr/bin/env python3
"""Bounded geometry closure/stop contracts; no native process or device claim."""
from copy import deepcopy
from contextlib import contextmanager
import json
from pathlib import Path
import sys
import tempfile
import shutil
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import room01s_geometry_matrix as matrix
from room01s_geometry_comparison import FADE_POLICY
from room01s_geometry_comparison_contract import geometry_snapshot
import quest_profile_collection_contract as fixtures
import check_quest_automated_test as validator
import collect_quest_profile_run as collector
from quest_matrix_rows import read_matrix_row


class GeometryStopBoundaryContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/geometry-matrix-contract'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.evidence = [geometry_snapshot('control'), geometry_snapshot('candidate', shell=True)]
        self.rows = []
        for index, geometry in enumerate(('imported', 'shell-v1')):
            run = self.base / geometry
            run.mkdir()
            self.rows.append(dict(run=str(run.relative_to(ROOT)), repeat=1, sequence=index + 1,
                room01sGeometry=geometry, benchmarkSha256='b' * 64,
                apkSha256=self.evidence[index]['run']['binary']['sha256'],
                geometryEligibility=dict(policy=matrix.POLICY, eligible=True, facts=dict(geometry=geometry)),
                runControl=dict(status='complete', cleanup='stopped')))

    def pair(self, **kwargs):
        return matrix.collect_geometry_pair(self.rows, root=ROOT, repeat=1,
            budget_ms=1000 / 72, pinned_sha=self.rows[0]['apkSha256'], **kwargs)

    def read_row(self, run, budget, **kwargs):
        index = int(run.name == 'shell-v1')
        return deepcopy(self.rows[index]), deepcopy(self.evidence[index])

    def test_previous_run_stop_during_second_read_is_terminal(self):
        def read_and_stop(run, budget, **kwargs):
            result = self.read_row(run, budget, **kwargs)
            if run.name == 'shell-v1':
                (ROOT / self.rows[0]['run'] / 'STOP').touch()
            return result
        with patch.object(matrix, 'read_matrix_row', side_effect=read_and_stop):
            with self.assertRaises(matrix.GeometryMatrixStopped):
                self.pair()

    def test_stop_during_pair_comparison_is_terminal(self):
        stop = self.base / 'STOP'
        original = matrix.compare_room01s_geometry
        def compare_and_stop(*args):
            result = original(*args)
            stop.touch()
            return result
        with patch.object(matrix, 'read_matrix_row', side_effect=self.read_row), \
             patch.object(matrix, 'compare_room01s_geometry', side_effect=compare_and_stop):
            with self.assertRaises(matrix.GeometryMatrixStopped):
                self.pair(stop_files=(stop,))

    def test_terminal_pair_failure_preserves_partial_matrix_and_no_next_launch(self):
        import quest_benchmark_loop as runner
        from quest_process_control import CommandOutcome
        for stopped in (True, False):
            with self.subTest(stopped=stopped):
                root = self.base / ('stopped' if stopped else 'rejected')
                root.mkdir()
                apk = root / 'candidate.apk'
                apk.write_bytes(b'offline fixture, not a deployable APK')
                def summarize(run, budget, **kwargs):
                    geometry = 'shell-v1' if run.name.endswith('shell-v1') else 'imported'
                    return dict(runId=run.name, room='room01s', room01sGeometry=geometry,
                        room01sContent=None if geometry == 'shell-v1' else 'lean',
                        room01sRenderRecipe='direct2', eyeResolution='panel',
                        apkSha256=runner.digest(apk), geometryEligibility=dict(policy=FADE_POLICY, eligible=True),
                        runControl=dict(status='complete', cleanup='stopped'),
                        presentationPlan=dict(effectivePath='direct', samples=2),
                        gpu=dict(averageMs=6., p95Ms=7.), gpuP95WithinBudget=True)
                failure = matrix.GeometryMatrixStopped('stop-file') if stopped else ValueError('pair-rejected')
                with patch.object(runner, 'ROOT', root), patch.object(runner.os, 'chdir'), \
                     patch('subprocess.Popen', side_effect=AssertionError('native launch')), \
                     patch.object(runner, 'run_bounded', return_value=CommandOutcome(0, 'exited', .01)) as launch, \
                     patch.object(runner, 'summarize', side_effect=summarize), \
                     patch.object(runner, 'collect_geometry_pair', side_effect=failure), \
                     patch.object(sys, 'argv', ['quest_benchmark_loop.py', '--apk', str(apk),
                         '--room', 'room01s', '--room01s-content', 'lean', '--room01s-renders', 'direct2',
                         '--details', 'high', '--scales', 'native', '--eye-resolution', 'panel',
                         '--repeats', '3', '--alternate-order', '--compare-room01s-geometry',
                         '--room01s-geometry-policy', FADE_POLICY,
                         '--stop-file', str(root / 'STOP')]):
                    self.assertEqual(runner.main(), 130 if stopped else 1)
                    self.assertEqual(launch.call_count, 2)
                summary = next((root / 'build/audit/quest-matrix').glob('*/summary.json'))
                report = json.loads(summary.read_text())
                self.assertEqual(report['status'], 'stopped' if stopped else 'failed')
                self.assertEqual(len(report['runs']), 2)
                self.assertFalse(report['geometryComparisonAdmitted'])
                self.assertEqual(report['geometryCohort']['status'], 'partial')


class SealedGeometryCohortContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Build the minimum complete cohort once. Each negative check restores
        # the task-owned fixture bytes it changes; production readers stay real.
        cls.fixture = fixtures.QuestProfileCollectionContract()
        cls.fixture.setUp()
        cls.addClassCleanup(cls.fixture.doCleanups)
        native_guard = patch('subprocess.Popen', side_effect=AssertionError('native launch'))
        native_guard.start()
        cls.addClassCleanup(native_guard.stop)
        cls.report = dict(status='complete', plannedRepeats=3, room='room01s', order='alternating',
            geometryComparisonPolicy=FADE_POLICY, room01sGeometries=['imported', 'shell-v1'],
            room01sGeometry=None, room01sContent='lean', room01sRenderRecipes=['direct2'],
            eyeResolution='panel', budgetMs=1000 / 72, runs=[], geometryPairs=[])
        anchor = None
        for repeat in range(3):
            rows = []
            for geometry, _ in matrix.ordered_geometry_builds(Path('unused'), repeat):
                root = cls.fixture.prepare(selected_room='room01s', eye_resolution='panel',
                    render_recipe='direct2', room01s_content='lean', room01s_geometry=geometry,
                    include_shell=True, current_geometry_fixture=True)
                (root / 'run-control.json').write_text(json.dumps(dict(status='complete', cleanup='stopped')))
                collector.collect(root)
                row, _ = read_matrix_row(root, 1000 / 72, geometry_comparison=True,
                                         geometry_policy=FADE_POLICY)
                row.update(repeat=repeat + 1, sequence=len(cls.report['runs']) + 1)
                cls.report['runs'].append(row)
                rows.append(row)
            pinned = rows[0]['apkSha256']
            if repeat == 0:
                cls.report['pinnedApks'] = dict(shared=pinned)
            pair, admitted = matrix.collect_geometry_pair(rows, root=ROOT, repeat=repeat + 1,
                budget_ms=1000 / 72, pinned_sha=cls.report['pinnedApks']['shared'],
                anchor=anchor, policy=FADE_POLICY)
            if not pair['admitted'] or pair['cohortReasons'] or pair.get('wholeFrame') is None:
                raise AssertionError(pair)
            cls.report['geometryPairs'].append(pair)
            if anchor is None:
                anchor = admitted

    @contextmanager
    def restore_files(self, paths):
        originals = {path: path.read_bytes() for path in paths}
        try:
            yield
        finally:
            for path, raw in originals.items():
                path.write_bytes(raw)

    def test_complete_cohort_rechecks_all_six_sealed_runs_without_mutation(self):
        before = deepcopy(self.report)
        with patch.object(matrix, 'read_matrix_row', wraps=read_matrix_row) as read:
            closed = matrix.close_geometry_cohort(self.report, root=ROOT)
        self.assertEqual(read.call_count, 6)
        self.assertEqual(closed['status'], 'complete')
        self.assertEqual(closed['observedPairs'], 3)
        self.assertEqual(closed['observedRuns'], 6)
        self.assertEqual(closed['comparisonPolicy'], FADE_POLICY)
        self.assertTrue(all(call.kwargs['geometry_policy'] == FADE_POLICY for call in read.call_args_list))
        self.assertEqual(closed['scope'], 'structural-geometry-cohort-only')
        self.assertNotIn('winner', closed)
        self.assertEqual(self.report, before)

    def test_bad_protocol_coverage_and_duplicate_identity_reject_before_reads(self):
        mutations = [('plannedRepeats', 2), ('plannedRepeats', 11), ('plannedRepeats', True),
                     ('runs', self.report['runs'][:-1]), ('geometryPairs', self.report['geometryPairs'][:-1]),
                     ('order', 'fixed')]
        for key, value in mutations:
            with self.subTest(key=key, value=value):
                report = deepcopy(self.report)
                report[key] = value
                with patch.object(matrix, 'read_matrix_row', side_effect=AssertionError('unexpected read')):
                    with self.assertRaises(ValueError):
                        matrix.close_geometry_cohort(report, root=ROOT)
        for key in ('run', 'runId', 'sequence'):
            report = deepcopy(self.report)
            report['runs'][-1][key] = report['runs'][0][key]
            with self.subTest(duplicate=key), \
                 patch.object(matrix, 'read_matrix_row', side_effect=AssertionError('unexpected read')):
                with self.assertRaises(ValueError):
                    matrix.close_geometry_cohort(report, root=ROOT)

    def test_stale_row_changed_artifact_and_wrong_apk_prevent_closure(self):
        for kind in ('stale-row', 'changed-benchmark', 'wrong-apk', 'changed-pair',
                     'row-policy', 'cohort-policy', 'pair-policy'):
            with self.subTest(kind=kind):
                report = deepcopy(self.report)
                receipt = ROOT / report['runs'][0]['run'] / 'benchmark/run.json'
                with self.restore_files([receipt]):
                    if kind == 'stale-row':
                        report['runs'][0]['gpu']['averageMs'] += 1
                    elif kind == 'changed-benchmark':
                        receipt.write_bytes(receipt.read_bytes() + b'\n')
                    elif kind == 'wrong-apk':
                        report['pinnedApks']['shared'] = 'f' * 64
                    elif kind == 'changed-pair':
                        report['geometryPairs'][0]['runOrder'] = 'invented-order'
                    elif kind == 'row-policy':
                        report['runs'][0]['geometryEligibility']['policy'] = matrix.POLICY
                    elif kind == 'cohort-policy':
                        report['geometryComparisonPolicy'] = matrix.POLICY
                    else:
                        report['geometryPairs'][0]['policy'] = matrix.POLICY
                    with self.assertRaises(ValueError):
                        matrix.close_geometry_cohort(report, root=ROOT)

    def test_resealed_role_drift_rejects_even_with_regenerated_pair(self):
        report = deepcopy(self.report)
        root = ROOT / report['runs'][2]['run']
        paths = [root / name for name in ('gfx-profile.json', 'bindings.json', 'verified.json',
                                          'benchmark/run.json')]
        with self.restore_files(paths):
            profile = validator.load(root / 'gfx-profile.json')
            profile['metadata']['roomPathFingerprint'] += 1
            (root / 'gfx-profile.json').write_text(json.dumps(profile))
            (root / 'bindings.json').unlink()
            (root / 'verified.json').unlink()
            validator.seal(root)
            validator.write_new(root / 'verified.json', validator.check(root))
            shutil.rmtree(root / 'benchmark')  # Only this test's synthetic output.
            collector.collect(root)
            fresh, _ = read_matrix_row(root, 1000 / 72, geometry_comparison=True,
                                       geometry_policy=FADE_POLICY)
            fresh.update(repeat=2, sequence=3)
            report['runs'][2] = fresh
            pair, _ = matrix.collect_geometry_pair(report['runs'][2:4], root=ROOT, repeat=2,
                budget_ms=1000 / 72, pinned_sha=report['pinnedApks']['shared'], policy=FADE_POLICY)
            self.assertTrue(pair['admitted'], pair['reasons'])
            report['geometryPairs'][1] = pair
            with self.assertRaisesRegex(ValueError, 'pair failed fresh'):
                matrix.close_geometry_cohort(report, root=ROOT)

    def test_stop_before_read_is_terminal(self):
        stop = ROOT / self.report['runs'][0]['run'] / 'STOP'
        try:
            stop.touch()
            with patch.object(matrix, 'read_matrix_row', side_effect=AssertionError('unexpected read')):
                with self.assertRaises(matrix.GeometryMatrixStopped):
                    matrix.close_geometry_cohort(self.report, root=ROOT)
        finally:
            stop.unlink(missing_ok=True)

    def test_prior_pair_stop_during_last_read_is_terminal(self):
        stop = ROOT / self.report['runs'][0]['run'] / 'STOP'
        last = ROOT / self.report['runs'][-1]['run']
        def read_and_stop(run, budget, **kwargs):
            result = read_matrix_row(run, budget, **kwargs)
            if run == last:
                stop.touch()
            return result
        try:
            with patch.object(matrix, 'read_matrix_row', side_effect=read_and_stop) as read:
                with self.assertRaises(matrix.GeometryMatrixStopped):
                    matrix.close_geometry_cohort(self.report, root=ROOT)
                self.assertEqual(read.call_count, 6)
        finally:
            stop.unlink(missing_ok=True)


if __name__ == '__main__':
    unittest.main()
