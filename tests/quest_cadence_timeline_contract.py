from pathlib import Path
import hashlib
import json
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from quest_cadence_timeline import analyze_run, parse_timeline


def report(second, *, pid=123, fields='Stale=0', minute=0):
    return f'10-30 10:{minute:02}:{second:02}.000 {pid} 7 I VrApi : FPS=73/72,{fields}'


class CadenceTimelineContract(unittest.TestCase):
    def test_pid_unknown_fields_and_no_false_zero(self):
        data = '\n'.join([report(0, pid=99, fields='Stale=8'), report(1, fields='App=4.5ms'),
                          report(2, fields='Stale=NaN,App=infms'), report(3, fields='Stale=0.5')])
        result = parse_timeline(data, 123, 2026)
        self.assertEqual(result['allReports']['reports'], 3)
        self.assertEqual(result['allReports']['staleKnownReports'], 0)
        self.assertIsNone(result['reports'][0]['stale'])
        self.assertEqual(result['reports'][0]['appMs'], 4.5)
        self.assertIsNone(result['reports'][1]['appMs'])
        self.assertIsNone(result['reports'][0]['clocks'])

    def test_units_fields_and_clocks(self):
        data = report(0, fields='Stale=1,App=6.5ms,CPU&GPU=7.2ms,TW=0.4ms,GPU%=0.45,Temp=41.0C/0.0C,CPU4/GPU=4/3,1920/492MHz')
        row = parse_timeline(data, 123, 2026)['reports'][0]
        self.assertEqual((row['appMs'], row['cpuAndGpuMs'], row['temperatureC']), (6.5, 7.2, 41))
        self.assertEqual(row['clocks']['gpuMHz'], 492)
        self.assertEqual(row['gpuReportedFraction'], .45)

    def test_heuristic_boundaries_and_event_spacing(self):
        data = '\n'.join(report(s, fields=f'Stale={int(s in (0,5,9,13,16,19))}') for s in range(20))
        result = parse_timeline(data, 123, 2026)
        self.assertEqual(result['allReports']['stalePositiveReports'], 6)
        self.assertEqual(result['selection']['stalePositiveReports'], 4)
        self.assertEqual(result['selection']['reports'], 12)
        self.assertFalse(result['selection']['measurementAligned'])
        self.assertEqual(result['selectedStaleSpacingSeconds'], [4,4,3])

    def test_clock_reversal_disables_selection_without_sorting_evidence(self):
        result = parse_timeline('\n'.join(report(s) for s in (0,15,10,20)),123,2026)
        self.assertFalse(result['ordered'])
        self.assertEqual(result['selection']['status'], 'unavailable')
        self.assertEqual(len(result['reports']), 4)
        self.assertEqual(result['issues'][0]['line'], 3)

    def test_midnight_is_not_host_timezone_dependent(self):
        data = '10-30 23:59:59.000 123 7 I VrApi : FPS=72/72,Stale=0\n10-31 00:00:01.000 123 7 I VrApi : FPS=72/72,Stale=0'
        result = parse_timeline(data,123,2026)
        self.assertEqual(result['reports'][1]['offsetSeconds'],2)
        self.assertTrue(result['ordered'])
        self.assertNotIn('+', result['reports'][0]['deviceWallTime'])

    def test_publication_and_lifecycle_not_invented_measurement_boundaries(self):
        data = '\n'.join(['10-30 10:00:00.000 123 7 I mDojoXR : gfx-profile publication=ok [1/26] data',
                         '10-30 10:00:00.001 123 7 I mDojoXR : gfx-profile publication=ok [2/26] data',
                         '10-30 10:00:01.000 123 7 I XR : XR_SESSION_STATE_VISIBLE -> XR_SESSION_STATE_FOCUSED'])
        result = parse_timeline(data,123,2026)
        self.assertEqual([r['kind'] for r in result['markers']],['profile-publication','xr-lifecycle'])
        self.assertFalse(result['selection']['measurementAligned'])
        self.assertEqual(result['selection']['status'],'unavailable')

    def test_symlink_cannot_substitute_evidence_outside_run(self):
        base = ROOT / 'build' / 'tmp'
        base.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base) as directory:
            parent = Path(directory)
            run = parent/'run'
            run.mkdir()
            (parent/'foreign.log').write_text(report(0))
            (run/'runtime.log').symlink_to(parent/'foreign.log')
            with self.assertRaisesRegex(ValueError, 'escapes run directory'):
                analyze_run(run, 2026)

    def test_invalid_pid_rejected(self):
        for pid in (0, -1, True, '123'):
            with self.subTest(pid=pid), self.assertRaises(ValueError):
                parse_timeline('', pid, 2026)

    def test_native_trace_joins_exact_measured_submissions_and_hashes(self):
        from quest_frame_trace_contract import fixture
        from quest_frame_trace import REQUEST
        base = ROOT / 'build' / 'tmp'
        base.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base) as directory:
            root = Path(directory)
            sources = {'runtime.log': report(0), 'process-id.txt': '123',
                'gfx-profile.json': json.dumps({'identity': {'deviceGeneration': 2},
                    'firstMeasuredSubmission': 181, 'lastObservedSubmission': 181}),
                'completed.json': '{}', 'request.json': json.dumps({'room': 'room02s2',
                    'runToken': 'a'*32, 'frameTrace': dict(REQUEST)}), 'apk.sha256': 'a'*64,
                'frame-trace.json': json.dumps(fixture())}
            for name, value in sources.items(): (root/name).write_text(value)
            result = analyze_run(root, 2026)
            self.assertEqual(result['nativeTrace']['measuredWindows'][0]['status'], 'complete')
            self.assertEqual(result['alignment']['runtimeLogUtcOffsetSeconds'], 0)
            self.assertEqual(result['alignment']['status'], 'unavailable-log-timezone')
            self.assertEqual(result['sourceSha256']['frame-trace.json'],
                             hashlib.sha256(sources['frame-trace.json'].encode()).hexdigest())
            # Explicit UTC labels permit a clock join; an unlabelled legacy log
            # must not acquire UTC merely because a request says so.
            (root/'runtime.log').write_text(report(0).replace(' 123 ', ' +0000 123 '))
            aligned = analyze_run(root, 2026)
            self.assertEqual(aligned['alignment']['status'], 'compatible-brackets')
            (root/'runtime.log').write_text(report(0).replace(' 123 ', ' +0100 123 '))
            self.assertEqual(analyze_run(root, 2026)['alignment']['status'], 'unavailable-log-timezone')

    def test_bytes_bound_and_no_evidence_mutation(self):
        base = ROOT / 'build' / 'tmp'
        base.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base) as directory:
            root = Path(directory)
            sources = {'runtime.log':report(0), 'process-id.txt':'123', 'gfx-profile.json':'{}',
                       'completed.json':'{}', 'request.json':'{}', 'apk.sha256':'a'*64}
            for name, value in sources.items(): (root/name).write_text(value)
            result = analyze_run(root,2026)
            self.assertEqual(result['alignment']['status'],'unavailable')
            for name,value in sources.items():
                self.assertEqual((root/name).read_text(), value)
                self.assertEqual(result['sourceSha256'][name], hashlib.sha256(value.encode()).hexdigest())
            (root/'runtime.log').write_text(report(1))
            changed = analyze_run(root,2026)
            self.assertNotEqual(result['sourceSha256']['runtime.log'],changed['sourceSha256']['runtime.log'])
            json.dumps(result, allow_nan=False)


if __name__ == '__main__':
    unittest.main()
