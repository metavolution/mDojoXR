#!/usr/bin/env python3
"""Opt-in journey review over one admitted/decode stream; no native claims."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import mdojo_session as reader
import reach_journey
import reach_observation
import recording_activity
import report_session
from compare_reach_practice_contract import recording
from reach_journey_contract import (checkpoint_samples, practice_reference_samples,
                                    post_readiness_samples, readiness_samples, session_bytes)


class ReportJourneyContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/contract-report-reach-journey'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / 'session.mdojoxr'
        self.raw = recording(left=(-.4, 0, -.4))
        self.path.write_bytes(self.raw)

    def invoke(self, *args):
        stdout, stderr = io.StringIO(), io.StringIO()
        with redirect_stdout(stdout), redirect_stderr(stderr):
            status = report_session.main([str(self.path), *map(str, args)])
        return status, stdout.getvalue(), stderr.getvalue()

    def test_default_has_no_journey_fold_hash_or_output(self):
        with (patch.object(reach_journey, 'ReachJourney', side_effect=AssertionError('default journey')),
             patch.object(reach_observation, 'build_reach_map_from_frames', side_effect=AssertionError('default map')),
             patch.object(reader.hashlib, 'sha256', side_effect=AssertionError('default digest'))):
            report = report_session.read_report(self.path)
            result = report_session.report_dict(self.path, report)
        self.assertIsNone(report.reach_journey)
        self.assertNotIn('reachJourney', result)

    def test_opt_in_matches_standalone_with_one_bounded_read(self):
        with patch.object(report_session, 'read_session', wraps=report_session.read_session) as read:
            report = report_session.read_report(self.path, include_reach_journey=True)
        read.assert_called_once_with(self.path, max_bytes=reach_journey.MAX_RECORDING_BYTES,
                                     include_input_digest=True)
        self.assertEqual(report.reach_journey, reach_journey.read_journey(self.path))
        self.assertEqual(report_session.report_dict(self.path, report)['reachJourney'], report.reach_journey)
        self.assertEqual(self.path.read_bytes(), self.raw)
        self.assertEqual(list(self.path.parent.iterdir()), [self.path])

    def test_observation_readiness_reuses_report_fold_and_propagates_copied_bookmarks(self):
        raw = session_bytes(readiness_samples(left_delay=80))
        self.path.write_bytes(raw)
        with (patch.object(report_session, 'read_session', wraps=report_session.read_session) as read,
              patch.object(reach_observation, 'build_reach_map_from_frames',
                           wraps=reach_observation.build_reach_map_from_frames) as fold,
              patch.object(report_session, 'parse_tracking_frame', wraps=reader.parse_tracking_frame) as decode):
            report = report_session.read_report(self.path, include_reach_journey=True)
        self.assertEqual((read.call_count, fold.call_count, decode.call_count), (1, 1, 401))
        snapshot = report_session.report_dict(self.path, report)['reachJourney']['observationReadiness']
        self.assertEqual(snapshot, reach_journey.read_journey(self.path)['observationReadiness'])
        self.assertEqual(snapshot['readyAt']['frameIndex'], 400)
        snapshot['gateCrossings'].clear()
        snapshot['gates'][0]['observedSeconds'] = -1
        snapshot['readyAt']['frameIndex'] = -1
        retained = report.reach_journey['observationReadiness']
        self.assertEqual(len(retained['gateCrossings']), 3)
        self.assertEqual(retained['gates'][0]['observedSeconds'], 20.)
        self.assertEqual(retained['readyAt']['frameIndex'], 400)
        status, stdout, stderr = self.invoke('--reach-journey', '--json')
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(json.loads(stdout)['reachJourney']['observationReadiness']['status'], 'ready')
        status, stdout, stderr = self.invoke('--reach-journey')
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('All observation gates first met at 25.000s; frame 400', stdout)
        self.assertEqual(self.path.read_bytes(), raw)

    def test_post_readiness_recap_reuses_report_stream_and_publishes_independent_facts(self):
        samples = post_readiness_samples()
        raw = session_bytes(samples)
        self.path.write_bytes(raw)
        with (patch.object(report_session, 'read_session', wraps=report_session.read_session) as read,
              patch.object(reach_observation, 'build_reach_map_from_frames',
                           wraps=reach_observation.build_reach_map_from_frames) as fold,
              patch.object(report_session, 'parse_tracking_frame', wraps=reader.parse_tracking_frame) as decode):
            report = report_session.read_report(self.path, include_reach_journey=True)
        self.assertEqual((read.call_count, fold.call_count, decode.call_count), (1, 1, len(samples)))
        snapshot = report_session.report_dict(self.path, report)['reachJourney']['postReadinessExploration']
        self.assertEqual(snapshot, reach_journey.read_journey(self.path)['postReadinessExploration'])
        snapshot['readyAt']['frameIndex'] = -1
        snapshot['lanes'][0]['newlyObservedRegions'] = -1
        snapshot['bookmarks'].clear()
        retained = report.reach_journey['postReadinessExploration']
        self.assertEqual(retained['readyAt']['frameIndex'], 320)
        self.assertEqual(retained['lanes'][0]['newlyObservedRegions'], 2)
        self.assertEqual(len(retained['bookmarks']), 3)
        status, stdout, stderr = self.invoke('--reach-journey', '--json')
        self.assertEqual((status, stderr), (0, ''))
        recap = json.loads(stdout)['reachJourney']['postReadinessExploration']
        self.assertEqual([row['newlyObservedRegions'] for row in recap['lanes']], [2]*3)
        status, stdout, stderr = self.invoke('--reach-journey')
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Exploration after observation readiness: available', stdout)
        self.assertEqual(self.path.read_bytes(), raw)

    def test_mirrored_milestones_flow_into_opt_in_report_and_are_isolated(self):
        report = report_session.read_report(self.path, include_reach_journey=True)
        snapshot = report_session.report_dict(self.path, report)['reachJourney']
        paired = snapshot['mirroredMilestones']
        self.assertEqual(paired['pairedRegions'], 1)
        self.assertEqual(paired, reach_journey.read_journey(self.path)['mirroredMilestones'])
        paired['milestones'][0]['leftFirstVisit']['region'] = 'mutated'
        self.assertEqual(report.reach_journey['mirroredMilestones']['milestones'][0]
                         ['leftFirstVisit']['region'], 'front-left mid')
        status, stdout, _ = self.invoke('--reach-journey', '--json')
        self.assertEqual(status, 0)
        self.assertEqual(json.loads(stdout)['reachJourney']['mirroredMilestones']['pairedRegions'], 1)
        status, stdout, _ = self.invoke('--reach-journey')
        self.assertEqual(status, 0)
        self.assertIn('Mirrored pairs observed: 1/20', stdout)
        self.assertIn('not a coordination grade', stdout)

    def test_coverage_checkpoints_share_existing_report_read_and_are_deep_copied(self):
        self.path.write_bytes(session_bytes(checkpoint_samples(5)))
        with (patch.object(report_session, 'read_session', wraps=report_session.read_session) as read,
              patch.object(reach_observation, 'build_reach_map_from_frames',
                           wraps=reach_observation.build_reach_map_from_frames) as fold,
              patch.object(report_session, 'parse_tracking_frame', wraps=reader.parse_tracking_frame) as decode):
            report = report_session.read_report(self.path, include_reach_journey=True)
        self.assertEqual(read.call_count, 1)
        self.assertEqual(fold.call_count, 1)
        self.assertEqual(decode.call_count, 50)
        snapshot = report_session.report_dict(self.path, report)['reachJourney']['coverageCheckpoints']
        self.assertEqual(snapshot, reach_journey.read_journey(self.path)['coverageCheckpoints'])
        self.assertEqual(len(snapshot['checkpoints']), 3)
        snapshot['checkpoints'][0]['frameIndex'] = -1
        snapshot['nextCheckpoints'].clear()
        self.assertEqual(report.reach_journey['coverageCheckpoints']['checkpoints'][0]['frameIndex'], 47)
        self.assertEqual(len(report.reach_journey['coverageCheckpoints']['nextCheckpoints']), 3)
        status, stdout, stderr = self.invoke('--reach-journey', '--json')
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(len(json.loads(stdout)['reachJourney']['coverageCheckpoints']['checkpoints']), 3)
        status, stdout, stderr = self.invoke('--reach-journey')
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Coverage checkpoint — mirrored: 5/20 regions', stdout)
        self.assertIn('Next left review landmark: 5/10 regions observed', stdout)

    def test_unavailable_report_evidence_cannot_publish_coverage_checkpoints(self):
        raw = session_bytes(checkpoint_samples())
        for data in (raw + b'tail', session_bytes([{**s, 'source': i % 2}
                                                  for i, s in enumerate(checkpoint_samples())])):
            self.path.write_bytes(data)
            report = report_session.read_report(self.path, include_reach_journey=True)
            progress = report.reach_journey['coverageCheckpoints']
            self.assertEqual(progress['status'], 'unavailable')
            self.assertIsNone(progress['observedRegions'])
            self.assertEqual(progress['checkpoints'], [])
            self.assertEqual(progress['nextCheckpoints'], [])
            readiness = report.reach_journey['observationReadiness']
            self.assertEqual(readiness['status'], 'unavailable')
            self.assertEqual(readiness['gateCrossings'], [])
            self.assertIsNone(readiness['readyAt'])
            recap = report.reach_journey['postReadinessExploration']
            self.assertEqual(recap['status'], 'unavailable')
            self.assertEqual((recap['lanes'], recap['bookmarks'], recap['readyAt']), ([], [], None))

    def test_practice_references_share_report_stream_policy_and_independent_snapshots(self):
        self.path.write_bytes(session_bytes(practice_reference_samples()))
        with (patch.object(report_session, 'read_session', wraps=report_session.read_session) as read,
              patch.object(reach_observation, 'build_reach_map_from_frames',
                           wraps=reach_observation.build_reach_map_from_frames) as fold,
              patch.object(report_session, 'parse_tracking_frame', wraps=reader.parse_tracking_frame) as decode):
            report = report_session.read_report(self.path, include_reach_journey=True, include_reach_practice=True)
        self.assertEqual((read.call_count, fold.call_count, decode.call_count), (1, 1, 384))
        snapshot = report_session.report_dict(self.path, report)['reachJourney']['practiceReferences']
        self.assertEqual(snapshot, reach_journey.read_journey(self.path)['practiceReferences'])
        self.assertEqual([{k: v for k, v in card.items()
                           if k not in ('referenceFirstVisit', 'sourceCardIndex')}
                          for card in snapshot['cards']], report.reach_practice['cards'])
        snapshot['cards'][0]['referenceFirstVisit']['frameIndex'] = -1
        snapshot['cards'][0]['bodyFrameDirection']['x'] = 999
        retained = report.reach_journey['practiceReferences']['cards'][0]
        self.assertEqual(retained['referenceFirstVisit']['frameIndex'], 103)
        self.assertNotEqual(retained['bodyFrameDirection']['x'], 999)
        status, stdout, stderr = self.invoke('--reach-journey', '--json')
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(len(json.loads(stdout)['reachJourney']['practiceReferences']['cards']), 3)
        status, stdout, stderr = self.invoke('--reach-journey')
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Recorded reference — right: right mid; frame 103', stdout)

    def test_partial_mixed_and_unready_reports_cannot_publish_practice_references(self):
        samples = practice_reference_samples()
        for data, status in ((session_bytes(samples) + b'tail', 'unavailable'),
                              (session_bytes([{**s, 'source': i % 2} for i, s in enumerate(samples)]),
                               'unavailable'),
                              (session_bytes(samples[:100]), 'still-sampling')):
            self.path.write_bytes(data)
            report = report_session.read_report(self.path, include_reach_journey=True)
            review = report.reach_journey['practiceReferences']
            self.assertEqual(review['status'], status)
            self.assertEqual(review['cards'], [])

    def test_all_optional_consumers_share_one_current_map_and_decode_stream(self):
        admitted = reader.read_session(self.path, include_input_digest=True)
        alias = self.path.parent / 'alias.mdojoxr'
        alias.symlink_to(self.path)
        for practice in (False, True):
            for activity in (False, True):
                for comparison in (False, True):
                    with self.subTest(practice=practice, activity=activity, comparison=comparison), \
                         patch.object(report_session, 'read_session', return_value=admitted) as read, \
                         patch.object(report_session, 'parse_tracking_frame', wraps=reader.parse_tracking_frame) as decode, \
                         patch.object(reach_observation, 'read_session', side_effect=AssertionError('duplicate read')), \
                         patch.object(reach_observation, 'parse_tracking_frame', side_effect=AssertionError('duplicate decode')), \
                         patch.object(reach_observation, 'build_reach_map_from_frames',
                                      wraps=reach_observation.build_reach_map_from_frames) as fold:
                        report = report_session.read_report(self.path, include_reach_journey=True,
                            include_reach_practice=practice, include_activity_review=activity,
                            reach_practice_baseline=alias if comparison else None,
                            include_reach_discoveries=comparison)
                    self.assertEqual(read.call_count, 1)
                    self.assertEqual(decode.call_count, len(admitted.frames))
                    self.assertEqual(fold.call_count, 1)
                    self.assertEqual(report.frames, len(admitted.frames))
                    self.assertEqual(report.reach_journey['visitedRegions'], {'left': 1, 'right': 1})

    def test_partial_preserves_main_report_without_creating_a_journey(self):
        self.path.write_bytes(self.raw + b'tail')
        with patch.object(reach_journey.ReachJourney, 'observe', side_effect=AssertionError('partial observation')):
            report = report_session.read_report(self.path, include_reach_journey=True)
        self.assertTrue(report.dropped_tail)
        self.assertEqual(report.frames, 421)
        journey = report.reach_journey
        self.assertEqual((journey['status'], journey['reason']),
                         ('unavailable', 'incomplete-recording-tail'))
        self.assertEqual(journey['firstVisits'], [])
        self.assertIsNone(journey['visitedRegions'])
        self.assertIsNone(journey['observedSeconds'])
        self.assertEqual(journey['recording']['sha256'], hashlib.sha256(self.raw + b'tail').hexdigest())

    def test_mixed_sources_withhold_journey_without_discarding_source_stats(self):
        self.path.write_bytes(recording(source=lambda i: int(i > 210), left=(-.4, 0, -.4)))
        report = report_session.read_report(self.path, include_reach_journey=True)
        self.assertEqual(report.frames, 421)
        self.assertEqual(report.source_transition_count, 1)
        self.assertEqual(report.reach_journey['reason'], 'mixed-tracking-sources')
        self.assertEqual(report.reach_journey['firstVisits'], [])
        self.assertIsNone(report.reach_journey['visitedRegions'])
        self.assertEqual(report.reach_journey['recording']['sourceKinds'], [0, 1])

    def test_empty_and_gap_only_inputs_do_not_invent_visits(self):
        for raw in (self.raw[:reader.HEADER_SIZE], recording(step=.2)):
            self.path.write_bytes(raw)
            report = report_session.read_report(self.path, include_reach_journey=True)
            self.assertEqual(report.reach_journey['firstVisits'], [])
            self.assertEqual(report.reach_journey['visitedRegions'], {'left': 0, 'right': 0})

    def test_json_snapshot_is_independent_of_retained_journey(self):
        report = report_session.read_report(self.path, include_reach_journey=True)
        first = report_session.report_dict(self.path, report)['reachJourney']
        expected = deepcopy(first)
        first['firstVisits'][0]['region'] = 'changed'
        first['recording']['sourceKinds'].clear()
        first['policy']['maximumFirstVisits'] = -1
        self.assertEqual(report_session.report_dict(self.path, report)['reachJourney'], expected)

    def test_budget_rejection_and_combined_limit_are_reader_owned(self):
        for activity_limit, journey_limit in ((len(self.raw)-1, len(self.raw)+1),
                                              (len(self.raw)+1, len(self.raw)-1)):
            with patch.object(recording_activity, 'MAX_RECORDING_BYTES', activity_limit), \
                 patch.object(reach_journey, 'MAX_RECORDING_BYTES', journey_limit), \
                 patch.object(reader, '_parse_session_header', side_effect=AssertionError('decoded oversized input')):
                with self.assertRaisesRegex(reader.SessionFormatError, 'byte budget'):
                    report_session.read_report(self.path, include_reach_journey=True,
                                               include_activity_review=True)

    def test_mutation_after_projection_cannot_publish_a_report(self):
        finish = reach_journey.ReachJourney.finish
        def changed(observer, observation):
            result = finish(observer, observation)
            self.path.write_bytes(recording(session_id=99))
            return result
        with patch.object(reach_journey.ReachJourney, 'finish', new=changed):
            with self.assertRaisesRegex(reader.SessionFormatError, 'recording changed'):
                report_session.read_report(self.path, include_reach_journey=True)

    def test_observer_failure_stays_inside_cli_error_boundary(self):
        with patch.object(reach_journey.ReachJourney, 'observe', side_effect=ValueError('invalid span')):
            status, stdout, stderr = self.invoke('--reach-journey', '--json')
        self.assertEqual((status, stdout), (1, ''))
        self.assertIn('reach journey unavailable: invalid span', stderr)

    def test_cli_json_and_prose_expose_only_opted_in_journey(self):
        status, stdout, _ = self.invoke('--json')
        self.assertEqual(status, 0)
        self.assertNotIn('reachJourney', json.loads(stdout))
        status, stdout, _ = self.invoke('--reach-journey', '--json')
        self.assertEqual(status, 0)
        self.assertEqual(json.loads(stdout)['reachJourney']['visitedRegions'], {'left': 1, 'right': 1})
        status, stdout, _ = self.invoke('--reach-journey')
        self.assertEqual(status, 0)
        self.assertIn('Reach journey: available', stdout)
        self.assertIn('front-left mid', stdout)
        self.assertEqual(self.path.read_bytes(), self.raw)

    def test_comparison_only_svg_rejects_journey_before_io(self):
        with (patch.object(report_session, 'read_session', side_effect=AssertionError('unexpected IO')),
              redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO())):
            with self.assertRaises(SystemExit) as failure:
                report_session.main([str(self.path), '--reach-journey', '--reach-practice-svg',
                                     '--reach-practice-baseline', str(self.path)])
        self.assertEqual(failure.exception.code, 2)


if __name__ == '__main__':
    unittest.main()
