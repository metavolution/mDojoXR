#!/usr/bin/env python3
"""Clock-domain and delayed-submission contracts for cold cadence analysis."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from quest_frame_cadence import characterize_cadence


def fixture(count=6):
    rows = []
    for i in range(count):
        start = 100000000 + i*10000000
        rows.append({'attempt': i+1, 'device': 1, 'acceptedSubmission': 10+i,
            'hostNs': [start, start+2200000, start+2300000, start+2400000,
                       start+2800000, start+3000000],
            'xr': {'callsNs': [start+100000, start+2100000, start+2120000,
                              start+2130000, start+2850000, start+2900000],
                   'predictedDisplayTimeXr': 1000000000000+i*10000000,
                   'predictedDisplayPeriodXr': 10000000, 'projectionSubmitted': False},
            'retiredGpu': {'submission': 10+i-2, 'seconds': (i-1)*.001} if i>=2 else None})
    return rows


class CadenceContract(unittest.TestCase):
    def test_all_live_cohort_excludes_synthetic_mixed_and_unknown(self):
        rows = fixture()
        origins = [['live_openxr', 'live_openxr'], ['live_openxr', 'live_openxr'],
                   ['synthetic_diagnostic', 'synthetic_diagnostic'],
                   ['live_openxr', 'synthetic_diagnostic'], None, ['live_openxr', 'live_openxr']]
        for row, source in zip(rows, origins):
            row.update(rendererObserved=True, submitted=True, viewOrigins=source)
            row['xr']['projectionSubmitted'] = True
        r = characterize_cadence(rows, rows, require_projection=True, require_live_origin=True)
        self.assertEqual(r['predictedTimeline']['pairs']['usable'], 1)
        self.assertEqual(r['predictedTimeline']['unknownReasons'], {'origin-not-all-live': 4})
        self.assertEqual(r['predictedTimeline']['periodMs']['count'], 3)
        self.assertEqual(r['originCoverage']['status'], 'partial')
        self.assertEqual(r['originCoverage']['includedRows'], 3)
        self.assertEqual(r['originCoverage']['rows']['allSynthetic'], 1)
        self.assertEqual(r['originCoverage']['rows']['mixed'], 1)
        self.assertEqual(r['originCoverage']['rows']['unknown'], 1)
        rows[0]['submitted'] = False
        self.assertEqual(characterize_cadence(rows, rows, require_live_origin=True)['originCoverage']['rows']['unknown'], 2)

    def test_delayed_gpu_joins_original_submission_not_observer(self):
        rows = fixture()
        r = characterize_cadence(rows[:3], rows)
        self.assertEqual(r['gpuUnknownRows'], 0)
        self.assertEqual(r['gpuCommandMs']['count'], 3)
        self.assertEqual(r['gpuCommandMs']['mean'], 2)
        self.assertEqual([x['gpuCommandMs'] for x in r['largestHostElapsedWithoutXrWait']], [1, 2, 3])

    def test_host_xr_and_gpu_clocks_remain_distinct(self):
        rows = fixture()
        r = characterize_cadence(rows[:3], rows)
        self.assertEqual(r['predictedTimeline']['advanceMs']['mean'], 10)
        self.assertEqual(r['hostElapsedWithoutXrWaitMs']['mean'], 1)
        self.assertAlmostEqual(r['sessionMs']['mean'], .1)
        self.assertAlmostEqual(r['renderMs']['mean'], .4)
        self.assertNotIn('deadlineMisses', r)

    def test_multiple_prediction_advance_does_not_count_dropped_frames(self):
        rows = fixture(3)
        rows[1]['xr']['predictedDisplayTimeXr'] += 20000000
        rows[2]['xr']['predictedDisplayTimeXr'] += 20000000
        p = characterize_cadence(rows, rows)['predictedTimeline']
        self.assertEqual(p['pairs']['multiplePeriodAdvance'], 1)
        self.assertEqual(p['pairs']['approximatelyOnePeriod'], 1)
        self.assertEqual(p['events'][0]['advanceXrNs'], 30000000)

    def test_no_join_across_recovered_device_or_attempt_gap(self):
        for field, value, reason in [('device', 2, 'device-generation-boundary'),
                ('attempt', 99, 'intervening-host-attempts'),
                ('acceptedSubmission', 99, 'missing-or-nonconsecutive-submission')]:
            rows = fixture(2); rows[1][field] = value
            r = characterize_cadence(rows, rows)['predictedTimeline']
            self.assertEqual(r['pairs']['usable'], 0)
            self.assertEqual(r['unknownReasons'], {reason: 1})

    def test_missing_prediction_period_and_wait_remain_unknown(self):
        rows = fixture(2)
        rows[1]['xr']['predictedDisplayPeriodXr'] = None
        rows[1]['xr']['callsNs'][0:2] = [None, None]
        r = characterize_cadence(rows, rows)
        self.assertEqual(r['predictedTimeline']['coverage'], 'partial')
        self.assertEqual(r['predictedTimeline']['pairs']['unknown'], 1)
        self.assertEqual(r['hostElapsedWithoutXrWaitMs']['count'], 1)
        self.assertIsNone(r['gpuCommandMs'])
        self.assertEqual(r['gpuUnknownRows'], 2)

    def test_period_transition_is_not_a_stall(self):
        rows = fixture(2); rows[1]['xr']['predictedDisplayPeriodXr'] = 13888889
        r = characterize_cadence(rows, rows)['predictedTimeline']
        self.assertEqual(r['pairs']['periodChanged'], 1)
        self.assertEqual(r['pairs']['multiplePeriodAdvance'], 0)

    def test_small_period_jitter_preserves_unit_advance(self):
        rows = fixture(2); rows[1]['xr']['predictedDisplayPeriodXr'] += 10
        self.assertEqual(characterize_cadence(rows, rows)['predictedTimeline']['pairs']['approximatelyOnePeriod'], 1)

    def test_backwards_prediction_is_retained_even_if_period_changed(self):
        rows = fixture(2)
        rows[1]['xr'].update(predictedDisplayTimeXr=1, predictedDisplayPeriodXr=13888889)
        r = characterize_cadence(rows, rows)['predictedTimeline']
        self.assertEqual(r['pairs']['nonIncreasing'], 1)
        self.assertLess(r['events'][0]['advanceXrNs'], 0)

    def test_conflicting_gpu_retirements_are_not_picked_selectively(self):
        rows = fixture()
        extra = deepcopy(rows[2]); extra['retiredGpu']['seconds'] = .1
        r = characterize_cadence(rows[:1], rows+[extra])
        self.assertEqual(r['gpuConflictingRows'], 1)
        self.assertEqual(r['gpuUnknownRows'], 1)
        self.assertIsNone(r['gpuCommandMs'])

    def test_identical_duplicate_retirements_do_not_duplicate_samples(self):
        rows = fixture()
        r = characterize_cadence(rows[:1], rows+[deepcopy(rows[2])])
        self.assertEqual(r['gpuConflictingRows'], 0)
        self.assertEqual(r['gpuCommandMs']['count'], 1)

    def test_retirement_must_follow_its_unique_owner(self):
        for observer in (0, 1):  # owner is attempt 2
            rows = fixture()
            rows[3]['retiredGpu'] = None
            rows[observer]['retiredGpu'] = {'submission': 11, 'seconds': .001}
            report = characterize_cadence([rows[1]], rows)
            self.assertEqual(report['gpuConflictingRows'], 1)
            self.assertEqual(report['gpuMissingRows'], 0)
            self.assertIsNone(report['gpuCommandMs'])

    def test_distinct_observers_cannot_retire_the_same_submission_twice(self):
        rows = fixture()
        rows[3]['retiredGpu'] = deepcopy(rows[2]['retiredGpu'])
        report = characterize_cadence(rows[:1], rows)
        self.assertEqual(report['gpuConflictingRows'], 1)
        self.assertIsNone(report['gpuCommandMs'])

    def test_reused_submission_identity_is_not_an_unambiguous_owner(self):
        rows = fixture()
        rows[1]['acceptedSubmission'] = rows[0]['acceptedSubmission']
        report = characterize_cadence(rows[:1], rows)
        self.assertEqual(report['gpuConflictingRows'], 1)
        self.assertIsNone(report['gpuCommandMs'])

    def test_missing_and_unavailable_gpu_are_distinct(self):
        rows = fixture()
        rows[2]['retiredGpu']['seconds'] = None
        rows[3]['retiredGpu'] = None
        report = characterize_cadence(rows[:2], rows)
        self.assertEqual(report['gpuUnknownRows'], 2)
        self.assertEqual(report['gpuUnavailableRows'], 1)
        self.assertEqual(report['gpuMissingRows'], 1)
        self.assertEqual(report['gpuConflictingRows'], 0)

    def test_live_coverage_counts_excluded_attempts(self):
        rows = fixture(5)
        for row in rows:
            row.update(rendererObserved=True, submitted=True, viewOrigins=['live_openxr']*2)
            row['xr']['projectionSubmitted'] = True
        rows[1]['xr']['projectionSubmitted'] = False
        rows[2]['xr'] = None
        rows[3]['viewOrigins'] = ['live_openxr', 'synthetic_diagnostic']
        report = characterize_cadence(rows, rows, require_projection=True, require_live_origin=True)
        self.assertEqual(report['coverageScope'], 'all-selected-attempt-rows')
        self.assertEqual((report['zeroProjectionLayerRows'], report['unknownXrRows']), (1, 1))
        self.assertEqual((report['originCoverage']['includedRows'],
                          report['originCoverage']['excludedOriginRows'],
                          report['originCoverage']['excludedProjectionRows']), (2, 1, 2))
        self.assertEqual(report['predictedTimeline']['pairs']['usable'], 0)

    def test_original_window_excludes_later_capture_hitch(self):
        rows = fixture()
        rows[5]['xr']['predictedDisplayTimeXr'] += 30000000
        all_run = characterize_cadence(rows, rows)
        measured = characterize_cadence(rows[:3], rows)
        self.assertEqual(all_run['predictedTimeline']['pairs']['multiplePeriodAdvance'], 1)
        self.assertEqual(measured['predictedTimeline']['pairs']['multiplePeriodAdvance'], 0)

    def test_empty_selection_is_unknown_not_zero_duration(self):
        r = characterize_cadence([], fixture())
        self.assertEqual(r['predictedTimeline']['coverage'], 'insufficient')
        self.assertIsNone(r['predictedTimeline']['advanceMs'])
        self.assertIsNone(r['hostElapsedWithoutXrWaitMs'])
        self.assertIsNone(r['gpuCommandMs'])

    def test_analysis_does_not_mutate_input(self):
        rows = fixture(); before = deepcopy(rows)
        characterize_cadence(rows, rows)
        self.assertEqual(rows, before)


if __name__ == '__main__': unittest.main()
