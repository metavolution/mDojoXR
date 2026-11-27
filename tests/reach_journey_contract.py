#!/usr/bin/env python3
"""First-visit provenance, continuity and bounded presentation; no native claims."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import reach_journey
import reach_map
import reach_observation
import reach_practice
from mdojo_session import (CHUNK_FTR_FMT, CHUNK_HDR_FMT, FRAME_FMT_V1, HEADER_FMT,
                           SessionFormatError, parse_tracking_frame, read_session)
from compare_reach_practice_contract import recording


def session_bytes(samples):
    frames = []
    for index, sample in enumerate(samples):
        values = [index, sample['time'], index * 50_000_000]
        values += [0, 0, 0, 0, 0, 0, 1]
        values += [*sample.get('left', (-.4, 0, -.4)), 0, 0, 0, 1]
        values += [*sample.get('right', (.4, 0, -.4)), 0, 0, 0, 1]
        values += [sample.get('head_tracked', 1), sample.get('left_tracked', 1),
                   sample.get('right_tracked', 1), sample.get('source', 1)] + [0.] * 10
        frames.append(struct.pack(FRAME_FMT_V1, *values) + bytes(8))
    header = struct.pack(HEADER_FMT, b'MDOJOXR1', 2, 0, 73, 160, 0x01020304, bytes(24))
    if not frames:
        return header
    payload = b''.join(frames)
    crc = zlib.crc32(payload)
    return (header + struct.pack(CHUNK_HDR_FMT, b'CHNK', len(frames), 0,
                                (len(frames)-1)*50_000_000, crc, bytes(12)) +
            payload + struct.pack(CHUNK_FTR_FMT, b'CHND', crc))


def checkpoint_samples(region_count=20):
    """Exact 1/16-second dwell over mirrored cells; authored observation only."""
    samples = []
    for sector, band in list(reach_map.ENVELOPE_CELL_RANK)[:region_count]:
        left = reach_map.cell_direction(sector, band)
        right = reach_map.cell_direction(reach_map.mirror_sector(sector), band)
        for _ in range(10):
            samples.append(dict(time=100 + len(samples)/16, left=left, right=right))
    return samples


def practice_reference_samples():
    """Four observed references, sufficient exposure, no left-hand reach dwell."""
    samples = []
    for sector, band in ((1, 1), (2, 1), (0, 2), (7, 0)):
        for _ in range(96):
            samples.append(dict(time=100 + len(samples)/16, left=(0, 0, 0),
                                right=reach_map.cell_direction(sector, band)))
    return samples


def readiness_samples(count=401, left_delay=0):
    """Exact binary fractions make observed-time gate samples unambiguous."""
    return [dict(time=100 + i/16, left_tracked=int(i >= left_delay)) for i in range(count)]


def post_readiness_samples():
    """Two new mirrored regions after readiness, then revisit the original one."""
    samples = readiness_samples(321)
    for sector, band in ((6, 1), (0, 2), (7, 1)):
        for _ in range(10):
            samples.append(dict(time=100 + len(samples)/16,
                                left=reach_map.cell_direction(sector, band),
                                right=reach_map.cell_direction(reach_map.mirror_sector(sector), band)))
    return samples


class JourneyContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/contract-reach-journey'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / 'session.mdojoxr'
        self.path.write_bytes(recording(left=(-.4, 0, -.4)))

    def invoke(self, *args):
        stdout, stderr = io.StringIO(), io.StringIO()
        with redirect_stdout(stdout), redirect_stderr(stderr):
            status = reach_journey.main([str(self.path), *map(str, args)])
        return status, stdout.getvalue(), stderr.getvalue()

    def test_first_visits_match_shared_final_coverage_and_are_unique(self):
        result = reach_journey.read_journey(self.path)
        session = read_session(self.path)
        reach = reach_map.build_reach_map(session.frames)
        self.assertEqual(result['visitedRegions'], {'left': 1, 'right': 1})
        self.assertEqual([(v['hand'], v['region']) for v in result['firstVisits']],
                         [('left', 'front-left mid'), ('right', 'front-right mid')])
        self.assertEqual(result['observedSeconds'], dict(left=reach.left.tracked_seconds,
            right=reach.right.tracked_seconds, bilateral=reach.bilateral_tracked_seconds))
        self.assertEqual(result['durationSeconds'], reach.duration)
        for visit in result['firstVisits']:
            self.assertGreaterEqual(visit['dwellSeconds'], reach_map.VISITED_SECONDS)
            self.assertLessEqual(visit['elapsedSeconds'], .55 + 1e-9)
            self.assertAlmostEqual(visit['elapsedSeconds'], visit['frameIndex'] * .05)
        self.assertEqual(result['recording']['sha256'], reach_journey.file_digest(self.path))

    def test_readiness_first_crossings_have_exact_source_frames_and_three_bookmark_bound(self):
        self.path.write_bytes(session_bytes(readiness_samples()))
        result = reach_journey.read_journey(self.path)
        readiness = result['observationReadiness']
        self.assertEqual(readiness['schema'], reach_journey.READINESS_SCHEMA)
        self.assertEqual(readiness['status'], 'ready')
        self.assertEqual(readiness['blockingGates'], [])
        self.assertEqual([(b['gate'], b['frameIndex'], b['elapsedSeconds'], b['observedSeconds'])
                          for b in readiness['gateCrossings']],
                         [('bilateral', 32, 2., 2.), ('left', 320, 20., 20.), ('right', 320, 20., 20.)])
        self.assertEqual(readiness['readyAt'], dict(frameIndex=320, elapsedSeconds=20.,
                                                  sourceTimeSeconds=120.))
        self.assertEqual(readiness['gates'], result['practiceReferences']['readiness']['gates'])
        self.assertEqual(len(readiness['gateCrossings']), readiness['policy']['maximumBookmarks'])
        self.assertEqual(result['recording']['sha256'], reach_journey.file_digest(self.path))

    def test_readiness_tracks_asymmetric_observation_and_explains_remaining_seconds(self):
        self.path.write_bytes(session_bytes(readiness_samples(400, left_delay=80)))
        before = reach_journey.read_journey(self.path)['observationReadiness']
        self.assertEqual(before['status'], 'still-sampling')
        self.assertEqual(before['blockingGates'], ['left'])
        self.assertEqual(before['gates'][0]['remainingObservedSeconds'], 1/16)
        self.assertIsNone(before['readyAt'])
        self.path.write_bytes(session_bytes(readiness_samples(401, left_delay=80)))
        ready = reach_journey.read_journey(self.path)['observationReadiness']
        self.assertEqual([(b['gate'], b['frameIndex']) for b in ready['gateCrossings']],
                         [('bilateral', 112), ('right', 320), ('left', 400)])
        self.assertEqual(ready['readyAt'], dict(frameIndex=400, elapsedSeconds=25.,
                                               sourceTimeSeconds=125.))

    def test_independently_observed_hands_do_not_invent_joint_readiness(self):
        samples = [dict(time=i/16, right_tracked=0) for i in range(321)]
        samples += [dict(time=100+i/16, left_tracked=0) for i in range(321)]
        self.path.write_bytes(session_bytes(samples))
        readiness = reach_journey.read_journey(self.path)['observationReadiness']
        self.assertEqual(readiness['status'], 'still-sampling')
        self.assertEqual(readiness['blockingGates'], ['bilateral'])
        self.assertEqual([(b['gate'], b['frameIndex']) for b in readiness['gateCrossings']],
                         [('left', 320), ('right', 641)])
        self.assertEqual(readiness['gates'][2]['remainingObservedSeconds'], 2.)
        self.assertIsNone(readiness['readyAt'])

    def test_readiness_elapsed_bookmarks_include_gaps_but_observed_totals_do_not(self):
        samples = [dict(time=i/16) for i in range(161)]
        samples += [dict(time=100+i/16) for i in range(161)]
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        readiness = result['observationReadiness']
        self.assertEqual(readiness['readyAt'], dict(frameIndex=321, elapsedSeconds=110.,
                                                  sourceTimeSeconds=110.))
        self.assertEqual(result['observedSeconds'], dict(left=20., right=20., bilateral=20.))
        self.assertEqual([b['observedSeconds'] for b in readiness['gateCrossings']], [2., 20., 20.])
        self.path.write_bytes(session_bytes([dict(time=i*.2) for i in range(200)]))
        gaps = reach_journey.read_journey(self.path)['observationReadiness']
        self.assertEqual(gaps['gateCrossings'], [])
        self.assertEqual(gaps['blockingGates'], ['left', 'right', 'bilateral'])

    def test_readiness_empty_and_unavailable_inputs_cannot_publish_ready_bookmarks(self):
        self.path.write_bytes(session_bytes([]))
        empty = reach_journey.read_journey(self.path)['observationReadiness']
        self.assertEqual(empty['status'], 'empty-recording')
        self.assertEqual(empty['gateCrossings'], [])
        self.assertIsNone(empty['readyAt'])
        samples = readiness_samples()
        for raw in (session_bytes(samples) + b'tail',
                    session_bytes([{**s, 'source': i % 2} for i, s in enumerate(samples)])):
            self.path.write_bytes(raw)
            session = read_session(self.path, include_input_digest=True)
            observer = reach_journey.ReachJourney()
            result = observer.finish(reach_observation.session_observation(
                session, self.path, on_update=observer.observe))['observationReadiness']
            self.assertEqual(result['status'], 'unavailable')
            self.assertEqual((result['gates'], result['blockingGates'], result['gateCrossings']),
                             ([], [], []))
            self.assertIsNone(result['readyAt'])

    def test_readiness_copies_gate_and_bookmark_facts_and_rejects_missing_provenance(self):
        self.path.write_bytes(session_bytes(readiness_samples()))
        result = reach_journey.read_journey(self.path)
        readiness = result['observationReadiness']
        readiness['gates'][0]['observedSeconds'] = -1
        self.assertEqual(result['practiceReferences']['readiness']['gates'][0]['observedSeconds'], 25.)
        readiness['readyAt']['frameIndex'] = -1
        self.assertEqual(readiness['gateCrossings'][-1]['frameIndex'], 320)
        fresh = reach_journey.read_journey(self.path)
        self.assertEqual(fresh['observationReadiness']['readyAt']['frameIndex'], 320)
        with self.assertRaisesRegex(ValueError, 'does not match shared gate'):
            reach_journey.observation_readiness({}, fresh['practiceReferences']['readiness'], 'available')

    def test_readiness_json_prose_and_svg_publish_the_same_replay_bookmarks(self):
        raw = session_bytes(readiness_samples(left_delay=80))
        self.path.write_bytes(raw)
        svg = self.path.parent / 'readiness.svg'
        status, stdout, stderr = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        readiness = json.loads(stdout)['observationReadiness']
        self.assertEqual(readiness['readyAt']['frameIndex'], 400)
        root = ET.fromstring(svg.read_text())
        marks = root.findall('.//{http://www.w3.org/2000/svg}path[@class="observation-readiness"]')
        self.assertEqual([m.attrib['data-gate'] for m in marks], ['bilateral', 'right', 'left'])
        self.assertIn('frame 400', ET.tostring(marks[-1], encoding='unicode'))
        self.assertIn('not ability or wall-time deadlines', svg.read_text())
        status, stdout, stderr = self.invoke()
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Observation readiness: ready', stdout)
        self.assertIn('All observation gates first met at 25.000s; frame 400', stdout)
        self.assertEqual(self.path.read_bytes(), raw)

    def test_changed_input_after_readiness_projection_is_rejected_before_svg_output(self):
        original = reach_journey.observation_readiness
        def changed(*args, **kwargs):
            result = original(*args, **kwargs)
            self.path.write_bytes(session_bytes([]))
            return result
        svg = self.path.parent / 'changed.svg'
        with patch.object(reach_journey, 'observation_readiness', side_effect=changed):
            status, stdout, _ = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stdout), (2, ''))
        self.assertFalse(svg.exists())

    def test_post_readiness_counts_and_first_per_lane_bookmarks_are_bounded_and_replayable(self):
        self.path.write_bytes(session_bytes(post_readiness_samples()))
        result = reach_journey.read_journey(self.path)
        recap = result['postReadinessExploration']
        self.assertEqual(recap['schema'], reach_journey.POST_READINESS_SCHEMA)
        self.assertEqual(recap['status'], 'available')
        self.assertEqual(recap['readyAt']['frameIndex'], 320)
        self.assertEqual(recap['lanes'], [dict(lane=lane, regionsAtReadiness=1,
            newlyObservedRegions=2, totalObservedRegions=3) for lane in ('left', 'right', 'mirrored')])
        self.assertEqual([(b['lane'], b['frameIndex'], b['elapsedSeconds'], b['sourceTimeSeconds'])
                          for b in recap['bookmarks']],
                         [(lane, 328, 20.5, 120.5) for lane in ('left', 'right', 'mirrored')])
        paired = recap['bookmarks'][-1]
        self.assertEqual((paired['region'], paired['mirroredRegion']), ('left mid', 'right mid'))
        self.assertEqual(len(recap['bookmarks']), recap['policy']['maximumBookmarks'])
        self.path.write_bytes(session_bytes(post_readiness_samples()[:-10]))
        self.assertEqual(reach_journey.read_journey(self.path)['postReadinessExploration'], recap)

    def test_post_readiness_boundary_includes_crossings_on_the_ready_sample(self):
        samples = readiness_samples(313)
        for sector, band, count in ((6, 1, 8), (0, 2, 10)):
            for _ in range(count):
                samples.append(dict(time=100+len(samples)/16,
                    left=reach_map.cell_direction(sector, band),
                    right=reach_map.cell_direction(reach_map.mirror_sector(sector), band)))
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        self.assertTrue(any(v['frameIndex'] == 320 for v in result['firstVisits']))
        recap = result['postReadinessExploration']
        for row in recap['lanes']:
            self.assertEqual((row['regionsAtReadiness'], row['newlyObservedRegions'],
                              row['totalObservedRegions']), (2, 1, 3))
        self.assertEqual([b['frameIndex'] for b in recap['bookmarks']], [328]*3)
        self.assertEqual([b['region'] for b in recap['bookmarks']], ['front high']*3)

    def test_post_readiness_crossing_can_include_dwell_before_readiness(self):
        samples = readiness_samples(317)
        for _ in range(10):
            samples.append(dict(time=100+len(samples)/16,
                                left=reach_map.cell_direction(6, 1),
                                right=reach_map.cell_direction(2, 1)))
        self.path.write_bytes(session_bytes(samples))
        recap = reach_journey.read_journey(self.path)['postReadinessExploration']
        self.assertEqual([b['frameIndex'] for b in recap['bookmarks']], [324]*3)
        self.assertEqual([row['regionsAtReadiness'] for row in recap['lanes']], [1]*3)
        self.assertIn('Some dwell may precede readiness', recap['limits'])

    def test_post_readiness_pair_completion_uses_later_mirrored_hand_crossing(self):
        samples = readiness_samples(321)
        for i in range(20):
            samples.append(dict(time=100+len(samples)/16,
                left=reach_map.cell_direction(6, 1),
                right=reach_map.cell_direction(1 if i < 10 else 2, 1)))
        self.path.write_bytes(session_bytes(samples))
        recap = reach_journey.read_journey(self.path)['postReadinessExploration']
        self.assertEqual([(b['lane'], b['frameIndex']) for b in recap['bookmarks']],
                         [('left', 328), ('right', 338), ('mirrored', 338)])
        self.assertEqual([row['newlyObservedRegions'] for row in recap['lanes']], [1]*3)

    def test_post_readiness_gaps_do_not_invent_new_regions_and_times_include_gaps(self):
        for count in (1, 10):
            samples = readiness_samples(321)
            samples += [dict(time=200+i/16, left=reach_map.cell_direction(6, 1),
                             right=reach_map.cell_direction(2, 1)) for i in range(count)]
            self.path.write_bytes(session_bytes(samples))
            recap = reach_journey.read_journey(self.path)['postReadinessExploration']
            if count == 1:
                self.assertEqual(recap['bookmarks'], [])
                self.assertEqual([row['newlyObservedRegions'] for row in recap['lanes']], [0]*3)
            else:
                self.assertEqual([b['frameIndex'] for b in recap['bookmarks']], [329]*3)
                self.assertEqual([b['elapsedSeconds'] for b in recap['bookmarks']], [100.5]*3)

    def test_post_readiness_withholds_unready_empty_partial_and_mixed_evidence(self):
        for samples, expected in (([], 'empty-recording'), (readiness_samples(100), 'still-sampling')):
            self.path.write_bytes(session_bytes(samples))
            recap = reach_journey.read_journey(self.path)['postReadinessExploration']
            self.assertEqual(recap['status'], expected)
            self.assertEqual((recap['lanes'], recap['bookmarks'], recap['readyAt']), ([], [], None))
        samples = post_readiness_samples()
        for raw in (session_bytes(samples) + b'tail',
                    session_bytes([{**s, 'source': i % 2} for i, s in enumerate(samples)])):
            self.path.write_bytes(raw)
            session = read_session(self.path, include_input_digest=True)
            observer = reach_journey.ReachJourney()
            result = observer.finish(reach_observation.session_observation(
                session, self.path, on_update=observer.observe))
            recap = result['postReadinessExploration']
            self.assertEqual(recap['status'], 'unavailable')
            self.assertEqual((recap['lanes'], recap['bookmarks'], recap['readyAt']), ([], [], None))

    def test_post_readiness_copies_source_milestones_and_requires_ready_provenance(self):
        self.path.write_bytes(session_bytes(post_readiness_samples()))
        result = reach_journey.read_journey(self.path)
        recap = result['postReadinessExploration']
        recap['readyAt']['frameIndex'] = -1
        self.assertEqual(result['observationReadiness']['readyAt']['frameIndex'], 320)
        recap['bookmarks'][0]['region'] = 'mutated'
        self.assertTrue(any(v['region'] == 'left mid' for v in result['firstVisits']))
        self.assertNotIn('mutated', [v['region'] for v in result['firstVisits']])
        broken = {**result['observationReadiness'], 'readyAt': None}
        with self.assertRaisesRegex(ValueError, 'requires the ready bookmark'):
            reach_journey.post_readiness_exploration(result['firstVisits'],
                result['mirroredMilestones'], broken, 'available')

    def test_post_readiness_cli_and_svg_keep_bounded_source_linked_markers(self):
        raw = session_bytes(post_readiness_samples())
        self.path.write_bytes(raw)
        svg = self.path.parent / 'after-ready.svg'
        status, stdout, stderr = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(len(json.loads(stdout)['postReadinessExploration']['bookmarks']), 3)
        marks = ET.fromstring(svg.read_text()).findall(
            './/{http://www.w3.org/2000/svg}circle[@class="post-readiness-region"]')
        self.assertEqual([m.attrib['data-lane'] for m in marks], ['left', 'right', 'mirrored'])
        self.assertTrue(all('frame 328' in ET.tostring(m, encoding='unicode') for m in marks))
        self.assertIn('After readiness, new regions: left 2, right 2, mirrored 2', svg.read_text())
        status, stdout, stderr = self.invoke()
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('left: 1 regions at readiness; 2 newly observed later; 3/20 total', stdout)
        self.assertIn('First new mirrored region after readiness: left mid / right mid; frame 328', stdout)
        self.assertEqual(self.path.read_bytes(), raw)

    def test_input_change_after_post_readiness_projection_blocks_publication(self):
        original = reach_journey.post_readiness_exploration
        def changed(*args, **kwargs):
            result = original(*args, **kwargs)
            self.path.write_bytes(session_bytes([]))
            return result
        svg = self.path.parent / 'mutated-after-ready.svg'
        with patch.object(reach_journey, 'post_readiness_exploration', side_effect=changed):
            status, stdout, _ = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stdout), (2, ''))
        self.assertFalse(svg.exists())

    def test_mirrored_milestone_pairs_opposite_sectors_and_copies_provenance(self):
        samples = [dict(time=100 + i/16) for i in range(12)]
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        paired = result['mirroredMilestones']
        self.assertEqual(paired['schema'], reach_journey.MIRRORED_SCHEMA)
        self.assertEqual((paired['pairedRegions'], paired['singleHandRegions'],
                          paired['unobservedRegions']), (1, 0, 19))
        milestone, = paired['milestones']
        self.assertEqual((milestone['leftSector'], milestone['rightSector'], milestone['band']), (7, 1, 1))
        self.assertEqual((milestone['completedFrameIndex'], milestone['completedElapsedSeconds'],
                          milestone['completedSourceTimeSeconds']), (8, .5, 100.5))
        self.assertIsNone(milestone['firstHand'])
        self.assertEqual(milestone['firstVisitSeparationSeconds'], 0)
        for hand in ('left', 'right'):
            original = next(v for v in result['firstVisits'] if v['hand'] == hand)
            self.assertEqual(milestone[f'{hand}FirstVisit'], original)
        milestone['leftFirstVisit']['region'] = 'changed'
        self.assertNotEqual(result['firstVisits'][0]['region'], 'changed')
        self.assertNotEqual(reach_journey.read_journey(self.path)['mirroredMilestones']
                            ['milestones'][0]['leftFirstVisit']['region'], 'changed')

    def test_same_named_sector_and_different_elevations_do_not_make_a_pair(self):
        for right in ((-.4, 0, -.4), (.4, .5, -.4)):
            self.path.write_bytes(session_bytes([dict(time=i/16, right=right) for i in range(12)]))
            paired = reach_journey.read_journey(self.path)['mirroredMilestones']
            self.assertEqual((paired['pairedRegions'], paired['singleHandRegions'],
                              paired['unobservedRegions']), (0, 2, 18))
            self.assertEqual(paired['milestones'], [])

    def test_milestone_completion_uses_later_crossing_after_tracking_reacquisition(self):
        samples = [dict(time=i/16, left_tracked=int(not 5 <= i < 9)) for i in range(16)]
        self.path.write_bytes(session_bytes(samples))
        milestone, = reach_journey.read_journey(self.path)['mirroredMilestones']['milestones']
        self.assertEqual(milestone['firstHand'], 'right')
        self.assertEqual(milestone['leftFirstVisit']['frameIndex'], 13)
        self.assertEqual(milestone['rightFirstVisit']['frameIndex'], 8)
        self.assertEqual(milestone['completedFrameIndex'], 13)
        self.assertEqual(milestone['firstVisitSeparationSeconds'], 5/16)

    def test_pair_separation_includes_gaps_without_claiming_simultaneous_tracking(self):
        samples = [dict(time=i/16, right_tracked=0) for i in range(9)]
        samples += [dict(time=100 + i/16, left_tracked=0) for i in range(9)]
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(result['observedSeconds']['bilateral'], 0)
        milestone, = result['mirroredMilestones']['milestones']
        self.assertEqual(milestone['firstVisitSeparationSeconds'], 100)
        self.assertEqual(milestone['completedElapsedSeconds'], 100.5)
        self.assertEqual(milestone['completedFrameIndex'], 17)
        self.assertEqual(milestone['firstHand'], 'left')
        self.assertIn('not a coordination', result['mirroredMilestones']['limits'])

    def test_all_twenty_pairs_have_bounded_stably_ordered_milestones(self):
        samples = []
        for sector in reach_map.ENVELOPE_SECTORS:
            for band in range(4):
                left = reach_map.cell_direction(sector, band)
                right = reach_map.cell_direction(reach_map.mirror_sector(sector), band)
                for _ in range(10):
                    samples.append(dict(time=len(samples)/16, left=left, right=right))
        self.path.write_bytes(session_bytes(samples))
        paired = reach_journey.read_journey(self.path)['mirroredMilestones']
        self.assertEqual((paired['pairedRegions'], paired['singleHandRegions'], paired['unobservedRegions']),
                         (20, 0, 0))
        self.assertEqual(len(paired['milestones']), paired['policy']['maximumMilestones'])
        keys = [(m['leftSector'], m['band']) for m in paired['milestones']]
        self.assertEqual(keys, list(reach_map.ENVELOPE_CELL_RANK))
        self.assertEqual([m['completedElapsedSeconds'] for m in paired['milestones']],
                         sorted(m['completedElapsedSeconds'] for m in paired['milestones']))

    def test_coverage_checkpoints_have_exact_source_bookmarks_and_twelve_event_bound(self):
        self.path.write_bytes(session_bytes(checkpoint_samples()))
        result = reach_journey.read_journey(self.path)
        progress = result['coverageCheckpoints']
        self.assertEqual(progress['schema'], reach_journey.CHECKPOINT_SCHEMA)
        self.assertEqual(progress['observedRegions'], dict(left=20, right=20, mirrored=20))
        self.assertEqual(len(progress['checkpoints']), 12)
        self.assertEqual(progress['policy']['maximumCheckpoints'], 12)
        self.assertEqual(progress['nextCheckpoints'], [])
        self.assertEqual([(c['observedRegions'], c['lane']) for c in progress['checkpoints']],
                         [(count, lane) for count in (5, 10, 15, 20)
                          for lane in ('left', 'right', 'mirrored')])
        for checkpoint in progress['checkpoints']:
            frame = checkpoint['observedRegions'] * 10 - 3
            self.assertEqual(checkpoint['frameIndex'], frame)
            self.assertEqual(checkpoint['elapsedSeconds'], frame/16)
            self.assertEqual(checkpoint['sourceTimeSeconds'], 100 + frame/16)
            self.assertEqual(checkpoint['coverage01'], checkpoint['observedRegions']/20)
            visit = next(v for v in result['firstVisits']
                         if v['frameIndex'] == frame and
                         v['hand'] == ('left' if checkpoint['lane'] == 'mirrored' else checkpoint['lane']))
            self.assertEqual((checkpoint['region'], checkpoint['sector'], checkpoint['band']),
                             (visit['region'], visit['sector'], visit['band']))

    def test_checkpoint_next_counts_follow_each_lane_without_inventing_pair_progress(self):
        samples = checkpoint_samples(5)
        for sample in samples:
            sample['right_tracked'] = 0
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)['coverageCheckpoints']
        self.assertEqual(result['observedRegions'], dict(left=5, right=0, mirrored=0))
        checkpoint, = result['checkpoints']
        self.assertEqual((checkpoint['lane'], checkpoint['observedRegions']), ('left', 5))
        self.assertIsNone(checkpoint['mirroredRegion'])
        self.assertEqual(result['nextCheckpoints'], [
            dict(lane='left', observedRegions=5, checkpointRegions=10, remainingRegions=5),
            dict(lane='right', observedRegions=0, checkpointRegions=5, remainingRegions=5),
            dict(lane='mirrored', observedRegions=0, checkpointRegions=5, remainingRegions=5)])

    def test_checkpoint_pair_completion_can_be_non_simultaneous_and_include_gaps(self):
        samples = checkpoint_samples(5)
        for sample in samples:
            sample['right_tracked'] = 0
        later = checkpoint_samples(5)
        for sample in later:
            sample.update(time=sample['time'] + 100, left_tracked=0)
        self.path.write_bytes(session_bytes(samples + later))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(result['observedSeconds']['bilateral'], 0)
        checkpoints = {c['lane']: c for c in result['coverageCheckpoints']['checkpoints']}
        self.assertEqual(set(checkpoints), {'left', 'right', 'mirrored'})
        self.assertEqual(checkpoints['left']['elapsedSeconds'], 47/16)
        self.assertEqual(checkpoints['mirrored']['elapsedSeconds'], 100 + 47/16)
        self.assertEqual(checkpoints['mirrored']['frameIndex'], 97)
        self.assertEqual(checkpoints['mirrored']['sourceTimeSeconds'], 200 + 47/16)
        self.assertEqual(checkpoints['mirrored']['mirroredRegion'], checkpoints['right']['region'])
        self.assertIn('not require simultaneous', result['coverageCheckpoints']['limits'])

    def test_checkpoint_outputs_are_isolated_and_repeated_regions_do_not_duplicate_progress(self):
        samples = checkpoint_samples(5)
        self.path.write_bytes(session_bytes(samples + [
            {**sample, 'time': sample['time'] + 4} for sample in samples]))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(len(result['coverageCheckpoints']['checkpoints']), 3)
        result['coverageCheckpoints']['checkpoints'][0]['region'] = 'mutated'
        result['coverageCheckpoints']['policy']['regionThresholds'].clear()
        result['coverageCheckpoints']['nextCheckpoints'][0]['remainingRegions'] = -1
        self.assertNotIn('mutated', [v['region'] for v in result['firstVisits']])
        fresh = reach_journey.read_journey(self.path)['coverageCheckpoints']
        self.assertEqual(fresh['policy']['regionThresholds'], [5, 10, 15, 20])
        self.assertEqual(fresh['nextCheckpoints'][0]['remainingRegions'], 5)

    def test_checkpoint_empty_gap_and_unavailable_evidence_withhold_invented_milestones(self):
        for samples in ([], [dict(time=i*.2) for i in range(12)]):
            self.path.write_bytes(session_bytes(samples))
            progress = reach_journey.read_journey(self.path)['coverageCheckpoints']
            self.assertEqual(progress['checkpoints'], [])
            self.assertEqual(progress['observedRegions'], dict(left=0, right=0, mirrored=0))
            if not samples:
                self.assertEqual(progress['nextCheckpoints'], [])
        for data, reason in ((session_bytes(checkpoint_samples()) + b'tail', 'incomplete-recording-tail'),
                              (session_bytes([{**s, 'source': i % 2}
                                              for i, s in enumerate(checkpoint_samples())]),
                               'mixed-tracking-sources')):
            self.path.write_bytes(data)
            session = read_session(self.path, include_input_digest=True)
            observer = reach_journey.ReachJourney()
            observation = reach_observation.session_observation(session, self.path, on_update=observer.observe)
            progress = observer.finish(observation)['coverageCheckpoints']
            self.assertEqual((progress['status'], progress['reason']), ('unavailable', reason))
            self.assertIsNone(progress['observedRegions'])
            self.assertEqual(progress['checkpoints'], [])
            self.assertEqual(progress['nextCheckpoints'], [])

    def test_input_mutation_after_checkpoint_projection_is_rejected(self):
        projection = reach_journey.coverage_checkpoints
        def changed(*args, **kwargs):
            result = projection(*args, **kwargs)
            self.path.write_bytes(recording(session_id=99))
            return result
        with patch.object(reach_journey, 'coverage_checkpoints', side_effect=changed):
            with self.assertRaisesRegex(SessionFormatError, 'recording changed'):
                reach_journey.read_journey(self.path)

    def test_checkpoint_cli_json_prose_and_svg_expose_replayable_bookmarks(self):
        self.path.write_bytes(session_bytes(checkpoint_samples()))
        original = self.path.read_bytes()
        svg = self.path.parent / 'checkpoints.svg'
        status, stdout, stderr = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(len(json.loads(stdout)['coverageCheckpoints']['checkpoints']), 12)
        root = ET.fromstring(svg.read_text())
        markers = root.findall('.//{http://www.w3.org/2000/svg}path[@class="coverage-checkpoint"]')
        self.assertEqual(len(markers), 12)
        self.assertEqual([(m.attrib['data-lane'], int(m.attrib['data-regions'])) for m in markers],
                         [(lane, count) for count in (5, 10, 15, 20)
                          for lane in ('left', 'right', 'mirrored')])
        self.assertIn('left: 5/20 regions at 2.938s; frame 47', ''.join(markers[0].itertext()))
        self.assertIn('Square = 5/10/15/20-region checkpoint', svg.read_text())
        status, stdout, stderr = self.invoke()
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Coverage checkpoint — left: 5/20 regions at 2.938s; frame 47', stdout)
        self.assertIn('not an ability or speed grade', stdout)
        self.assertEqual(self.path.read_bytes(), original)

    def test_practice_reference_bookmarks_reuse_bounded_selection_and_exact_first_visits(self):
        self.path.write_bytes(session_bytes(practice_reference_samples()))
        result = reach_journey.read_journey(self.path)
        review = result['practiceReferences']
        self.assertEqual(review['schema'], reach_journey.PRACTICE_REVIEW_SCHEMA)
        self.assertEqual((review['status'], review['readiness']['status']), ('suggested', 'ready'))
        self.assertEqual(review['policy']['maximumBookmarks'], 3)
        self.assertEqual(len(review['cards']), 3)
        self.assertEqual([(c['hand'], c['sector'], c['band']) for c in review['cards']],
                         [('left', 6, 1), ('left', 0, 2), ('left', 1, 0)])
        reach = reach_map.build_reach_map(read_session(self.path).frames)
        selected = reach_practice.practice_selection(reach)['cards']
        for index, card in enumerate(review['cards']):
            self.assertEqual({k: v for k, v in card.items()
                              if k not in ('referenceFirstVisit', 'sourceCardIndex')}, selected[index])
            self.assertEqual(card['sourceCardIndex'], index)
            reference = card['referenceFirstVisit']
            visit = next(v for v in result['firstVisits'] if v['hand'] == card['referenceHand'] and
                         v['sector'] == reach_map.mirror_sector(card['sector']) and v['band'] == card['band'])
            self.assertEqual(reference, visit)
            self.assertIsNot(reference, visit)
            self.assertEqual(reference['region'], card['referenceRegion'])
            self.assertEqual(reference['frameIndex'], (103, 199, 295)[index])
            self.assertEqual(reference['sourceTimeSeconds'], 100 + reference['frameIndex']/16)
            self.assertEqual(reference['elapsedSeconds'], reference['frameIndex']/16)

    def test_practice_bookmarks_keep_readiness_and_band_admission_with_selector(self):
        for samples in (practice_reference_samples()[:200],
                        [{**s, 'left_tracked': 0} for s in practice_reference_samples()]):
            self.path.write_bytes(session_bytes(samples))
            review = reach_journey.read_journey(self.path)['practiceReferences']
            self.assertEqual(review['status'], 'still-sampling')
            self.assertTrue(review['readiness']['blockingGates'])
            self.assertEqual(review['cards'], [])
        self.path.write_bytes(session_bytes([dict(time=100 + i/16, left=(0, 0, 0),
                                                 right=(0, .6, -.1)) for i in range(337)]))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(result['visitedRegions']['right'], 1)  # Observed overhead, no drill.
        self.assertEqual(result['practiceReferences']['status'], 'no-mirrored-gap-observed')
        self.assertEqual(result['practiceReferences']['cards'], [])

    def test_practice_reference_direction_is_mirrored_not_same_named_sector(self):
        samples = [dict(time=100 + i/16, left=(.4, 0, -.4)) for i in range(337)]
        self.path.write_bytes(session_bytes(samples))
        cards = reach_journey.read_journey(self.path)['practiceReferences']['cards']
        self.assertEqual(len(cards), 2)
        for card in cards:
            self.assertEqual((card['sector'], card['band']), (7, 1))
            self.assertEqual(card['referenceFirstVisit']['sector'], 1)
            self.assertNotEqual(card['hand'], card['referenceFirstVisit']['hand'])
            self.assertEqual(card['referenceFirstVisit']['frameIndex'], 8)

    def test_practice_reference_elapsed_bookmark_includes_missing_time(self):
        samples = practice_reference_samples()
        for sample in samples[60:]:
            sample['time'] += 100
        self.path.write_bytes(session_bytes(samples))
        card = reach_journey.read_journey(self.path)['practiceReferences']['cards'][0]
        reference = card['referenceFirstVisit']
        self.assertEqual(reference['frameIndex'], 103)
        self.assertEqual(reference['elapsedSeconds'], 100 + 103/16)
        self.assertEqual(reference['sourceTimeSeconds'], 200 + 103/16)
        self.assertLess(reference['observedSeconds'], 7)

    def test_practice_bookmarks_withhold_partial_mixed_empty_and_balanced_evidence(self):
        raw = session_bytes(practice_reference_samples())
        for data, reason in ((raw + b'tail', 'incomplete-recording-tail'),
                              (session_bytes([{**s, 'source': i % 2}
                                              for i, s in enumerate(practice_reference_samples())]),
                               'mixed-tracking-sources')):
            self.path.write_bytes(data)
            session = read_session(self.path, include_input_digest=True)
            observer = reach_journey.ReachJourney()
            observation = reach_observation.session_observation(session, self.path, on_update=observer.observe)
            review = observer.finish(observation)['practiceReferences']
            self.assertEqual((review['status'], review['reason']), ('unavailable', reason))
            self.assertEqual(review['cards'], [])
            self.assertEqual(review['readiness']['status'], 'unavailable')
        for samples, status in (([], 'still-sampling'),
                                 ([dict(time=i/16) for i in range(337)], 'no-mirrored-gap-observed')):
            self.path.write_bytes(session_bytes(samples))
            review = reach_journey.read_journey(self.path)['practiceReferences']
            self.assertEqual(review['status'], status)
            self.assertEqual(review['cards'], [])

    def test_selected_reference_without_matching_bookmark_fails_closed(self):
        self.path.write_bytes(session_bytes(practice_reference_samples()))
        observation = reach_observation.read_observation(self.path)
        with self.assertRaisesRegex(ValueError, 'first-visit bookmark unavailable'):
            reach_journey.practice_reference_bookmarks([], observation[0], 'available')
        with self.assertRaisesRegex(ValueError, 'map unavailable'):
            reach_journey.practice_reference_bookmarks([], None, 'available')

    def test_practice_bookmark_copy_isolation_and_final_input_recheck(self):
        self.path.write_bytes(session_bytes(practice_reference_samples()))
        result = reach_journey.read_journey(self.path)
        card = result['practiceReferences']['cards'][0]
        card['referenceFirstVisit']['region'] = 'mutated'
        card['bodyFrameDirection']['x'] = 999
        self.assertNotIn('mutated', [v['region'] for v in result['firstVisits']])
        fresh = reach_journey.read_journey(self.path)['practiceReferences']['cards'][0]
        self.assertNotEqual(fresh['referenceFirstVisit']['region'], 'mutated')
        self.assertNotEqual(fresh['bodyFrameDirection']['x'], 999)
        projection = reach_journey.practice_reference_bookmarks
        def changed(*args, **kwargs):
            result = projection(*args, **kwargs)
            self.path.write_bytes(recording(session_id=99))
            return result
        with patch.object(reach_journey, 'practice_reference_bookmarks', side_effect=changed):
            with self.assertRaisesRegex(SessionFormatError, 'recording changed'):
                reach_journey.read_journey(self.path)

    def test_practice_reference_cli_and_svg_explain_frame_linked_suggestions(self):
        self.path.write_bytes(session_bytes(practice_reference_samples()))
        original = self.path.read_bytes()
        svg = self.path.parent / 'references.svg'
        status, stdout, stderr = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        self.assertEqual(len(json.loads(stdout)['practiceReferences']['cards']), 3)
        markers = ET.fromstring(svg.read_text()).findall(
            './/{http://www.w3.org/2000/svg}path[@class="practice-reference"]')
        self.assertEqual([m.attrib['data-card-index'] for m in markers], ['0', '1', '2'])
        self.assertIn('Practice reference for left: left mid; recorded right: right mid; frame 103',
                      ''.join(markers[0].itertext()))
        self.assertIn('Triangle = recorded reference', svg.read_text())
        status, stdout, stderr = self.invoke()
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Practice-reference review: suggested', stdout)
        self.assertIn('Recorded reference — right: right mid; frame 103', stdout)
        self.assertIn('not exemplary technique', stdout)
        self.assertEqual(self.path.read_bytes(), original)

    def test_mixed_partial_and_empty_evidence_do_not_invent_pair_counts(self):
        for data, reason in ((session_bytes([dict(time=i/16, source=int(i > 10)) for i in range(20)]),
                              'mixed-tracking-sources'), (self.path.read_bytes() + b'tail',
                              'incomplete-recording-tail')):
            self.path.write_bytes(data)
            session = read_session(self.path, include_input_digest=True)
            observer = reach_journey.ReachJourney()
            observation = reach_observation.session_observation(session, self.path, on_update=observer.observe)
            paired = observer.finish(observation)['mirroredMilestones']
            self.assertEqual((paired['status'], paired['reason']), ('unavailable', reason))
            self.assertIsNone(paired['pairedRegions'])
            self.assertIsNone(paired['singleHandRegions'])
            self.assertIsNone(paired['unobservedRegions'])
            self.assertEqual(paired['milestones'], [])
        for samples in ([], [dict(time=0)], [dict(time=i*.2) for i in range(12)]):
            self.path.write_bytes(session_bytes(samples))
            paired = reach_journey.read_journey(self.path)['mirroredMilestones']
            self.assertEqual(paired['pairedRegions'], 0)
            self.assertEqual(paired['unobservedRegions'], 20)
            self.assertEqual(paired['milestones'], [])

    def test_changed_input_after_pair_projection_cannot_publish(self):
        projection = reach_journey.mirrored_milestones
        def changed(*args, **kwargs):
            result = projection(*args, **kwargs)
            self.path.write_bytes(recording(session_id=99))
            return result
        with patch.object(reach_journey, 'mirrored_milestones', side_effect=changed):
            with self.assertRaisesRegex(SessionFormatError, 'recording changed'):
                reach_journey.read_journey(self.path)

    def test_cli_prose_and_svg_explain_bounded_pair_markers(self):
        svg = self.path.parent / 'pairs.svg'
        status, stdout, stderr = self.invoke('--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        self.assertIn('Mirrored pairs observed: 1/20', stdout)
        self.assertIn('Both visited by', stdout)
        self.assertIn('not a coordination grade', stdout)
        root = ET.fromstring(svg.read_text())
        markers = root.findall('.//{http://www.w3.org/2000/svg}path[@class="mirrored-milestone"]')
        self.assertEqual(len(markers), 1)
        self.assertIn('left front-left mid / right front-right mid', ''.join(markers[0].itertext()))
        self.assertIn('on its left-hand region row', svg.read_text())

    def test_observer_preserves_existing_fold_and_is_optional(self):
        frames = [parse_tracking_frame(raw) for raw in read_session(self.path).frames]
        observed = []
        expected = reach_map.build_reach_map_from_frames(iter(frames))
        actual = reach_map.build_reach_map_from_frames(iter(frames),
            on_update=lambda frame, reach: observed.append((frame.index, reach.frames_used)))
        self.assertEqual(actual, expected)
        self.assertEqual(len(observed), len(frames))
        self.assertEqual(observed[-1][1], expected.frames_used)
        self.assertEqual(reach_map.build_reach_map_from_frames(iter(()),
            on_update=lambda *_: self.fail('empty fold emitted an update')), reach_map.ReachMap())

    def test_gaps_do_not_fabricate_dwell(self):
        self.path.write_bytes(recording(left=(-.4, 0, -.4), step=.2))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(result['firstVisits'], [])
        self.assertEqual(result['observedSeconds'], dict(left=0., right=0., bilateral=0.))

    def test_tracking_loss_reacquisition_and_cumulative_revisits(self):
        # Exactly representable 1/16-second spacing keeps the boundary explicit.
        samples = [dict(time=i/16) for i in range(16)]
        for i in range(5, 9):
            samples[i]['left_tracked'] = 0
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        by_hand = {v['hand']: v for v in result['firstVisits']}
        self.assertEqual(by_hand['right']['frameIndex'], 8)
        self.assertEqual(by_hand['left']['frameIndex'], 13)
        self.assertEqual(by_hand['left']['dwellSeconds'], .5)
        # Losing/revisiting a region after its first crossing cannot add another.
        self.assertEqual(len(result['firstVisits']), 2)

    def test_source_time_origin_and_rest_or_rear_regions(self):
        samples = [dict(time=100 + i/16, left=(0, 0, 0), right=(0, 0, .5))
                   for i in range(20)]
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(result['sourceOriginSeconds'], 100)
        self.assertEqual(result['durationSeconds'], 19/16)
        self.assertEqual(result['firstVisits'], [])

    def test_all_regions_have_a_fixed_forty_bookmark_bound(self):
        samples = []
        for sector in reach_map.ENVELOPE_SECTORS:
            for band in range(4):
                direction = reach_map.cell_direction(sector, band)
                for _ in range(10):
                    samples.append(dict(time=len(samples)/16, left=direction, right=direction))
        self.path.write_bytes(session_bytes(samples))
        result = reach_journey.read_journey(self.path)
        self.assertEqual(len(result['firstVisits']), reach_journey.MAX_FIRST_VISITS)
        self.assertEqual(result['visitedRegions'], {'left': 20, 'right': 20})
        keys = {(v['hand'], v['sector'], v['band']) for v in result['firstVisits']}
        self.assertEqual(len(keys), 40)
        self.assertEqual([v['elapsedSeconds'] for v in result['firstVisits']],
                         sorted(v['elapsedSeconds'] for v in result['firstVisits']))

    def test_empty_recording_and_zero_observed_duration(self):
        self.path.write_bytes(session_bytes([]))
        empty = reach_journey.read_journey(self.path)
        self.assertEqual(empty['status'], 'empty-recording')
        self.assertIsNone(empty['sourceOriginSeconds'])
        self.assertEqual(empty['firstVisits'], [])
        ET.fromstring(reach_journey.journey_svg(empty))
        self.path.write_bytes(session_bytes([dict(time=10)]))
        single = reach_journey.read_journey(self.path)
        self.assertEqual(single['firstVisits'], [])
        self.assertNotRegex(reach_journey.journey_svg(single), r'\b(?:nan|inf)\b')

    def test_partial_mixed_and_corrupt_inputs_cannot_publish_svg(self):
        raw = self.path.read_bytes()
        for data in (raw + b'tail', raw[:-1], raw[:-10] + bytes(10),
                     recording(source=lambda i: int(i > 210))):
            self.path.write_bytes(data)
            svg = self.path.parent / 'rejected.svg'
            status, stdout, _ = self.invoke('--json', '--svg', svg)
            self.assertEqual(status, 2)
            self.assertEqual(stdout, '')
            self.assertFalse(svg.exists())

    def test_byte_budget_is_passed_to_reader(self):
        with patch.object(reach_journey, 'MAX_RECORDING_BYTES', 64):
            with self.assertRaises((ValueError, SessionFormatError)):
                reach_journey.read_journey(self.path)

    def test_incomplete_observer_cannot_publish_zero_visits_as_complete(self):
        observation = reach_observation.read_observation(self.path)
        with self.assertRaisesRegex(ValueError, 'complete frame sequence'):
            reach_journey.ReachJourney().finish(observation)

    def test_changed_input_is_rejected_after_projection(self):
        original_fold = reach_observation.build_reach_map_from_frames
        def mutate(*args, **kwargs):
            result = original_fold(*args, **kwargs)
            self.path.write_bytes(recording(left=(0, .5, -.5), session_id=99))
            return result
        with patch.object(reach_observation, 'build_reach_map_from_frames', side_effect=mutate):
            with self.assertRaisesRegex(SessionFormatError, 'recording changed'):
                reach_journey.read_journey(self.path)

    def test_cli_json_svg_and_alias_protection_are_read_only(self):
        before = self.path.read_bytes()
        svg = self.path.parent / 'journey.svg'
        status, stdout, stderr = self.invoke('--json', '--svg', svg)
        self.assertEqual((status, stderr), (0, ''))
        result = json.loads(stdout)
        self.assertEqual(result['schema'], reach_journey.SCHEMA)
        root = ET.fromstring(svg.read_text())
        ns = {'svg': 'http://www.w3.org/2000/svg'}
        self.assertEqual(len(root.findall('.//svg:circle', ns)), 2)
        self.assertIn(result['recording']['sha256'], svg.read_text())
        self.assertEqual(self.path.read_bytes(), before)
        for target in (self.path, svg):
            saved = target.read_bytes()
            self.assertEqual(self.invoke('--svg', target)[0], 2)
            self.assertEqual(target.read_bytes(), saved)
        alias = self.path.parent / 'alias.mdojoxr'
        alias.symlink_to(self.path)
        self.assertEqual(self.invoke('--svg', alias)[0], 2)
        self.assertEqual(self.path.read_bytes(), before)


if __name__ == '__main__':
    unittest.main()
