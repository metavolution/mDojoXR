#!/usr/bin/env python3
"""Contracts for native cadence identity, clock ambiguity and bounded evidence."""
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from quest_frame_trace import SCHEMA, LIVE_SCHEMA, REQUEST, validate_request, validate_trace, summarize_trace, read_trace_bytes
from check_quest_automated_test import member_digests


def fixture():
    return {'schema': SCHEMA, 'runToken': 'a'*32,
        'scope': 'room02s2-synthetic-render-only-zero-projection-layers',
        'clock': 'FrameCpuClock-steady-nanoseconds',
        'anchors': [[100, 1000105, 110], [400, 1000405, 410]],
        'anchorLayout': ['monotonicBeforeNs', 'realtimeUnixNs', 'monotonicAfterNs'],
        'hostLayout': ['start', 'sessionBegin', 'sessionEnd', 'renderBegin', 'renderEnd', 'end'],
        'xrCallLayout': ['waitBegin', 'waitEnd', 'beginBegin', 'beginEnd', 'endBegin', 'endEnd'],
        'profileLayout': ['status', 'windowIndex', 'warmed', 'measured'],
        'cpuPhaseLayout': ['seconds', 'entered', 'completed'],
        'capacity': 16384, 'dropped': 0, 'finished': True,
        'rows': [{'attempt': 1, 'device': 2, 'completedStep': 5, 'acceptedSubmission': 181,
            'hostNs': [120, 160, 170, 180, 230, 250], 'captureRequestNs': None,
            'profileBefore': ['warming', 0, 180, 0], 'profileAfter': ['measuring', 0, 180, 1],
            'rendererObserved': True, 'submitted': True, 'unwound': False,
            'rendererOutcome': 1, 'cpuPhases': {'queue-submit': [.001, 1, 1]},
            'retiredGpu': {'submission': 179, 'seconds': .004},
            'xr': {'callsNs': [125, 140, 145, 150, 210, 220], 'predictedDisplayTimeXr': 7777,
                'predictedDisplayPeriodXr': 13888888, 'projectionSubmitted': False,
                'shouldRender': True, 'disposition': 2, 'failureStage': 0, 'nativeResult': 0}}]}


class TraceContract(unittest.TestCase):
    @staticmethod
    def live_with_origins():
        d = fixture()
        d.update(schema=LIVE_SCHEMA, scope='live-openxr-projection-no-pixel-evidence',
                 viewOrigins='per-row-submitted-origins', pixelCoverage='unknown')
        row = d['rows'][0]
        row['viewOrigins'] = ['live_openxr', 'live_openxr']
        row['xr'].update(frameBegun=False, shouldRender=True, projectionSubmitted=True,
                         disposition=3, locatedViewCount=2, acquiredImageCount=2,
                         waitedImageCount=2, submittedImageCount=2, releasedImageCount=2)
        return d

    def test_live_origins_require_submitted_observed_rows_and_known_vocabulary(self):
        d = self.live_with_origins()
        validate_trace(d, 'a'*32, live=True)
        for origins in ([], ['live_openxr']*3, ['not-a-source'], [False], 'live_openxr'):
            bad = deepcopy(d); bad['rows'][0]['viewOrigins'] = origins
            with self.subTest(origins=origins), self.assertRaises(ValueError):
                validate_trace(bad, 'a'*32, live=True)
        for field in ('rendererObserved', 'submitted'):
            bad = deepcopy(d); bad['rows'][0][field] = False
            bad['rows'][0]['acceptedSubmission'] = None
            with self.subTest(field=field), self.assertRaises(ValueError):
                validate_trace(bad, 'a'*32, live=True)
        bad = deepcopy(d); del bad['rows'][0]['viewOrigins']
        with self.assertRaises(ValueError): validate_trace(bad, 'a'*32, live=True)
        bad = deepcopy(d); bad['viewOrigins'] = 'unknown'
        with self.assertRaises(ValueError): validate_trace(bad, 'a'*32, live=True)
        bad['rows'][0].pop('viewOrigins')
        validate_trace(bad, 'a'*32, live=True)  # historical v2 remains unknown
        bad = deepcopy(d); bad['rows'][0]['viewOrigins'] = ['live_openxr']
        with self.assertRaisesRegex(ValueError, 'cover submitted projection'):
            validate_trace(bad, 'a'*32, live=True)
        bad['rows'][0]['xr']['locatedViewCount'] = 1
        with self.assertRaisesRegex(ValueError, 'cover submitted projection'):
            validate_trace(bad, 'a'*32, live=True)  # two submitted images, one view

    def test_live_mixed_origins_do_not_enter_cadence_pairs(self):
        d = self.live_with_origins()
        second = deepcopy(d['rows'][0]); second.update(attempt=2, acceptedSubmission=182,
            hostNs=[260, 280, 290, 300, 340, 350], viewOrigins=['live_openxr', 'synthetic_diagnostic'])
        second['xr'].update(callsNs=[265, 270, 275, 278, 320, 330], predictedDisplayTimeXr=7777+13888888)
        third = deepcopy(d['rows'][0]); third.update(attempt=3, acceptedSubmission=183,
            hostNs=[360, 365, 370, 375, 385, 400], viewOrigins=['live_openxr', 'live_openxr'])
        third['xr'].update(callsNs=[361, 362, 363, 364, 390, 395], predictedDisplayTimeXr=7777+2*13888888)
        d['rows'].extend([second, third])
        summary = summarize_trace(d, 'a'*32, live=True)
        cadence = summary['wholeRunCadence']
        self.assertEqual(cadence['predictedTimeline']['pairs']['usable'], 0)
        self.assertEqual(cadence['predictedTimeline']['unknownReasons'], {'origin-not-all-live': 2})
        self.assertEqual(cadence['originCoverage']['status'], 'partial')
        self.assertEqual(cadence['originCoverage']['rows']['mixed'], 1)
        self.assertEqual(cadence['originCoverage']['includedRows'], 2)
        self.assertEqual(summary['liveProjection']['originCounts']['mixed'], 1)
        self.assertEqual(summary['phaseScope'], 'submitted-all-live-openxr-projection-rows')
        self.assertEqual(summary['phaseIncludedRows'], 2)
        self.assertEqual(summary['phaseMs']['hostAttempt']['count'], 2)
        self.assertNotIn('betweenAttempts', summary['phaseMs'])
        window = {'identity': {'deviceGeneration': 2}, 'firstMeasuredSubmission': 181,
                  'lastObservedSubmission': 183}
        measured = summarize_trace(d, 'a'*32, [window], live=True)['measuredWindows'][0]
        self.assertEqual(measured['metricRows'], 2)
        self.assertEqual([r['attempt'] for r in measured['worstAttempts']], [1, 3])
        second['viewOrigins'] = ['unknown', 'live_openxr']
        self.assertEqual(summarize_trace(d, 'a'*32, live=True)['liveProjection']['originCounts']['partialUnknown'], 1)

    def test_live_projection_is_separate_and_retirement_is_joined_by_identity(self):
        d = fixture()
        d.update(schema=LIVE_SCHEMA, scope='live-openxr-projection-no-pixel-evidence',
                 viewOrigins='unknown', pixelCoverage='unknown')
        xr = d['rows'][0]['xr']
        xr.update(frameBegun=False, shouldRender=True, projectionSubmitted=True,
                  disposition=3, locatedViewCount=2, acquiredImageCount=2,
                  waitedImageCount=2, submittedImageCount=2, releasedImageCount=2)
        with self.assertRaises(ValueError): validate_trace(d, 'a'*32)
        report = summarize_trace(d, 'a'*32, live=True)['liveProjection']
        self.assertEqual((report['submittedRows'], report['joinedSubmissionRows'],
                          report['joinedRetirementRows']), (1, 1, 0))
        d['rows'][0]['retiredGpu']['submission'] = 181
        self.assertEqual(summarize_trace(d, 'a'*32, live=True)['liveProjection']['joinedRetirementRows'], 0)
        later = deepcopy(d['rows'][0]); later.update(attempt=2, hostNs=[260, 280, 290, 300, 340, 350],
            acceptedSubmission=None, submitted=False, rendererObserved=False, xr=None)
        d['rows'][0]['retiredGpu'] = None
        d['rows'].append(later)
        self.assertEqual(summarize_trace(d, 'a'*32, live=True)['liveProjection']['joinedRetirementRows'], 1)
        duplicate = deepcopy(later)
        duplicate.update(attempt=3, hostNs=[360, 370, 380, 390, 400, 410])
        d['rows'].append(duplicate)
        self.assertEqual(summarize_trace(d, 'a'*32, live=True)['liveProjection']['joinedRetirementRows'], 0)
        d['rows'].pop()
        later['device'] = 3
        self.assertEqual(summarize_trace(d, 'a'*32, live=True)['liveProjection']['joinedRetirementRows'], 0)
        for field, value in [('submittedImageCount', 1), ('frameBegun', True),
                             ('disposition', 2), ('releasedImageCount', 3),
                             ('failureStage', 11), ('nativeResult', -1)]:
            bad = deepcopy(d); bad['rows'][0]['xr'][field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                validate_trace(bad, 'a'*32, live=True)
        bad = deepcopy(d); bad['pixelCoverage'] = 'both-eyes'
        with self.assertRaises(ValueError): validate_trace(bad, 'a'*32, live=True)
        bad = deepcopy(d); bad['schema'] = SCHEMA
        bad['scope'] = 'synthetic-render-only-zero-projection-layers'
        with self.assertRaises(ValueError): validate_trace(bad, 'a'*32)
        with self.assertRaises(ValueError): validate_trace(bad, 'a'*32, live=True)

    def test_live_cadence_never_bridges_a_zero_layer_frame(self):
        d = fixture()
        d.update(schema=LIVE_SCHEMA, scope='live-openxr-projection-no-pixel-evidence',
                 viewOrigins='unknown', pixelCoverage='unknown')
        xr = d['rows'][0]['xr']
        xr.update(frameBegun=False, shouldRender=True, projectionSubmitted=True,
                  disposition=3, locatedViewCount=2, acquiredImageCount=2,
                  waitedImageCount=2, submittedImageCount=2, releasedImageCount=2)
        later = deepcopy(d['rows'][0])
        later.update(attempt=2, acceptedSubmission=182, hostNs=[260, 280, 290, 300, 340, 350])
        later['xr'].update(callsNs=[265, 270, 275, 278, 320, 330],
                           projectionSubmitted=False, disposition=2,
                           predictedDisplayTimeXr=7777+13888888)
        d['rows'].append(later)
        cadence = summarize_trace(d, 'a'*32, live=True)['wholeRunCadence']['predictedTimeline']
        self.assertEqual(cadence['pairs']['usable'], 0)
        self.assertEqual(cadence['unknownReasons']['missing-projection-submission'], 1)

    def test_current_and_retired_submission_are_distinct(self):
        d = fixture()
        self.assertEqual(validate_trace(d, 'a'*32)['acceptedSubmissions'], 1)
        window = {'identity': {'deviceGeneration': 2}, 'firstMeasuredSubmission': 181,
                  'lastObservedSubmission': 181}
        report = summarize_trace(d, 'a'*32, [window])
        self.assertEqual(report['measuredWindows'][0]['status'], 'complete')
        window['identity']['deviceGeneration'] = 1
        self.assertEqual(summarize_trace(d, 'a'*32, [window])['measuredWindows'][0]['status'], 'incomplete')

    def test_missing_unsubmitted_identity_is_not_fabricated(self):
        d = fixture()
        r = d['rows'][0]
        r.update(acceptedSubmission=None, submitted=False, rendererObserved=False, xr=None,
                 cpuPhases={}, retiredGpu=None)
        self.assertEqual(validate_trace(d, 'a'*32)['acceptedSubmissions'], 0)

    def test_overflow_and_unfinished_are_incomplete(self):
        for key, value in [('dropped', 1), ('finished', False)]:
            d = fixture(); d[key] = value
            self.assertFalse(validate_trace(d, 'a'*32)['complete'])

    def test_bad_identity_clock_and_storage_rejected(self):
        mutations = [lambda d: d.update(runToken='b'*32), lambda d: d.update(capacity=0),
            lambda d: d['rows'][0].update(acceptedSubmission=True),
            lambda d: d['rows'][0].update(submitted=False),
            lambda d: d['rows'][0].update(hostNs=[120, 180, 160, 190, 230, 250]),
            lambda d: d['rows'][0]['xr'].update(callsNs=[125, 140, 145, 150, 210, 999]),
            lambda d: d['rows'][0]['xr'].update(projectionSubmitted=True),
            lambda d: d['rows'][0].update(cpuPhases={'bad': [float('nan'), 1, 1]})]
        for mutation in mutations:
            d = fixture(); mutation(d)
            with self.subTest(mutation=mutation), self.assertRaises(ValueError): validate_trace(d, 'a'*32)

    def test_duplicate_queue_identity_rejected(self):
        d = fixture()
        r = deepcopy(d['rows'][0]); r.update(attempt=2, hostNs=[260, 280, 290, 300, 340, 350], xr=None)
        d['rows'].append(r)
        with self.assertRaisesRegex(ValueError, 'duplicate'): validate_trace(d, 'a'*32)

    def test_wall_discontinuity_never_invents_mapping(self):
        d = fixture(); d['anchors'][1][1] += 1000
        r = summarize_trace(d, 'a'*32)
        self.assertEqual(r['clockAlignment']['status'], 'discontinuous-or-drifting')
        self.assertIsNone(r['clockAlignment']['offsetBoundsNs'])

    def test_xr_time_is_not_host_clock_and_phase_tails_not_summed(self):
        d = fixture()
        r = summarize_trace(d, 'a'*32)
        self.assertEqual(r['phaseMs']['xrWait']['mean'], .000015)
        self.assertEqual(r['clockAlignment']['offsetBoundsNs'], [999995, 1000005])
        self.assertNotIn('deadlineMisses', r)

    def test_only_short_room02s2_requests_admitted(self):
        validate_request({})
        good = {'frameTrace': dict(REQUEST), 'room': 'room02s2', 'profileWindows': 2}
        validate_request(good)
        validate_request({**good, 'room': 'room03a', 'profileWindows': 5})
        with self.assertRaises(ValueError):
            validate_request({**good, 'profileWindows': 5})
        d = fixture()
        d['scope'] = 'synthetic-render-only-zero-projection-layers'
        d['rows'][0]['profileBefore'][1] = 4
        validate_trace(d, 'a'*32)
        d['rows'][0]['profileBefore'][1] = 5
        with self.assertRaises(ValueError): validate_trace(d, 'a'*32)
        for key, value in [('room', 'room02s1'), ('profileWindows', 40), ('profileWindows', True),
                           ('frameTrace', {'schema': SCHEMA, 'runtimeLogUtcOffsetSeconds': False})]:
            d = deepcopy(good); d[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError): validate_request(d)

    def test_trace_bytes_are_sealed_and_required(self):
        parent = ROOT/'build/tmp'; parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            root = Path(temp)
            from check_quest_automated_test import MEMBERS
            for name in MEMBERS: (root/name).write_text('{}')
            (root/'request.json').write_text(json.dumps({'frameTrace': dict(REQUEST)}))
            with self.assertRaises(OSError): member_digests(root)
            p = root/'frame-trace.json'; p.write_text(json.dumps(fixture()))
            first = member_digests(root)['frame-trace.json']
            p.write_text(p.read_text()+'\n')
            self.assertNotEqual(first, member_digests(root)['frame-trace.json'])

    def test_trace_symlink_cannot_escape_before_hashing(self):
        parent = ROOT/'build/tmp'; parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            base = Path(temp); root = base/'run'; root.mkdir()
            (root/'request.json').write_text(json.dumps({'frameTrace': dict(REQUEST)}))
            (base/'foreign.json').write_text('{}')
            (root/'frame-trace.json').symlink_to(base/'foreign.json')
            with self.assertRaisesRegex(ValueError, 'escapes run'): member_digests(root)

    def test_trace_reader_keeps_its_own_byte_limit(self):
        parent = ROOT/'build/tmp'; parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            p = Path(temp)/'trace.json'; p.write_bytes(b' ' * 1024)
            self.assertEqual(len(read_trace_bytes(p, 1024)), 1024)
            p.write_bytes(b' ' * 1025)
            with self.assertRaisesRegex(ValueError, 'byte limit'): read_trace_bytes(p, 1024)


if __name__ == '__main__': unittest.main()
