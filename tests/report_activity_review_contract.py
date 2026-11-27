#!/usr/bin/env python3
"""Main-report activity review: opt-in, same admitted input, bounded and read-only."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
import weakref
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tests')]
import mdojo_session as reader
import recording_activity as activity
import report_session as report_tool
from desktop_demo_evidence_contract import recording_bytes


class ReportActivityReviewContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/contract-report-activity-review'
        parent.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(dir=parent)
        self.path = Path(self.temporary.name) / 'session.mdojoxr'
        self.raw = recording_bytes()
        self.path.write_bytes(self.raw)

    def tearDown(self):
        self.temporary.cleanup()

    def test_quiet_motion_contrast_reaches_recording_bound_json_prose_and_svg(self):
        from recording_activity_contract import quiet_hand_samples
        from reach_journey_contract import session_bytes
        frames = quiet_hand_samples()
        raw = session_bytes([{'time': frame.time, 'left': frame.left, 'right': frame.right,
                              'source': frame.source_kind} for frame in frames])
        self.path.write_bytes(raw)
        for flags in (['--json'], []):
            output, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(output), redirect_stderr(errors):
                code = report_tool.main([str(self.path), '--activity-review', *flags])
            self.assertEqual(code, 0, errors.getvalue())
            if flags:
                review = json.loads(output.getvalue())['activityReview']
                contrast = review['timeline']['reviewBookmarks']['quietMotionContrast']
                self.assertEqual(contrast['status'], 'available')
                self.assertEqual(contrast['rateDifferenceMps'], .25)
                self.assertEqual(contrast['quietWindow']['binIndex'], 1)
                self.assertEqual(contrast['motionWindow']['binIndex'], 4)
                self.assertEqual(review['recording']['sha256'], hashlib.sha256(raw).hexdigest())
            else:
                self.assertIn('Quiet/motion contrast: 0.25m/s difference', output.getvalue())
                self.assertIn('Quiet reference: 1-2s', output.getvalue())
                self.assertIn('Motion reference: 4-5s', output.getvalue())
            self.assertEqual(self.path.read_bytes(), raw)
            self.assertEqual(list(self.path.parent.iterdir()), [self.path])
        destination = self.path.parent / 'comparison.svg'
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            self.assertEqual(activity.main([str(self.path), '--format', 'svg', '--output', str(destination)]), 0)
        self.assertIn('Quiet/motion contrast: 0.25m/s difference', destination.read_text())
        self.assertIn(hashlib.sha256(raw).hexdigest(), destination.read_text())
        self.assertEqual(self.path.read_bytes(), raw)

    def test_quiet_bookmarks_reach_real_file_json_prose_and_bound_svg_export(self):
        from recording_activity_contract import quiet_hand_samples
        from reach_journey_contract import session_bytes
        import xml.etree.ElementTree as ET
        frames = quiet_hand_samples()
        raw = session_bytes([{'time': frame.time, 'left': frame.left, 'right': frame.right,
                              'source': frame.source_kind} for frame in frames])
        self.path.write_bytes(raw)
        before = {path.name: path.read_bytes() for path in self.path.parent.iterdir()}
        for flags in (['--json'], []):
            output, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(output), redirect_stderr(errors):
                code = report_tool.main([str(self.path), '--activity-review', *flags])
            self.assertEqual(code, 0, errors.getvalue())
            if flags:
                review = json.loads(output.getvalue())['activityReview']
                quiet = review['timeline']['reviewBookmarks']['quietHandWindows']
                self.assertEqual(review['recording']['sha256'], hashlib.sha256(raw).hexdigest())
                self.assertEqual([w['binIndex'] for w in quiet['windows']], [1, 3, 2])
            else:
                self.assertIn('Quiet hands 1: 1-2s', output.getvalue())
                self.assertIn('0m/s average paired travel', output.getvalue())
                self.assertIn('not continuous stillness or meditation quality', output.getvalue())
            self.assertEqual({path.name: path.read_bytes() for path in self.path.parent.iterdir()}, before)
        destination = self.path.parent / 'quiet-review.svg'
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            self.assertEqual(activity.main([str(self.path), '--format', 'svg', '--output', str(destination)]), 0)
        drawing = ET.fromstring(destination.read_text())
        metadata = json.loads(drawing.find('{http://www.w3.org/2000/svg}metadata').text)
        self.assertEqual(metadata['recording']['sha256'], hashlib.sha256(raw).hexdigest())
        self.assertEqual([item.get('data-quiet') for item in
                         drawing.findall('.//{http://www.w3.org/2000/svg}rect[@data-quiet]')], ['1', '3', '2'])
        self.assertEqual(self.path.read_bytes(), raw)
        self.assertEqual({p.name for p in self.path.parent.iterdir()}, {'session.mdojoxr', 'quiet-review.svg'})

    def test_hand_share_contrast_reaches_real_file_json_and_prose_without_writes(self):
        from recording_activity_contract import hand_share_samples
        from reach_journey_contract import session_bytes
        frames = hand_share_samples()
        raw = session_bytes([{'time': frame.time, 'left': frame.left, 'right': frame.right,
                              'source': frame.source_kind} for frame in frames])
        self.path.write_bytes(raw)
        before = {path.name: path.read_bytes() for path in self.path.parent.iterdir()}
        for flags in (['--json'], []):
            output, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(output), redirect_stderr(errors):
                code = report_tool.main([str(self.path), '--activity-review', *flags])
            self.assertEqual(code, 0, errors.getvalue())
            if flags:
                review = json.loads(output.getvalue())['activityReview']
                contrast = review['timeline']['reviewBookmarks']['handShareContrast']
                self.assertEqual(review['recording']['sha256'], hashlib.sha256(raw).hexdigest())
                self.assertEqual(contrast['status'], 'available')
                self.assertEqual(contrast['shareDifference'], .75)
                self.assertEqual(contrast['lowerOffHandShare']['binIndex'], 0)
                contrast['lowerOffHandShare']['binIndex'] = 99
            else:
                self.assertIn('Hand-share contrast: 75.0 percentage points', output.getvalue())
                self.assertIn('Lower off-hand share: 0-1s', output.getvalue())
                self.assertIn('not a balance score or training target', output.getvalue())
            self.assertEqual({path.name: path.read_bytes() for path in self.path.parent.iterdir()}, before)

    def test_default_has_no_activity_work_hash_or_output(self):
        with patch.object(activity, 'ActivityTimeline', side_effect=AssertionError('default timeline work')), \
             patch.object(reader.hashlib, 'sha256', side_effect=AssertionError('default digest work')):
            report = report_tool.read_report(self.path)
            result = report_tool.report_dict(self.path, report)
        self.assertNotIn('activityReview', result)

    def test_activity_only_rejects_input_changed_during_projection(self):
        finish = activity.ActivityTimeline.finish

        def replace_after_fold(timeline):
            result = finish(timeline)
            self.path.write_bytes(self.raw + b'changed after admitted read')
            return result

        with patch.object(activity.ActivityTimeline, 'finish', side_effect=replace_after_fold,
                          autospec=True), \
             self.assertRaisesRegex(reader.SessionFormatError, 'recording changed during activity review'):
            report_tool.read_report(self.path, include_activity_review=True)
        self.path.write_bytes(self.raw)
        output, errors = io.StringIO(), io.StringIO()
        with patch.object(activity.ActivityTimeline, 'finish', side_effect=replace_after_fold,
                          autospec=True), redirect_stdout(output), redirect_stderr(errors):
            code = report_tool.main([str(self.path), '--activity-review', '--json'])
        self.assertEqual(code, 1)
        self.assertEqual(output.getvalue(), '')
        self.assertIn('recording changed during activity review', errors.getvalue())

    def test_opt_in_shares_one_bounded_read_and_exact_input_identity(self):
        with patch.object(report_tool, 'read_session', wraps=report_tool.read_session) as read:
            report = report_tool.read_report(self.path, include_activity_review=True)
        read.assert_called_once_with(self.path, max_bytes=activity.MAX_RECORDING_BYTES,
                                     include_input_digest=True)
        result = report_tool.report_dict(self.path, report)['activityReview']
        self.assertEqual(result['schema'], 'mdojoxr.activityReview.v1')
        self.assertEqual(result['status'], 'available')
        self.assertEqual(result['recording']['sha256'], hashlib.sha256(self.raw).hexdigest())
        self.assertEqual(result['recording']['sessionId'], report.session_id)
        self.assertEqual(result['recording']['frames'], report.frames)
        session = reader.read_session(self.path)
        self.assertEqual(result['timeline'], activity.activity_timeline(reader.DecodedFrameSequence(session)))
        self.assertEqual(result['timeline']['reviewBookmarks']['maximumPerKind'], 3)
        self.assertEqual(self.path.read_bytes(), self.raw)
        self.assertEqual(list(self.path.parent.iterdir()), [self.path])

    def test_json_snapshot_does_not_alias_the_retained_activity(self):
        report = report_tool.read_report(self.path, include_activity_review=True)
        first = report_tool.report_dict(self.path, report)['activityReview']
        saved = json.loads(json.dumps(first))
        first['recording']['frames'] = -1
        first['timeline']['reviewBookmarks']['sampleGaps'].append({'invalid': True})
        first['timeline']['bins'].clear()
        self.assertEqual(report_tool.report_dict(self.path, report)['activityReview'], saved)

    def test_activity_and_optional_reach_share_one_projection_decode_pass(self):
        # Exclude integrity decoding: this contract measures duplicate projection
        # work after the actual shared reader has admitted the recording.
        session = reader.read_session(self.path, include_input_digest=True)
        decode = reader.parse_tracking_frame
        for reach in (False, True):
            with self.subTest(reach=reach):
                count = 0
                peak = 0
                live = weakref.WeakSet()

                def observed_decode(raw):
                    nonlocal count, peak
                    frame = decode(raw)
                    count += 1
                    live.add(frame)
                    peak = max(peak, len(live))
                    return frame

                with patch.object(report_tool, 'read_session', return_value=session), \
                     patch.object(report_tool, 'parse_tracking_frame', side_effect=observed_decode), \
                     patch.object(reader, 'parse_tracking_frame', side_effect=observed_decode):
                    report = report_tool.read_report(self.path, include_activity_review=True,
                                                     include_reach_practice=reach)
                self.assertEqual(count, len(session.frames) + 2,
                                 'activity review performed another recording-sized decode pass')
                self.assertLessEqual(peak, 4, 'review retained a decoded-frame collection')
                self.assertEqual(report.frames, len(session.frames))

    def test_partial_tail_withholds_activity_without_losing_partial_report(self):
        raw = self.raw + b'incomplete'
        self.path.write_bytes(raw)
        with patch.object(activity, 'ActivityTimeline', side_effect=AssertionError('partial timeline')):
            report = report_tool.read_report(self.path, include_activity_review=True)
        result = report_tool.report_dict(self.path, report)['activityReview']
        self.assertTrue(report.dropped_tail)
        self.assertEqual(report.frames, 421)
        self.assertEqual(result['status'], 'unavailable')
        self.assertEqual(result['reason'], 'incomplete-recording-tail')
        self.assertIsNone(result['timeline'])
        self.assertEqual(result['recording']['sha256'], hashlib.sha256(raw).hexdigest())
        self.assertEqual(self.path.read_bytes(), raw)

    def test_budget_and_growth_reject_before_decoding(self):
        for grown in (False, True):
            with self.subTest(growth=grown):
                opened = io.BytesIO(self.raw + (b'x' if grown else b''))
                budget = len(self.raw) if grown else len(self.raw) - 1
                with patch.object(activity, 'MAX_RECORDING_BYTES', budget), \
                     patch.object(Path, 'open', return_value=opened), \
                     patch.object(reader, '_parse_session_header',
                                  side_effect=AssertionError('oversized bytes reached decoder')), \
                     self.assertRaisesRegex(reader.SessionFormatError, 'byte budget'):
                    report_tool.read_report(self.path, include_activity_review=True)
        self.assertEqual(self.path.read_bytes(), self.raw)

    def test_incremental_activity_failure_uses_report_error_boundary(self):
        output, errors = io.StringIO(), io.StringIO()
        with patch.object(activity.ActivityTimeline, 'observe', side_effect=ValueError('invalid span')), \
             redirect_stdout(output), redirect_stderr(errors):
            code = report_tool.main([str(self.path), '--activity-review', '--json'])
        self.assertEqual(code, 1)
        self.assertEqual(output.getvalue(), '')
        self.assertIn('activity review unavailable: invalid span', errors.getvalue())
        self.assertEqual(self.path.read_bytes(), self.raw)

    def test_empty_recording_produces_no_invented_bookmarks(self):
        self.path.write_bytes(self.raw[:reader.HEADER_SIZE])
        report = report_tool.read_report(self.path, include_activity_review=True)
        result = report_tool.report_dict(self.path, report)['activityReview']
        self.assertEqual(result['status'], 'available')
        self.assertFalse(result['timeline']['available'])
        self.assertEqual(result['timeline']['reviewBookmarks']['motionWindows'], [])
        self.assertEqual(result['timeline']['reviewBookmarks']['sampleGaps'], [])

    def test_corrupt_recording_cannot_publish_review(self):
        raw = bytearray(self.raw)
        raw[-1] ^= 1
        self.path.write_bytes(raw)
        with self.assertRaises(reader.SessionFormatError):
            report_tool.read_report(self.path, include_activity_review=True)

    def test_cli_json_and_prose_are_explicit_and_read_only(self):
        for extra in (['--json'], []):
            output, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(output), redirect_stderr(errors):
                code = report_tool.main([str(self.path), '--activity-review', *extra])
            self.assertEqual(code, 0, errors.getvalue())
            if extra:
                self.assertEqual(json.loads(output.getvalue())['activityReview']['status'], 'available')
            else:
                self.assertIn('Activity review', output.getvalue())
                self.assertIn('first recorded sample', output.getvalue())
                self.assertIn('not a technique score', output.getvalue())
            self.assertEqual(self.path.read_bytes(), self.raw)
            self.assertEqual(list(self.path.parent.iterdir()), [self.path])

    def test_prose_explains_motion_coverage_and_gap_semantics(self):
        from recording_activity_contract import sample
        timeline = activity.activity_timeline([sample(0.),
            sample(.0625, right=(.4, 1.1, -.4)), sample(2.0625)])
        output = io.StringIO()
        with redirect_stdout(output):
            report_tool.print_activity_review({'status': 'available', 'timeline': timeline})
        prose = output.getvalue()
        for expected in ('paired travel', 'jointly observed', 'comparable', 'sample spacing',
                         'not tracking-loss duration'):
            self.assertIn(expected, prose)

    def test_activity_and_reach_practice_compose_without_another_read(self):
        with patch.object(report_tool, 'read_session', wraps=report_tool.read_session) as read:
            report = report_tool.read_report(self.path, include_activity_review=True,
                                             include_reach_practice=True)
        self.assertEqual(read.call_count, 1)
        result = report_tool.report_dict(self.path, report)
        self.assertIn('reachPractice', result)
        self.assertEqual(result['activityReview']['status'], 'available')

    def test_comparison_only_svg_cannot_silently_drop_activity_request(self):
        with patch.object(report_tool, 'read_report', side_effect=AssertionError('incompatible read')), \
             redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
            report_tool.main([str(self.path), '--activity-review', '--reach-practice-svg',
                              '--reach-practice-baseline', str(self.path)])
        self.assertEqual(error.exception.code, 2)


if __name__ == '__main__':
    unittest.main()
