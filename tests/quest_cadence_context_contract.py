#!/usr/bin/env python3
"""UTC context membership, unknowns and input preservation across the real reader."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from quest_cadence_timeline import analyze_run
from quest_frame_trace import REQUEST
from quest_frame_trace_contract import fixture as trace_fixture
from quest_frame_cadence_contract import fixture as rows_fixture


class ContextContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT/'build/tmp'; parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        native = trace_fixture()
        native['rows'] = rows_fixture(200)
        # Realtime for2026-10-30T00:00:00Z; clocks differ by a known constant.
        from datetime import datetime, timezone
        base = int(datetime(2026, 10, 30, tzinfo=timezone.utc).timestamp())*1000000000
        native['anchors'] = [[90000000, base+90000000, 90000000],
                             [2200000000, base+2200000000, 2200000000]]
        for row in native['rows']:
            row.update(completedStep=row['acceptedSubmission'], rendererObserved=True,
                submitted=True, unwound=False, rendererOutcome=1, captureRequestNs=None,
                profileBefore=['measuring', 0, 180, 1], profileAfter=['measuring', 0, 180, 2], cpuPhases={})
            row['xr'].update(disposition=2, failureStage=0, nativeResult=0, shouldRender=True)
        payloads = {'request.json': {'room': 'room02s2', 'runToken': 'a'*32, 'frameTrace': dict(REQUEST)},
            'completed.json': {}, 'gfx-profile.json': {'identity': {'deviceGeneration': 1},
                'firstMeasuredSubmission': 10, 'lastObservedSubmission': 209}, 'frame-trace.json': native}
        for name, obj in payloads.items(): (self.root/name).write_text(json.dumps(obj))
        (self.root/'process-id.txt').write_text('123')
        (self.root/'apk.sha256').write_text('a'*64)
        (self.root/'runtime.log').write_text('\n'.join([
            '10-30 00:00:00.200 +0000 123 2 I VrApi : FPS=72/72,Stale=1',
            '10-30 00:00:01.400 +0000 123 2 I VrApi : FPS=73/72,Stale=1',
            '10-30 00:00:01.500 +0000 123 2 I VrApi : FPS=72/72,Stale=0']))

    def test_complete_stale_and_clean_contexts_use_same_policy(self):
        d = analyze_run(self.root, 2026)
        contexts = d['runtimeCadenceContexts']
        self.assertEqual([c['status'] for c in contexts], ['partial-lookback', 'complete-lookback', 'complete-lookback'])
        self.assertIsNone(contexts[0]['cadence'])
        self.assertEqual([c['stale'] for c in contexts[1:]], [1, 0])
        for context in contexts[1:]:
            p = context['cadence']['predictedTimeline']['pairs']
            self.assertGreater(p['usable'], 90)
            self.assertEqual(p['multiplePeriodAdvance'], 0)
            self.assertIn('not runtime report interval', context['scope'])

    def test_no_context_join_with_unknown_log_timezone(self):
        p = self.root/'runtime.log'; p.write_text(p.read_text().replace(' +0000', ''))
        d = analyze_run(self.root, 2026)
        self.assertEqual(d['runtimeCadenceContexts'], [])
        self.assertEqual(d['alignment']['status'], 'unavailable-log-timezone')

    def test_backwards_log_order_blocks_context_arithmetic(self):
        p = self.root/'runtime.log'; p.write_text('\n'.join(reversed(p.read_text().splitlines())))
        d = analyze_run(self.root, 2026)
        self.assertEqual(d['runtimeCadenceContexts'], [])
        self.assertEqual(d['alignment']['status'], 'unavailable-log-order')

    def test_all_analysis_inputs_stay_unchanged_and_trace_is_hashed(self):
        before = {p.name: p.read_bytes() for p in self.root.iterdir()}
        d = analyze_run(self.root, 2026)
        after = {p.name: p.read_bytes() for p in self.root.iterdir()}
        self.assertEqual(before, after)
        self.assertEqual(d['sourceSha256']['frame-trace.json'], hashlib.sha256(before['frame-trace.json']).hexdigest())


if __name__ == '__main__': unittest.main()
