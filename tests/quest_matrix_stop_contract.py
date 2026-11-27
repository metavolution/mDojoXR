#!/usr/bin/env python3
"""Cold cancellation ownership contracts; admission/comparison seams are stubbed."""
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import room01s_content_matrix as content
import room01s_geometry_matrix as geometry
from quest_matrix_stop import MatrixStopGuard
from material_texture_assignments_contract import recipe_snapshot


class MatrixStopGuardContract(unittest.TestCase):
    def test_registration_is_inert_and_shared_markers_are_checked_once(self):
        marker = ROOT / 'build/unused-stop-fixture/STOP'
        run = ROOT / 'build/another-unused-stop-fixture'
        with patch.object(Path, 'exists', return_value=False) as exists:
            guard = MatrixStopGuard(content.ContentMatrixStopped, (marker, marker))
            snapshot = guard.paths
            guard.add_run(run)
            guard.add_run(run)
            exists.assert_not_called()
            guard.check()
        self.assertEqual(snapshot, (marker,))
        self.assertEqual(guard.paths, (marker, run / 'STOP'))
        self.assertEqual(exists.call_count, 2)

    def test_stop_preserves_each_callers_typed_outcome(self):
        marker = ROOT / 'build/unused-stop-fixture/STOP'
        for stopped in (content.ContentMatrixStopped, geometry.GeometryMatrixStopped):
            with self.subTest(stopped=stopped.__name__), patch.object(Path, 'exists', return_value=True):
                with self.assertRaises(stopped) as caught:
                    MatrixStopGuard(stopped, (marker,)).check()
                self.assertEqual(str(caught.exception), 'stop-file')

    def test_filesystem_failure_propagates_without_becoming_a_stop(self):
        marker = ROOT / 'build/unused-stop-fixture/STOP'
        error = PermissionError('fixture observation failed')
        with patch.object(Path, 'exists', side_effect=error):
            with self.assertRaises(PermissionError) as caught:
                MatrixStopGuard(content.ContentMatrixStopped, (marker,)).check()
        self.assertIs(caught.exception, error)


class MatrixStopFlowContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/matrix-stop-contract'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.sources = {}
        self.enterContext(patch('subprocess.Popen', side_effect=AssertionError('native execution')))

    def spec(self, module):
        if module is geometry:
            return ('imported', 'shell-v1'), 'room01sGeometry', 'geometryEligibility', 'geometryPairs', \
                'compare_room01s_geometry', module.GeometryMatrixStopped
        return ('reference', 'lean'), 'room01sContent', 'contentEligibility', 'contentPairs', \
            'compare_room01s_content', module.ContentMatrixStopped

    def rows(self, module, repeat=1):
        roles, field, eligibility, _, _, _ = self.spec(module)
        rows = []
        for index, role in enumerate(roles if repeat % 2 else reversed(roles)):
            run = self.base / module.__name__ / f'{repeat}-{role}'
            run.mkdir(parents=True)
            evidence = recipe_snapshot(run.name, 'direct2')
            row = dict(run=str(run.relative_to(ROOT)), runId=run.name,
                repeat=repeat, sequence=2*(repeat-1)+index+1,
                benchmarkSha256='b'*64, apkSha256=evidence['run']['binary']['sha256'],
                runControl=dict(status='complete', cleanup='stopped'))
            row[field] = role
            row[eligibility] = dict(eligible=True, facts=dict(geometry=role))
            self.sources[run] = deepcopy(row), evidence
            rows.append(row)
        return rows

    def read(self, run, budget, **kwargs):
        return deepcopy(self.sources[run])

    def pair(self, module, rows, **kwargs):
        collect = module.collect_geometry_pair if module is geometry else module.collect_content_pair
        return collect(rows, root=ROOT, repeat=rows[0]['repeat'], budget_ms=1000/72,
                       pinned_sha='a'*64, **kwargs)

    def close(self, module, report):
        close = module.close_geometry_cohort if module is geometry else module.close_content_cohort
        return close(report, root=ROOT)

    def report(self, module):
        _, _, _, pair_key, _, _ = self.spec(module)
        report = dict(status='complete', plannedRepeats=3, room='room01s', order='alternating',
            room01sRenderRecipes=['direct2'], eyeResolution='panel', budgetMs=1000/72,
            pinnedApks=dict(shared='a'*64), runs=[], **{pair_key: []})
        if module is geometry:
            report.update(geometryComparisonPolicy=module.POLICY,
                room01sGeometries=['imported', 'shell-v1'], room01sGeometry=None, room01sContent='lean')
        else:
            report.update(contentComparisonPolicy=module.POLICY,
                room01sContents=['reference', 'lean'], room01sContent=None)
        anchor = None
        for repeat in range(1, 4):
            rows = self.rows(module, repeat)
            pair, admitted = self.pair(module, rows, anchor=anchor)
            report['runs'].extend(rows)
            report[pair_key].append(pair)
            if anchor is None:
                anchor = admitted
        return report

    def test_stop_on_previous_run_during_next_read_is_terminal(self):
        for module in (content, geometry):
            with self.subTest(module=module.__name__):
                rows = self.rows(module)
                first, last = [ROOT / row['run'] for row in rows]
                def read_and_stop(run, budget, **kwargs):
                    result = self.read(run, budget, **kwargs)
                    if run == last:
                        (first / 'STOP').touch()
                    return result
                _, _, _, _, comparator, stopped = self.spec(module)
                with patch.object(module, 'read_matrix_row', side_effect=read_and_stop), \
                     patch.object(module, comparator, return_value=dict(admitted=True, wholeFrame={})):
                    with self.assertRaises(stopped):
                        self.pair(module, rows)

    def test_stop_during_comparison_is_terminal(self):
        for module in (content, geometry):
            with self.subTest(module=module.__name__):
                rows = self.rows(module)
                stop = ROOT / rows[0]['run'] / 'STOP'
                def compare_and_stop(*args):
                    stop.touch()
                    return dict(admitted=True, wholeFrame={})
                _, _, _, _, comparator, stopped = self.spec(module)
                with patch.object(module, 'read_matrix_row', side_effect=self.read), \
                     patch.object(module, comparator, side_effect=compare_and_stop):
                    with self.assertRaises(stopped):
                        self.pair(module, rows)

    def test_stop_on_prior_pair_during_last_cohort_read_is_terminal(self):
        for module in (content, geometry):
            with self.subTest(module=module.__name__):
                _, _, _, _, comparator, stopped = self.spec(module)
                with patch.object(module, 'read_matrix_row', side_effect=self.read), \
                     patch.object(module, comparator, return_value=dict(admitted=True, wholeFrame={})):
                    report = self.report(module)
                    first = ROOT / report['runs'][0]['run']
                    last = ROOT / report['runs'][-1]['run']
                    def read_and_stop(run, budget, **kwargs):
                        result = self.read(run, budget, **kwargs)
                        if run == last:
                            (first / 'STOP').touch()
                        return result
                    with patch.object(module, 'read_matrix_row', side_effect=read_and_stop):
                        with self.assertRaises(stopped):
                            self.close(module, report)

    def test_normal_closure_still_readmits_six_runs_and_preserves_report(self):
        for module in (content, geometry):
            with self.subTest(module=module.__name__):
                _, _, _, _, comparator, _ = self.spec(module)
                with patch.object(module, 'read_matrix_row', side_effect=self.read), \
                     patch.object(module, comparator, return_value=dict(admitted=True, wholeFrame={})):
                    report = self.report(module)
                    before = deepcopy(report)
                    with patch.object(module, 'read_matrix_row', side_effect=self.read) as read:
                        closed = self.close(module, report)
                    self.assertEqual(read.call_count, 6)
                    self.assertEqual(closed['status'], 'complete')
                    self.assertEqual(closed['observedPairs'], 3)
                    self.assertEqual(report, before)

    def test_path_rejection_precedes_observation_and_reader_errors_propagate(self):
        for module in (content, geometry):
            with self.subTest(module=module.__name__):
                rows = self.rows(module)
                bad = deepcopy(rows)
                bad[0]['run'] = '../outside-project'
                with patch.object(module, 'read_matrix_row', side_effect=AssertionError('unexpected read')):
                    with self.assertRaisesRegex(ValueError, 'escapes project root'):
                        self.pair(module, bad)
                error = OSError('fixture read failed')
                with patch.object(module, 'read_matrix_row', side_effect=error):
                    with self.assertRaises(OSError) as caught:
                        self.pair(module, rows)
                    self.assertIs(caught.exception, error)


if __name__ == '__main__':
    unittest.main()
