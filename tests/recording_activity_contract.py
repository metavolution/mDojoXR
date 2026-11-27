#!/usr/bin/env python3
"""Bounded activity observations, shared continuity and read-only CLI contracts."""
from contextlib import redirect_stderr, redirect_stdout
from dataclasses import asdict, replace
import io
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
import weakref
from unittest.mock import patch
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import recording_activity as activity
import recording_activity_bookmarks as bookmarks
import recording_identity
import report_session as review
import mdojo_session as session_reader
from mdojo_session import Frame, SOURCE_DESKTOP
from desktop_demo_evidence_contract import recording_bytes


def sample(time, **changes):
    frame = Frame(index=0, time=time, predicted_display_time_ns=0,
        source_kind=SOURCE_DESKTOP, head_tracked=True, left_tracked=True, right_tracked=True,
        head=(0., 1.6, 0.), left=(-.3, 1.1, -.4), right=(.3, 1.1, -.4),
        left_trigger=0., right_trigger=0.)
    return replace(frame, **changes)


def pose_total(timeline, pose, field):
    return sum(bucket['poses'][pose][field] for bucket in timeline['bins'])


def hand_share_samples(shares=(.125, .875, .125, .875)):
    """Four binary-exact 1-second movement windows; no inferred motion."""
    left, right = -.5, .5
    frames = [sample(0., left=(left, 1., -.5), right=(right, 1., -.5))]
    for index in range(1, len(shares) * 16 + 1):
        share = shares[min(index // 16, len(shares) - 1)]
        left += share / 32
        right += (1 - share) / 32
        frames.append(sample(index / 16, index=index,
                             left=(left, 1., -.5), right=(right, 1., -.5)))
    return frames


def quiet_hand_samples(rates=(.03125, 0., .015625, 0., .25)):
    """16 Hz controller endpoints with known combined travel rates in m/s."""
    left, right = -.5, .5
    frames = [sample(0., left=(left, 1., -.5), right=(right, 1., -.5))]
    for index in range(1, len(rates) * 16 + 1):
        rate = rates[min(index // 16, len(rates) - 1)]
        left += rate / 32
        right += rate / 32
        frames.append(sample(index / 16, index=index,
                             left=(left, 1., -.5), right=(right, 1., -.5)))
    return frames


class RecordingActivityContract(unittest.TestCase):
    def test_completed_bookmarks_share_one_qualification_pass(self):
        frames = quiet_hand_samples()
        with patch.object(bookmarks, '_observed_hand_windows', wraps=bookmarks._observed_hand_windows) as qualify:
            fold = activity.ActivityTimeline(frames)
            qualify.assert_not_called()
            for frame in frames:
                fold.observe(frame)
            qualify.assert_not_called()
            result = fold.finish()
            self.assertEqual(qualify.call_count, 1)
            self.assertEqual(result['reviewBookmarks']['quietHandWindows']['status'], 'available')
            self.assertEqual(result['reviewBookmarks']['quietMotionContrast']['status'], 'available')
            self.assertIs(fold.finish(), result)
            self.assertEqual(qualify.call_count, 1)
        # Existing embedding entry points still refer to the pure policy owner.
        self.assertIs(activity.quiet_hand_window_lines, bookmarks.quiet_hand_window_lines)
        self.assertIs(activity.hand_share_contrast_lines, bookmarks.hand_share_contrast_lines)

    def test_pure_bookmark_projection_is_bounded_and_publishes_detached_values(self):
        from copy import deepcopy
        bins = activity.activity_timeline(quiet_hand_samples())['bins']
        gaps = [{'startSeconds': 0., 'endSeconds': .25, 'sampleSpacingSeconds': .25, 'endingFrameIndex': 4}]
        before = deepcopy((bins, gaps))
        result = bookmarks.build_review_bookmarks(bins, gaps)
        result['quietHandWindows']['windows'][0]['startSeconds'] = 999
        self.assertEqual(result['quietMotionContrast']['quietWindow']['startSeconds'], 1.)
        result['quietMotionContrast']['motionWindow']['pairedTravelM'] = 999
        result['motionWindows'][0]['pairedTravelM'] = 999
        result['sampleGaps'][0]['sampleSpacingSeconds'] = 999
        self.assertEqual((bins, gaps), before)
        self.assertEqual(bookmarks.build_review_bookmarks([], [])['motionWindows'], [])
        for offered_bins, offered_gaps in (([{}] * 65, []), ([], [{}] * 4)):
            with self.assertRaisesRegex(ValueError, 'capacity'):
                bookmarks.build_review_bookmarks(offered_bins, offered_gaps)

    def test_quiet_motion_contrast_uses_same_source_extrema_and_no_zero_division(self):
        frames = quiet_hand_samples()
        before = [asdict(frame) for frame in frames]
        timeline = activity.activity_timeline(frames)
        contrast = timeline['reviewBookmarks']['quietMotionContrast']
        self.assertEqual(contrast['schema'], 'mdojoxr.quietMotionContrast.v1')
        self.assertEqual(contrast['status'], 'available')
        self.assertEqual(contrast['sourceKind'], SOURCE_DESKTOP)
        self.assertEqual(contrast['quietWindow']['binIndex'], 1)
        self.assertEqual(contrast['motionWindow']['binIndex'], 4)
        self.assertEqual(contrast['quietWindow']['pairedTravelRateMps'], 0.)
        self.assertEqual(contrast['rateDifferenceMps'], .25)
        self.assertNotIn('ratio', contrast)
        contrast['quietWindow']['startSeconds'] = 999
        self.assertEqual(timeline['bins'][1]['startSeconds'], 1.)
        self.assertEqual(timeline['reviewBookmarks']['quietHandWindows']['windows'][0]['startSeconds'], 1.)
        self.assertEqual([asdict(frame) for frame in frames], before)

    def test_quiet_motion_contrast_excludes_mixed_and_transition_bins(self):
        from copy import deepcopy
        frames = quiet_hand_samples((0., 0., .5, .5))
        separated = [replace(frame, source_kind=SOURCE_DESKTOP if frame.time < 2 else 0)
                     for frame in frames]
        contrast = activity.activity_timeline(separated)['reviewBookmarks']['quietMotionContrast']
        self.assertEqual(contrast['status'], 'no-comparable-motion-window')
        self.assertIsNone(contrast['quietWindow'])
        self.assertIsNone(contrast['motionWindow'])
        # A stronger contrast in another source must not borrow a quiet window.
        frames = quiet_hand_samples((0., .25, 0., .5, 0., .25))
        kinds = (SOURCE_DESKTOP, SOURCE_DESKTOP, 0, 0, SOURCE_DESKTOP, SOURCE_DESKTOP)
        frames = [replace(frame, source_kind=kinds[min(int(frame.time), len(kinds) - 1)])
                  for frame in frames]
        contrast = activity.activity_timeline(frames)['reviewBookmarks']['quietMotionContrast']
        self.assertEqual(contrast['status'], 'available')
        self.assertEqual(contrast['sourceKind'], SOURCE_DESKTOP)
        self.assertEqual(contrast['rateDifferenceMps'], .25)
        self.assertEqual(contrast['motionWindow']['binIndex'], 1)
        bins = activity.activity_timeline(quiet_hand_samples((0., .25)))['bins']
        for field, value in (('sourceKinds', [SOURCE_DESKTOP, 0]), ('sourceTransitions', 1)):
            changed = deepcopy(bins)
            changed[0][field] = value
            self.assertEqual(activity._quiet_motion_contrast(changed)['status'], 'no-qualifying-quiet-window')

    def test_quiet_motion_contrast_ranks_rates_instead_of_unequal_travel_totals(self):
        timeline = activity.activity_timeline(quiet_hand_samples((.125, 0., .125)))
        bins = timeline['bins']
        contrast = timeline['reviewBookmarks']['quietMotionContrast']
        self.assertLess(bins[0]['pairedHands']['observedSeconds'], bins[2]['pairedHands']['observedSeconds'])
        self.assertLess(bins[0]['pairedHands']['saberTravelM'], bins[2]['pairedHands']['saberTravelM'])
        self.assertEqual(contrast['quietWindow']['binIndex'], 1)
        self.assertEqual(contrast['motionWindow']['binIndex'], 0)
        self.assertEqual(contrast['rateDifferenceMps'], .125)

    def test_quiet_motion_contrast_withholds_unqualified_and_weak_comparisons(self):
        from copy import deepcopy
        for frames, status in (([], 'no-qualifying-quiet-window'),
                (hand_share_samples(), 'no-qualifying-quiet-window'),
                (quiet_hand_samples((0., 0.)), 'no-comparable-motion-window'),
                (quiet_hand_samples((0., .099999)), 'no-comparable-motion-window')):
            contrast = activity.activity_timeline(frames)['reviewBookmarks']['quietMotionContrast']
            self.assertEqual(contrast['status'], status)
            self.assertIsNone(contrast['rateDifferenceMps'])
        threshold = activity.activity_timeline(quiet_hand_samples((0., .1)))
        self.assertEqual(threshold['reviewBookmarks']['quietMotionContrast']['status'], 'available')
        bins = activity.activity_timeline(quiet_hand_samples())['bins']
        for family, field, value in (('pairedHands', 'observedSeconds', .49),
                ('pairedCoverage', 'comparableFraction', .79),
                ('pairedCoverage', 'comparableFraction', None)):
            changed = deepcopy(bins)
            for bucket in changed:
                bucket[family][field] = value
            self.assertEqual(activity._quiet_motion_contrast(changed)['status'], 'no-qualifying-quiet-window')

    def test_quiet_motion_contrast_svg_legacy_and_source_relative_times(self):
        frames = quiet_hand_samples()
        timeline = activity.activity_timeline(frames)
        shifted = activity.activity_timeline([replace(frame, time=frame.time + 128) for frame in frames])
        contrast = timeline['reviewBookmarks']['quietMotionContrast']
        self.assertEqual(shifted['reviewBookmarks']['quietMotionContrast'], contrast)
        drawing = ET.fromstring(activity.timeline_svg(timeline))
        lines = drawing.findall('.//{http://www.w3.org/2000/svg}text[@data-bookmark="quiet-motion"]')
        self.assertEqual(len(lines), 4)
        self.assertIn('Quiet reference: 1-2s', lines[1].text)
        self.assertIn('Motion reference: 4-5s', lines[2].text)
        self.assertIn('not a skill, recovery or meditation score', lines[3].text)
        contrast['sourceLabel'] = '</text><script>label</script>&'
        inert = ET.fromstring(activity.timeline_svg(timeline))
        self.assertEqual(inert.findall('.//{http://www.w3.org/2000/svg}script'), [])
        self.assertIn(contrast['sourceLabel'], inert.find(
            './/{http://www.w3.org/2000/svg}text[@data-bookmark="quiet-motion"]').text)
        timeline['reviewBookmarks'].pop('quietMotionContrast')
        self.assertNotIn('data-bookmark="quiet-motion"', activity.timeline_svg(timeline))

    def test_quiet_windows_rank_rates_with_earliest_ties_and_detached_values(self):
        frames = quiet_hand_samples()
        before = [asdict(frame) for frame in frames]
        timeline = activity.activity_timeline(frames)
        quiet = timeline['reviewBookmarks']['quietHandWindows']
        self.assertEqual(quiet['schema'], 'mdojoxr.quietHandWindows.v1')
        self.assertEqual(quiet['status'], 'available')
        self.assertEqual(quiet['eligibleWindows'], 4)
        self.assertEqual([w['binIndex'] for w in quiet['windows']], [1, 3, 2])
        self.assertEqual([w['pairedTravelRateMps'] for w in quiet['windows']], [0., 0., .015625])
        self.assertEqual(quiet['policy'], {'minimumObservedSeconds': .5,
            'minimumComparableFraction': .8, 'maximumPairedTravelRateMps': .05})
        for window in quiet['windows']:
            self.assertEqual(window['startSeconds'], float(window['binIndex']))
            self.assertEqual(window['endSeconds'], float(window['binIndex'] + 1))
            self.assertEqual(window['comparableFraction'], 1.)
            self.assertGreaterEqual(window['jointlyObservedSeconds'], .5)
        quiet['windows'][0]['pairedTravelM'] = 999
        self.assertEqual(timeline['bins'][1]['pairedHands']['offHandTravelM'], 0.)
        self.assertEqual([asdict(frame) for frame in frames], before)

    def test_quiet_windows_require_joint_observation_not_absent_motion(self):
        frames = quiet_hand_samples((0., 0.))
        excluded = [[], [sample(0.)], [sample(0.), sample(.0625)],
            [replace(frame, left_tracked=False) for frame in frames],
            [replace(frame, right_tracked=False) for frame in frames],
            [replace(frame, time=frame.time * 16) for frame in frames],
            [replace(frame, source_kind=frame.index % 2) for frame in frames],
            [replace(frame, left=(float(frame.index % 2), 1., -.5)) for frame in frames]]
        for offered in excluded:
            with self.subTest(frames=len(offered)):
                quiet = activity.activity_timeline(offered)['reviewBookmarks']['quietHandWindows']
                self.assertEqual(quiet['status'], 'no-qualifying-windows')
                self.assertEqual(quiet['eligibleWindows'], 0)
                self.assertEqual(quiet['windows'], [])

    def test_quiet_windows_enforce_observation_coverage_and_rate_policy(self):
        from copy import deepcopy
        bins = activity.activity_timeline(quiet_hand_samples())['bins']
        for family, field, value in (
                ('pairedHands', 'observedSeconds', .49),
                ('pairedCoverage', 'comparableFraction', .79),
                ('pairedCoverage', 'comparableFraction', None)):
            changed = deepcopy(bins)
            for bucket in changed:
                bucket[family][field] = value
            self.assertEqual(activity._quiet_hand_windows(changed)['windows'], [])
        threshold = activity.activity_timeline(quiet_hand_samples((.05,)))
        self.assertEqual(threshold['reviewBookmarks']['quietHandWindows']['eligibleWindows'], 1)
        too_fast = activity.activity_timeline(quiet_hand_samples((.050001,)))
        self.assertEqual(too_fast['reviewBookmarks']['quietHandWindows']['eligibleWindows'], 0)

    def test_quiet_windows_are_source_relative_and_remain_bounded(self):
        frames = quiet_hand_samples()
        baseline = activity.activity_timeline(frames)['reviewBookmarks']['quietHandWindows']
        shifted = activity.activity_timeline([replace(frame, time=frame.time + 64) for frame in frames])
        self.assertEqual(shifted['reviewBookmarks']['quietHandWindows'], baseline)
        long = activity.activity_timeline(quiet_hand_samples((0.,) * 80))
        self.assertEqual(len(long['bins']), 64)
        quiet = long['reviewBookmarks']['quietHandWindows']
        self.assertEqual(quiet['eligibleWindows'], 64)
        self.assertEqual([window['binIndex'] for window in quiet['windows']], [0, 1, 2])

    def test_quiet_window_svg_projects_exact_bins_and_accepts_legacy_omission(self):
        timeline = activity.activity_timeline(quiet_hand_samples())
        svg = activity.timeline_svg(timeline)
        root = ET.fromstring(svg)
        markers = root.findall('.//{http://www.w3.org/2000/svg}rect[@data-quiet]')
        self.assertEqual([marker.get('data-quiet') for marker in markers], ['1', '3', '2'])
        self.assertTrue(all(marker.get('y') == '324' for marker in markers))
        lines = root.findall('.//{http://www.w3.org/2000/svg}text[@data-bookmark="quiet"]')
        self.assertEqual(len(lines), 4)
        self.assertIn('Quiet hands 1: 1-2s', svg)
        self.assertIn('not continuous stillness or meditation quality', svg)
        saved = timeline['reviewBookmarks'].pop('quietHandWindows')
        self.assertNotIn('data-quiet=', activity.timeline_svg(timeline))
        saved['windows'][0]['binIndex'] = -1
        timeline['reviewBookmarks']['quietHandWindows'] = saved
        with self.assertRaisesRegex(ValueError, 'quiet-hand window bin'):
            activity.timeline_svg(timeline)
        saved['windows'] = saved['windows'] * 2
        with self.assertRaisesRegex(ValueError, 'schema/capacity'):
            activity.timeline_svg(timeline)

    def export_fixture(self):
        from reach_journey_contract import session_bytes
        parent = ROOT / 'build/contract-activity-export'
        parent.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(temporary.cleanup)
        path = Path(temporary.name) / 'session.mdojoxr'
        path.write_bytes(session_bytes([
            {'time': frame.time, 'left': frame.left, 'right': frame.right,
             'source': frame.source_kind} for frame in hand_share_samples()]))
        return path

    def export_cli(self, source, *flags):
        output, errors = io.StringIO(), io.StringIO()
        with redirect_stdout(output), redirect_stderr(errors):
            code = activity.main([str(source), *map(str, flags)])
        return code, output.getvalue(), errors.getvalue()

    def test_svg_export_binds_identity_and_highlights_exact_contrast_bins(self):
        source = self.export_fixture()
        before = source.read_bytes()
        destination = source.parent / 'review.svg'
        original_link = activity.os.link

        def publish(candidate, target):
            self.assertFalse(destination.exists())
            self.assertTrue(Path(candidate).read_text().endswith('</svg>\n'))
            original_link(candidate, target)

        with patch.object(activity.os, 'link', side_effect=publish):
            code, output, errors = self.export_cli(source, '--format', 'svg', '--output', destination)
        self.assertEqual((code, output, errors), (0, '', ''))
        drawing = ET.fromstring(destination.read_text())
        metadata = json.loads(drawing.find('{http://www.w3.org/2000/svg}metadata').text)
        self.assertEqual(metadata['schema'], 'mdojoxr.recordingActivityExport.v1')
        self.assertEqual(metadata['recording']['sha256'], hashlib.sha256(before).hexdigest())
        self.assertEqual(metadata['recording']['frames'], 65)
        self.assertEqual(metadata['recording']['sessionId'], 73)
        markers = drawing.findall('.//{http://www.w3.org/2000/svg}rect[@data-contrast]')
        self.assertEqual([(item.get('data-contrast'), item.get('data-bin')) for item in markers],
                         [('lowerOffHandShare', '0'), ('higherOffHandShare', '1')])
        self.assertIn('Input SHA-256:', destination.read_text())
        self.assertEqual(source.read_bytes(), before)
        self.assertEqual({p.name for p in source.parent.iterdir()}, {'session.mdojoxr', 'review.svg'})
        # A provenance label stays inert XML text even when it contains markup.
        timeline = activity.activity_timeline(hand_share_samples())
        identity = dict(metadata['recording'], path='</metadata><script>unsafe</script>&')
        escaped = ET.fromstring(activity.timeline_svg(timeline, recording=identity))
        self.assertEqual(json.loads(escaped.find('{http://www.w3.org/2000/svg}metadata').text)
                         ['recording']['path'], identity['path'])
        self.assertEqual(escaped.findall('.//{http://www.w3.org/2000/svg}script'), [])

    def test_json_export_uses_reader_digest_and_default_stdout_keeps_old_shape(self):
        source = self.export_fixture()
        destination = source.parent / 'review.json'
        with patch.object(activity, 'read_session', wraps=activity.read_session) as read:
            self.assertEqual(self.export_cli(source, '--output', destination), (0, '', ''))
        read.assert_called_once_with(source, max_bytes=activity.MAX_RECORDING_BYTES,
                                     include_input_digest=True)
        result = json.loads(destination.read_text())
        self.assertEqual(result['recording']['sha256'], hashlib.sha256(source.read_bytes()).hexdigest())
        self.assertEqual(result['timeline']['reviewBookmarks']['handShareContrast']['status'], 'available')
        with patch.object(activity, '_verify_export_input', side_effect=AssertionError('default recheck')), \
             patch.object(recording_identity.hashlib, 'sha256', side_effect=AssertionError('default digest')):
            code, output, errors = self.export_cli(source)
        self.assertEqual((code, errors), (0, ''))
        self.assertNotIn('sha256', json.loads(output)['recording'])

    def test_export_never_replaces_evidence_existing_paths_or_aliases(self):
        source = self.export_fixture()
        existing = source.parent / 'career.json'
        existing.write_bytes(b'existing profile must survive')
        hard = source.parent / 'hardlink.svg'
        os.link(source, hard)
        symbolic = source.parent / 'symlink.svg'
        symbolic.symlink_to(source)
        dangling = source.parent / 'dangling.svg'
        dangling.symlink_to(source.parent / 'absent')

        def snapshot():
            return {p.name: ('link', str(p.readlink())) if p.is_symlink() else ('file', p.read_bytes())
                    for p in source.parent.iterdir()}

        before = snapshot()
        for destination in (source, existing, hard, symbolic, dangling):
            with self.subTest(destination=destination.name):
                code, output, errors = self.export_cli(source, '--format', 'svg', '--output', destination)
                self.assertEqual(code, 2)
                self.assertEqual(output, '')
                self.assertIn('rejected', errors)
                self.assertEqual(snapshot(), before)

    def test_export_mutation_and_publication_failures_leave_no_output_or_staging(self):
        source = self.export_fixture()
        original = source.read_bytes()
        destination = source.parent / 'review.svg'
        verify = activity._verify_export_input

        def changed(path, expected):
            path.write_bytes(original + b'changed after admission')
            verify(path, expected)

        with patch.object(activity, '_verify_export_input', side_effect=changed):
            code, output, errors = self.export_cli(source, '--format', 'svg', '--output', destination)
        self.assertEqual((code, output), (2, ''))
        self.assertIn('recording changed during activity export', errors)
        self.assertEqual(list(source.parent.iterdir()), [source])
        self.assertEqual(source.read_bytes(), original + b'changed after admission')
        source.write_bytes(original)
        with patch.object(activity.os, 'link', side_effect=OSError('publication fixture failure')):
            code, output, errors = self.export_cli(source, '--output', destination)
        self.assertEqual((code, output), (2, ''))
        self.assertIn('publication fixture failure', errors)
        self.assertEqual(list(source.parent.iterdir()), [source])
        self.assertEqual(source.read_bytes(), original)
        source.write_bytes(original + b'incomplete tail')
        code, output, errors = self.export_cli(source, '--output', destination)
        self.assertEqual((code, output), (2, ''))
        self.assertIn('incomplete tail', errors)
        self.assertEqual(list(source.parent.iterdir()), [source])

    def test_export_recheck_read_budget_includes_only_one_overflow_byte(self):
        class ObservedBytes(io.BytesIO):
            read_bytes = 0

            def read(self, size=-1):
                result = super().read(size)
                self.read_bytes += len(result)
                return result

        offered = ObservedBytes(b'x' * 100)
        with patch.object(activity, 'MAX_RECORDING_BYTES', 8), \
             patch.object(Path, 'open', return_value=offered), \
             self.assertRaisesRegex(ValueError, 'exceeds byte budget'):
            activity._verify_export_input(Path('fixture'), '0' * 64)
        self.assertEqual(offered.read_bytes, 9)

    def test_hand_share_contrast_selects_extremes_with_earliest_ties(self):
        timeline = activity.activity_timeline(hand_share_samples())
        contrast = timeline['reviewBookmarks']['handShareContrast']
        self.assertEqual(contrast['schema'], 'mdojoxr.handShareContrast.v1')
        self.assertEqual(contrast['status'], 'available')
        self.assertEqual(contrast['eligibleWindows'], 4)
        self.assertEqual(contrast['shareDifference'], .75)
        for key, index, share in (('lowerOffHandShare', 0, .125), ('higherOffHandShare', 1, .875)):
            window = contrast[key]
            self.assertEqual(window['binIndex'], index)
            self.assertEqual(window['offHandShare'], share)
            self.assertEqual(window['startSeconds'], float(index))
            self.assertEqual(window['endSeconds'], float(index + 1))
            self.assertEqual(window['comparableFraction'], 1.)
        contrast['lowerOffHandShare']['offHandShare'] = 999
        self.assertEqual(timeline['bins'][0]['pairedHands']['offHandShare'], .125)

    def test_hand_share_contrast_requires_two_qualifying_distinct_windows(self):
        for frames in ([], hand_share_samples((.125,)),
                       [sample(0.), sample(.0625, right=(.4, 1.1, -.4))]):
            contrast = activity.activity_timeline(frames)['reviewBookmarks']['handShareContrast']
            self.assertEqual(contrast['status'], 'insufficient-comparable-windows')
            self.assertIsNone(contrast['lowerOffHandShare'])
            self.assertIsNone(contrast['higherOffHandShare'])
        for shares in ((.5, .5), (.375, .5)):
            contrast = activity.activity_timeline(hand_share_samples(shares))['reviewBookmarks']['handShareContrast']
            self.assertEqual(contrast['status'], 'no-clear-share-contrast')
            self.assertIsNone(contrast['shareDifference'])
        threshold = activity.activity_timeline(hand_share_samples((.375, .625)))
        self.assertEqual(threshold['reviewBookmarks']['handShareContrast']['shareDifference'], .25)

    def test_hand_share_contrast_withdraws_under_observed_or_tiny_motion(self):
        from copy import deepcopy
        bins = activity.activity_timeline(hand_share_samples())['bins']
        for family, field, value in (
                ('pairedHands', 'observedSeconds', .49),
                ('pairedCoverage', 'comparableFraction', .79),
                ('pairedCoverage', 'comparableFraction', None)):
            with self.subTest(field=field):
                changed = deepcopy(bins)
                for bucket in changed:
                    bucket[family][field] = value
                result = activity._hand_share_contrast(changed)
                self.assertEqual(result['eligibleWindows'], 0)
                self.assertEqual(result['status'], 'insufficient-comparable-windows')
        frames = [replace(frame, left=tuple(value / 64 for value in frame.left),
                          right=tuple(value / 64 for value in frame.right))
                  for frame in hand_share_samples()]
        self.assertEqual(activity.activity_timeline(frames)['reviewBookmarks']
                         ['handShareContrast']['eligibleWindows'], 0)

    def test_hand_share_contrast_respects_continuity_and_source_origin(self):
        frames = hand_share_samples()
        saved = [asdict(frame) for frame in frames]
        baseline = activity.activity_timeline(frames)['reviewBookmarks']['handShareContrast']
        shifted = [replace(frame, time=frame.time + 64) for frame in frames]
        self.assertEqual(activity.activity_timeline(shifted)['reviewBookmarks']['handShareContrast'], baseline)
        for excluded in (
                [replace(frame, left_tracked=False) for frame in frames],
                [replace(frame, time=frame.time * 16) for frame in frames],
                [replace(frame, source_kind=frame.index % 2) for frame in frames]):
            contrast = activity.activity_timeline(excluded)['reviewBookmarks']['handShareContrast']
            self.assertEqual(contrast['eligibleWindows'], 0)
        self.assertEqual([asdict(frame) for frame in frames], saved)

    def test_hand_share_contrast_svg_and_legacy_projection(self):
        timeline = activity.activity_timeline(hand_share_samples())
        svg = activity.timeline_svg(timeline)
        root = ET.fromstring(svg)
        lines = root.findall('.//{http://www.w3.org/2000/svg}text[@data-bookmark="hand-share"]')
        self.assertEqual(len(lines), 4)
        self.assertIn('75.0 percentage points', svg)
        self.assertIn('12.5% off-hand', svg)
        self.assertIn('not a balance score or training target', svg)
        timeline['reviewBookmarks'].pop('handShareContrast')
        self.assertNotIn('data-bookmark="hand-share"', activity.timeline_svg(timeline))

    def test_incremental_fold_finishes_only_complete_input_and_seals_once(self):
        frames = [sample(0.), sample(.0625, right=(.4, 1.1, -.4)), sample(.125)]
        timeline = activity.ActivityTimeline(frames)
        with self.assertRaisesRegex(ValueError, 'complete frame sequence'):
            timeline.finish()
        timeline.observe(frames[0])
        with self.assertRaisesRegex(ValueError, 'complete frame sequence'):
            timeline.finish()
        for frame in frames[1:]:
            timeline.observe(frame)
        result = timeline.finish()
        saved = json.loads(json.dumps(result))
        self.assertEqual(timeline.finish(), saved)
        self.assertEqual(sum(bucket['samples'] for bucket in result['bins']), 3)
        with self.assertRaisesRegex(ValueError, 'another frame'):
            timeline.observe(sample(.125))
        self.assertEqual(activity.ActivityTimeline([]).finish(), activity.activity_timeline([]))

    def test_incremental_fold_rejects_wrong_span_source_and_extra_frames(self):
        timeline = activity.ActivityTimeline([sample(1.), sample(2.)])
        for frame in (sample(0.), sample(1.5), sample(1., source_kind=99)):
            with self.subTest(frame=frame), self.assertRaises(ValueError):
                timeline.observe(frame)
        timeline.observe(sample(1.))
        with self.assertRaises(ValueError):
            timeline.observe(sample(3.))
        timeline.observe(sample(2.))
        with self.assertRaises(ValueError):
            timeline.observe(sample(2.))
        self.assertEqual(sum(bucket['samples'] for bucket in timeline.finish()['bins']), 2)
        missing_end = activity.ActivityTimeline([sample(1.), sample(2.)])
        missing_end.observe(sample(1.))
        missing_end.observe(sample(1.5))
        with self.assertRaisesRegex(ValueError, 'declared source end'):
            missing_end.finish()

    def test_incremental_fold_does_not_retain_its_input_sequence(self):
        class Frames(list):
            pass
        frames = Frames([sample(0.), sample(.0625)])
        retained = weakref.ref(frames)
        timeline = activity.ActivityTimeline(frames)
        del frames
        self.assertIsNone(retained())
        timeline.observe(sample(0.))
        timeline.observe(sample(.0625))
        self.assertEqual(timeline.finish()['pairedHandActivity']['summary']['steps'], 1)

    def test_bookmarks_rank_paired_motion_with_coverage_and_independent_values(self):
        frames = []
        for second, travel in enumerate((.1, .3, .2, .3)):
            frames += [sample(float(second)), sample(second + .0625,
                left=(-.3 + travel / 2, 1.1, -.4), right=(.3 + travel / 2, 1.1, -.4))]
        frames.append(sample(4.))
        timeline = activity.activity_timeline(frames)
        bookmarks = timeline['reviewBookmarks']
        self.assertEqual(bookmarks['schema'], 'mdojoxr.recordingReviewBookmarks.v1')
        self.assertEqual(bookmarks['maximumPerKind'], 3)
        windows = bookmarks['motionWindows']
        self.assertEqual([window['binIndex'] for window in windows], [1, 3, 2])
        for window in windows:
            bucket = timeline['bins'][window['binIndex']]
            self.assertEqual((window['startSeconds'], window['endSeconds']),
                             (bucket['startSeconds'], bucket['endSeconds']))
            self.assertAlmostEqual(window['pairedTravelM'],
                bucket['pairedHands']['offHandTravelM'] + bucket['pairedHands']['saberTravelM'])
            self.assertEqual(window['jointlyObservedSeconds'], bucket['pairedHands']['observedSeconds'])
            self.assertEqual(window['comparableFraction'], bucket['pairedCoverage']['comparableFraction'])
            self.assertLess(window['comparableFraction'], 1.)
        before = timeline['bins'][1]['pairedHands']['observedSeconds']
        windows[0]['jointlyObservedSeconds'] = 999.
        self.assertEqual(timeline['bins'][1]['pairedHands']['observedSeconds'], before)

    def test_bookmarks_rank_exact_gaps_with_earliest_tie_and_frame_identity(self):
        timeline = activity.activity_timeline([sample(time, index=index)
            for index, time in enumerate((100., 101., 103., 105., 108., 112.))])
        gaps = timeline['reviewBookmarks']['sampleGaps']
        self.assertEqual([gap['sampleSpacingSeconds'] for gap in gaps], [4., 3., 2.])
        self.assertEqual([(gap['startSeconds'], gap['endSeconds']) for gap in gaps],
                         [(8., 12.), (5., 8.), (1., 3.)])
        self.assertEqual([gap['endingFrameIndex'] for gap in gaps], [5, 4, 2])

    def test_bookmarks_do_not_invent_motion_from_excluded_or_stationary_pairs(self):
        cases = ([], [sample(0.)], [sample(0.), sample(.0625)],
                 [sample(0.), sample(0., right=(.4, 1.1, -.4))],
                 [sample(0.), sample(2., right=(.4, 1.1, -.4))],
                 [sample(0.), sample(.0625, source_kind=1, right=(.4, 1.1, -.4))],
                 [sample(0.), sample(.0625, left_tracked=False, right=(.4, 1.1, -.4))],
                 [sample(0.), sample(.0625, right=(2., 1.1, -.4))])
        for frames in cases:
            with self.subTest(frames=frames):
                self.assertEqual(activity.activity_timeline(frames)
                                 ['reviewBookmarks']['motionWindows'], [])

    def test_bookmarks_are_source_relative_and_gap_output_is_bounded(self):
        frames = [sample(0.), sample(.0625, right=(.4, 1.1, -.4)),
                  sample(2.0625), sample(2.125, right=(.4, 1.1, -.4))]
        saved = [asdict(frame) for frame in frames]
        original = activity.activity_timeline(frames)['reviewBookmarks']
        shifted = activity.activity_timeline([replace(frame, time=frame.time + 32.)
                                             for frame in frames])['reviewBookmarks']
        self.assertEqual(original, shifted)
        self.assertEqual([asdict(frame) for frame in frames], saved)
        long = activity.activity_timeline([sample(float(i), index=i) for i in range(2000)])
        self.assertEqual(len(long['reviewBookmarks']['sampleGaps']), 3)
        self.assertEqual([gap['endingFrameIndex'] for gap in long['reviewBookmarks']['sampleGaps']],
                         [1, 2, 3])

    def test_bookmark_svg_explains_evidence_and_legacy_timelines_still_render(self):
        timeline = activity.activity_timeline([sample(0.),
            sample(.0625, right=(.4, 1.1, -.4)), sample(2.0625)])
        svg = activity.timeline_svg(timeline)
        root = ET.fromstring(svg)
        ns = {'s': 'http://www.w3.org/2000/svg'}
        self.assertEqual(len(root.findall('.//s:text[@data-bookmark="motion"]', ns)), 1)
        self.assertEqual(len(root.findall('.//s:text[@data-bookmark="gap"]', ns)), 1)
        self.assertIn('Review bookmarks', svg)
        self.assertIn('paired travel', svg)
        self.assertIn('comparable', svg)
        self.assertIn('not tracking-loss duration', svg)
        self.assertGreater(float(root.get('viewBox').split()[-1]), 454.)
        timeline.pop('reviewBookmarks')
        self.assertNotIn('Review bookmarks', activity.timeline_svg(timeline))
        timeline['reviewBookmarks'] = {'schema': 'mdojoxr.recordingReviewBookmarks.v1',
            'motionWindows': [{}] * 4, 'sampleGaps': []}
        with self.assertRaises(ValueError):
            activity.timeline_svg(timeline)
        timeline['reviewBookmarks'] = []
        with self.assertRaises(ValueError):
            activity.timeline_svg(timeline)

    def test_empty_and_equal_time_samples_remain_honest(self):
        empty = activity.activity_timeline([])
        self.assertFalse(empty['available'])
        self.assertEqual(empty['bins'], [])
        result = activity.activity_timeline([sample(7.), sample(7., right_grip=1.)])
        self.assertEqual(result['sourceOriginSeconds'], 7.)
        self.assertEqual(result['sourceSeconds'], 0.)
        self.assertEqual(len(result['bins']), 1)
        self.assertEqual(result['bins'][0]['samples'], 2)
        self.assertEqual(result['bins'][0]['rightGripSamples'], 1)
        self.assertEqual(pose_total(result, 'saber', 'observedSeconds'), 0.)

    def test_origin_shift_and_aggregation_do_not_mutate_frames(self):
        frames = [sample(0.), sample(.0625, right=(.4, 1.1, -.4)), sample(.125)]
        saved = [asdict(frame) for frame in frames]
        result = activity.activity_timeline(frames)
        shifted = activity.activity_timeline([replace(frame, time=frame.time + 32.) for frame in frames])
        self.assertEqual(result['bins'], shifted['bins'])
        self.assertEqual([asdict(frame) for frame in frames], saved)
        result['bins'][0]['trackedSamples']['head'] = 0
        self.assertTrue(frames[0].head_tracked)

    def test_bin_boundaries_include_final_sample_once(self):
        frames = [sample(0., right_trigger=.5), sample(.5, right_trigger=.51),
                  sample(1., right_grip=1.), sample(1.5), sample(2.)]
        result = activity.activity_timeline(frames)
        self.assertEqual([bucket['samples'] for bucket in result['bins']], [2, 3])
        self.assertEqual([bucket['rightTriggerSamples'] for bucket in result['bins']], [1, 0])
        self.assertEqual([bucket['rightGripSamples'] for bucket in result['bins']], [0, 1])
        self.assertEqual(result['bins'][-1]['endSeconds'], 2.)

    def test_long_recordings_have_bounded_empty_bins_without_interpolation(self):
        result = activity.activity_timeline([sample(0.), sample(1_000_000., right_trigger=1.)])
        self.assertEqual(len(result['bins']), activity.MAX_BINS)
        self.assertEqual(sum(bucket['samples'] for bucket in result['bins']), 2)
        self.assertTrue(all(bucket['samples'] == 0 for bucket in result['bins'][1:-1]))
        self.assertEqual(sum(bucket['rightTriggerSamples'] for bucket in result['bins']), 1)
        self.assertAlmostEqual(pose_total(result, 'saber', 'observedSeconds'), .1)
        self.assertEqual(result['bins'][-1]['sampleGaps'], 1)
        self.assertLess(len(json.dumps(result, allow_nan=False)), 100_000)

    def test_raw_input_counts_do_not_imply_tracked_contact(self):
        result = activity.activity_timeline([sample(0., right_tracked=False,
                                                   right_trigger=1., right_grip=1.)])
        bucket = result['bins'][0]
        self.assertEqual(bucket['rightTriggerSamples'], 1)
        self.assertEqual(bucket['rightGripSamples'], 1)
        self.assertEqual(bucket['trackedSamples']['saber'], 0)
        self.assertEqual(bucket['poses']['saber']['steps'], 0)
        self.assertNotIn('hits', bucket)
        self.assertTrue(any('gameplay events' in limit for limit in result['limits']))

    def test_pose_loss_reanchors_only_the_affected_hand(self):
        result = activity.activity_timeline([
            sample(0.), sample(.05, left_tracked=False, right=(.4, 1.1, -.4)),
            sample(.1, left=(-.1, 1.1, -.4), right=(.5, 1.1, -.4))])
        self.assertEqual(pose_total(result, 'offHand', 'travelM'), 0.)
        self.assertAlmostEqual(pose_total(result, 'saber', 'travelM'), .2)
        self.assertEqual(result['poseReanchors']['offHand']['trackingLoss'], 1)
        self.assertEqual(result['poseReanchors']['saber']['trackingLoss'], 0)

    def test_source_handoff_does_not_create_motion(self):
        result = activity.activity_timeline([
            sample(0.), sample(.05, source_kind=1, right=(.5, 1.1, -.4)),
            sample(.1, source_kind=1, right=(.6, 1.1, -.4))])
        self.assertAlmostEqual(pose_total(result, 'saber', 'travelM'), .1)
        self.assertEqual(result['bins'][0]['sourceTransitions'], 1)
        self.assertEqual(result['bins'][0]['sourceKinds'], [1, SOURCE_DESKTOP])
        self.assertEqual(result['poseReanchors']['saber']['sourceChange'], 1)

    def test_teleport_is_excluded_and_next_plausible_step_survives(self):
        result = activity.activity_timeline([
            sample(0.), sample(.05, right=(1., 1.1, -.4)), sample(.1, right=(1.1, 1.1, -.4))])
        self.assertAlmostEqual(pose_total(result, 'saber', 'travelM'), .1)
        self.assertEqual(result['poseReanchors']['saber']['teleport'], 1)
        self.assertEqual(pose_total(result, 'saber', 'steps'), 1)

    def test_gaps_are_visible_without_continuous_time_credit(self):
        result = activity.activity_timeline([
            sample(0.), sample(.05, right=(.4, 1.1, -.4)), sample(2.05, right=(.5, 1.1, -.4))])
        self.assertEqual(result['bins'][1]['samples'], 0)
        self.assertEqual(result['bins'][-1]['sampleGaps'], 1)
        self.assertAlmostEqual(result['bins'][-1]['maximumSampleGapSeconds'], 2.)
        self.assertAlmostEqual(result['bins'][-1]['unobservedSampleSeconds'], 1.9)
        self.assertAlmostEqual(pose_total(result, 'saber', 'observedSeconds'), .15)
        self.assertAlmostEqual(pose_total(result, 'saber', 'travelM'), .2)
        self.assertEqual(result['poseReanchors']['saber']['timingGap'], 1)

    def test_invalid_time_or_source_cannot_publish_a_timeline(self):
        for frames in ([sample(float('nan'))], [sample(float('inf'))],
                       [sample(1.), sample(0.)], [sample(0.), sample(.1, source_kind=99)]):
            with self.subTest(frames=frames), self.assertRaises(ValueError):
                activity.activity_timeline(frames)

    def test_svg_is_bounded_and_marks_gaps_and_unobserved_bins(self):
        timeline = activity.activity_timeline([sample(0.), sample(1000., right_grip=1.)])
        svg = activity.timeline_svg(timeline)
        drawing = ET.fromstring(svg)
        ns = {'s': 'http://www.w3.org/2000/svg'}
        self.assertEqual(drawing.tag, '{http://www.w3.org/2000/svg}svg')
        self.assertEqual(len(drawing.findall('.//s:rect', ns)), 1 + activity.MAX_BINS * 18)
        self.assertEqual(len(drawing.findall('.//s:path', ns)), 1)
        self.assertIn('no observations', svg)
        self.assertIn('does not establish hits', svg)
        self.assertLess(len(svg), 180_000)
        self.assertIn('No recorded samples', activity.timeline_svg(activity.activity_timeline([])))
        with self.assertRaises(ValueError):
            activity.timeline_svg({'schema': activity.SCHEMA, 'bins': [{}] * (activity.MAX_BINS + 1)})

    def test_motion_rows_share_a_scale_for_bilateral_comparison(self):
        timeline = activity.activity_timeline([
            sample(0.), sample(.05, left=(-.1, 1.1, -.4), right=(.4, 1.1, -.4))])
        drawing = ET.fromstring(activity.timeline_svg(timeline))
        ns = {'s': 'http://www.w3.org/2000/svg'}
        left = drawing.find('.//s:g[@data-row="Off-hand path"]', ns)
        right = drawing.find('.//s:g[@data-row="Saber path"]', ns)
        self.assertAlmostEqual(float(left.findall('s:rect', ns)[1].get('width')),
                               2 * float(right.findall('s:rect', ns)[1].get('width')))

    def test_paired_share_uses_joint_intervals_instead_of_independent_totals(self):
        frames = [sample(0.),
                  sample(.05, left_tracked=False, right=(.4, 1.1, -.4)),
                  sample(.1, left=(-.1, 1.1, -.4), right=(.5, 1.1, -.4)),
                  sample(.15, left=(0., 1.1, -.4), right=(.6, 1.1, -.4))]
        saved = [asdict(frame) for frame in frames]
        result = activity.activity_timeline(frames)
        pair = result['pairedHandActivity']['summary']
        self.assertEqual(result['pairedHandActivity']['schema'], activity.PAIRED_SCHEMA)
        self.assertEqual(pair['steps'], 1)
        self.assertEqual(pair['state'], 'moving')
        self.assertAlmostEqual(pair['observedSeconds'], .05)
        self.assertAlmostEqual(pair['offHandTravelM'], .1)
        self.assertAlmostEqual(pair['saberTravelM'], .1)
        self.assertAlmostEqual(pair['offHandShare'], .5)
        self.assertAlmostEqual(pose_total(result, 'saber', 'travelM'), .3)
        self.assertEqual([asdict(frame) for frame in frames], saved)
        pair['steps'] = 99
        self.assertEqual(result['bins'][0]['pairedHands']['steps'], 1)

    def test_pair_share_is_travel_weighted_across_bins(self):
        result = activity.activity_timeline([
            sample(0.), sample(.05, left=(-.1, 1.1, -.4)),
            sample(1., left=(-.1, 1.1, -.4)),
            sample(1.05, left=(-.1, 1.1, -.4), right=(.4, 1.1, -.4))])
        self.assertEqual([bucket['pairedHands']['offHandShare'] for bucket in result['bins']], [1., 0.])
        pair = result['pairedHandActivity']['summary']
        self.assertAlmostEqual(pair['offHandShare'], 2 / 3)
        self.assertEqual(pair['steps'], 2)
        self.assertAlmostEqual(pair['observedSeconds'], .1)
        for field in ('steps', 'observedSeconds', 'offHandTravelM', 'saberTravelM'):
            self.assertAlmostEqual(pair[field], sum(bucket['pairedHands'][field] for bucket in result['bins']))

    def test_pair_excludes_source_handoff_teleport_and_timing_gap(self):
        first = [sample(0.), sample(.05, left=(-.2, 1.1, -.4), right=(.4, 1.1, -.4))]
        cases = {
            'source': [sample(.1, source_kind=1, left=(-.1, 1.1, -.4), right=(.5, 1.1, -.4)),
                       sample(.15, source_kind=1, left=(0., 1.1, -.4), right=(.6, 1.1, -.4))],
            'teleport': [sample(.1, left=(1., 1.1, -.4), right=(.5, 1.1, -.4)),
                         sample(.15, left=(1.1, 1.1, -.4), right=(.6, 1.1, -.4))],
            'gap': [sample(2., left=(-.1, 1.1, -.4), right=(.5, 1.1, -.4)),
                    sample(2.05, left=(0., 1.1, -.4), right=(.6, 1.1, -.4))],
        }
        for reason, ending in cases.items():
            with self.subTest(reason=reason):
                pair = activity.activity_timeline(first + ending)['pairedHandActivity']['summary']
                self.assertEqual(pair['steps'], 2)
                self.assertAlmostEqual(pair['observedSeconds'], .1)
                self.assertAlmostEqual(pair['offHandTravelM'], .2)
                self.assertAlmostEqual(pair['saberTravelM'], .2)
                self.assertAlmostEqual(pair['offHandShare'], .5)

    def test_stationary_and_unobserved_pairs_have_no_invented_share(self):
        for frames in ([], [sample(0.)], [sample(0.), sample(0., right=(.4, 1.1, -.4))],
                       [sample(0., right_tracked=False), sample(.05, right_tracked=False)]):
            with self.subTest(frames=frames):
                pair = activity.activity_timeline(frames)['pairedHandActivity']['summary']
                self.assertEqual(pair['state'], 'unobserved')
                self.assertEqual(pair['steps'], 0)
                self.assertIsNone(pair['offHandShare'])
        result = activity.activity_timeline([sample(0.), sample(.05)])
        pair = result['pairedHandActivity']['summary']
        self.assertEqual(pair['state'], 'stationary')
        self.assertEqual(pair['steps'], 1)
        self.assertAlmostEqual(pair['observedSeconds'], .05)
        self.assertIsNone(pair['offHandShare'])
        self.assertIn('no sampled hand travel', activity.timeline_svg(result))
        drawing = ET.fromstring(activity.timeline_svg(result))
        row = drawing.find('.//{http://www.w3.org/2000/svg}g[@data-row="Paired hand share"]')
        self.assertEqual(row.find('{http://www.w3.org/2000/svg}rect').get('fill'), '#164e63')

    def test_coverage_distinguishes_low_activity_from_missing_observations(self):
        timeline = activity.activity_timeline([
            sample(0.), sample(.0625, left_tracked=False),
            sample(.125), sample(.1875)])
        coverage = timeline['pairedObservationCoverage']
        self.assertEqual(coverage['schema'], 'mdojoxr.pairedObservationCoverage.v1')
        summary = coverage['summary']
        self.assertEqual(summary['positiveTimePairs'], 3)
        self.assertEqual(summary['spanSeconds'], .1875)
        self.assertEqual(summary['comparableSeconds'], .0625)
        self.assertEqual(summary['excludedSeconds']['trackingUnavailable'], .125)
        self.assertAlmostEqual(summary['comparableFraction'], 1 / 3)
        # No travel does not mean no observation: the valid pair is stationary.
        self.assertEqual(timeline['pairedHandActivity']['summary']['state'], 'stationary')
        self.assertIsNone(timeline['pairedHandActivity']['summary']['offHandShare'])
        self.assertEqual(summary['comparableSeconds'],
                         timeline['pairedHandActivity']['summary']['observedSeconds'])

    def test_coverage_exclusion_reasons_partition_spans_without_motion_credit(self):
        cases = (
            ('sourceChange', sample(.0625, source_kind=1, left_tracked=False)),
            ('sampleGap', sample(2., left_tracked=False)),
            ('trackingUnavailable', sample(.0625, right_tracked=False)),
            ('poseReanchor', sample(.0625, right=(1., 1.1, -.4))),
        )
        for reason, ending in cases:
            with self.subTest(reason=reason):
                timeline = activity.activity_timeline([sample(0.), ending])
                summary = timeline['pairedObservationCoverage']['summary']
                self.assertEqual(summary['positiveTimePairs'], 1)
                self.assertEqual(summary['spanSeconds'], ending.time)
                self.assertEqual(summary['comparableSeconds'], 0.)
                self.assertEqual(summary['comparableFraction'], 0.)
                self.assertEqual(summary['excludedSeconds'][reason], ending.time)
                self.assertEqual(sum(summary['excludedSeconds'].values()), ending.time)
                self.assertEqual(timeline['pairedHandActivity']['summary']['steps'], 0)

    def test_coverage_aggregation_is_time_weighted_bounded_and_origin_invariant(self):
        frames = [sample(0.), sample(.0625), sample(1.0625), sample(1.125)]
        original = [asdict(frame) for frame in frames]
        timeline = activity.activity_timeline(frames)
        coverage = timeline['pairedObservationCoverage']['summary']
        self.assertEqual(coverage['comparableSeconds'], .125)
        self.assertEqual(coverage['excludedSeconds']['sampleGap'], 1.)
        self.assertEqual(coverage['spanSeconds'], 1.125)
        self.assertAlmostEqual(coverage['comparableFraction'], 1 / 9)
        bins = [bucket['pairedCoverage'] for bucket in timeline['bins']]
        self.assertAlmostEqual(coverage['spanSeconds'], sum(b['spanSeconds'] for b in bins))
        self.assertNotAlmostEqual(coverage['comparableFraction'],
                                  sum(b['comparableFraction'] for b in bins) / len(bins))
        shifted = activity.activity_timeline([replace(f, time=f.time + 32.) for f in frames])
        self.assertEqual(timeline['pairedObservationCoverage'], shifted['pairedObservationCoverage'])
        self.assertEqual(timeline['bins'], shifted['bins'])
        self.assertEqual([asdict(frame) for frame in frames], original)
        coverage['excludedSeconds']['sampleGap'] = 99.
        self.assertEqual(sum(b['excludedSeconds']['sampleGap'] for b in bins), 1.)

    def test_coverage_zero_time_and_cap_boundary_never_invent_time(self):
        for frames in ([], [sample(0.)], [sample(0.), sample(0.)]):
            with self.subTest(frames=frames):
                summary = activity.activity_timeline(frames)['pairedObservationCoverage']['summary']
                self.assertEqual(summary['positiveTimePairs'], 0)
                self.assertEqual(summary['spanSeconds'], 0.)
                self.assertEqual(summary['comparableSeconds'], 0.)
                self.assertIsNone(summary['comparableFraction'])
                self.assertEqual(summary['zeroTimePairs'], max(0, len(frames) - 1))
        # Preserve the shared helper's tolerance without exceeding its time cap.
        end = session_reader.MAX_TRUSTED_POSE_STEP_SECONDS + 5.e-10
        timeline = activity.activity_timeline([sample(0.), sample(end)])
        coverage = timeline['pairedObservationCoverage']['summary']
        self.assertEqual(coverage['comparableSeconds'],
                         timeline['pairedHandActivity']['summary']['observedSeconds'])
        self.assertAlmostEqual(coverage['spanSeconds'], end, places=12)
        self.assertGreater(coverage['excludedSeconds']['sampleGap'], 0.)
        self.assertLessEqual(coverage['comparableFraction'], 1.)

    def test_coverage_svg_explains_exclusion_and_supports_historical_timelines(self):
        timeline = activity.activity_timeline([sample(0.), sample(2.)])
        svg = activity.timeline_svg(timeline)
        ns = {'s': 'http://www.w3.org/2000/svg'}
        rows = ET.fromstring(svg).findall('.//s:g[@data-row="Paired coverage"]', ns)
        self.assertEqual(len(rows), len(timeline['bins']))
        row = rows[-1]  # The long interval belongs to its ending sample's bin.
        self.assertEqual(row.find('s:rect', ns).get('fill'), '#7c2d12')
        self.assertIn('sample gap', row.find('s:title', ns).text)
        self.assertIn('0.0% comparable', row.find('s:title', ns).text)
        self.assertIn('ending sample', row.find('s:title', ns).text)
        timeline.pop('pairedObservationCoverage')
        for bucket in timeline['bins']:
            bucket.pop('pairedCoverage')
        self.assertIn('coverage unavailable', activity.timeline_svg(timeline))

    def test_main_report_coverage_agrees_with_timeline_and_owns_its_snapshot(self):
        mixed = [sample(0.), sample(.0625, left_tracked=False), sample(.125), sample(.1875),
                 sample(2.1875), sample(2.25, source_kind=1),
                 sample(2.3125, source_kind=1, right=(1., 1.1, -.4)),
                 sample(2.375, source_kind=1, right=(1., 1.1, -.4)),
                 sample(2.375, source_kind=1, right=(1., 1.1, -.4))]
        cases = ([], [sample(0.)], [sample(0.), sample(0.)],
                 [sample(0.), sample(.0625)], mixed,
                 [sample(0.), sample(session_reader.MAX_TRUSTED_POSE_STEP_SECONDS + 5.e-10)])
        for frames in cases:
            with self.subTest(frames=frames):
                before = [asdict(frame) for frame in frames]
                report = review.Report()
                for frame in frames:
                    report.update(frame)
                facts = review.report_dict(Path('coverage.mdojoxr'), report)['pairedObservationCoverage']
                expected = activity.activity_timeline(frames)['pairedObservationCoverage']
                self.assertEqual(facts, expected)
                facts['summary']['excludedSeconds']['sampleGap'] = 999.
                facts['exclusionPriority'].clear()
                self.assertEqual(review.report_dict(Path('coverage.mdojoxr'), report)
                                 ['pairedObservationCoverage'], expected)
                self.assertEqual([asdict(frame) for frame in frames], before)

    def test_one_sided_motion_and_paired_svg_are_descriptive(self):
        for changes, expected in (({'right': (.4, 1.1, -.4)}, 0.),
                                  ({'left': (-.2, 1.1, -.4)}, 1.)):
            result = activity.activity_timeline([sample(0.), sample(.05, **changes)])
            self.assertEqual(result['pairedHandActivity']['summary']['offHandShare'], expected)
            svg = activity.timeline_svg(result)
            drawing = ET.fromstring(svg)
            row = drawing.find('.//{http://www.w3.org/2000/svg}g[@data-row="Paired hand share"]')
            self.assertIsNotNone(row)
            self.assertEqual(row.find('{http://www.w3.org/2000/svg}rect').get('fill'), '#a78bfa')
            self.assertIn('not a technique score', svg)
            self.assertIn('not a training target', svg)
        # Historical activity-v1 JSON remains renderable without the addition.
        result.pop('pairedHandActivity')
        for bucket in result['bins']:
            bucket.pop('pairedHands')
        self.assertIn('share unavailable', activity.timeline_svg(result))

    def test_cli_json_svg_and_corruption_are_read_only(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            raw = Path(temporary) / 'session.mdojoxr'
            original = recording_bytes()
            raw.write_bytes(original)
            for format in ('json', 'svg'):
                output = io.StringIO()
                with patch.object(sys, 'argv', ['recording_activity.py', str(raw), '--format', format]), \
                     redirect_stdout(output):
                    self.assertEqual(activity.main(), 0)
                if format == 'json':
                    report = json.loads(output.getvalue())
                    self.assertEqual(report['recording']['frames'], 421)
                    self.assertEqual(sum(bucket['samples'] for bucket in report['timeline']['bins']), 421)
                    self.assertEqual(report['timeline']['sourceSeconds'], 30.)
                    bookmarks = report['timeline']['reviewBookmarks']
                    self.assertEqual(bookmarks['schema'], activity.BOOKMARK_SCHEMA)
                    self.assertLessEqual(len(bookmarks['motionWindows']), 3)
                    self.assertLessEqual(len(bookmarks['sampleGaps']), 3)
                    pair = report['timeline']['pairedHandActivity']
                    self.assertEqual(pair['schema'], activity.PAIRED_SCHEMA)
                    self.assertGreater(pair['summary']['steps'], 0)
                    streamed_report = review.report_dict(raw, review.read_report(raw))
                    streamed = streamed_report['pairedHandMotion']
                    for stream_key, timeline_key in (('steps', 'steps'),
                            ('observedSeconds', 'observedSeconds'),
                            ('leftPathMeters', 'offHandTravelM'), ('rightPathMeters', 'saberTravelM')):
                        self.assertAlmostEqual(streamed[stream_key], pair['summary'][timeline_key])
                    coverage = streamed_report['pairedObservationCoverage']['summary']
                    expected = report['timeline']['pairedObservationCoverage']['summary']
                    for key in ('comparableSeconds', 'spanSeconds', 'comparableFraction'):
                        self.assertAlmostEqual(coverage[key], expected[key])
                    for reason, seconds in expected['excludedSeconds'].items():
                        self.assertAlmostEqual(coverage['excludedSeconds'][reason], seconds)
                else:
                    ET.fromstring(output.getvalue())
                    self.assertIn('Review bookmarks', output.getvalue())
                self.assertEqual(raw.read_bytes(), original)
            for corrupt in (original + b'incomplete', original[:-1], b'broken header'):
                raw.write_bytes(corrupt)
                output, errors = io.StringIO(), io.StringIO()
                with patch.object(sys, 'argv', ['recording_activity.py', str(raw)]), \
                     redirect_stdout(output), redirect_stderr(errors):
                    self.assertEqual(activity.main(), 2)
                self.assertEqual(output.getvalue(), '')
                self.assertIn('rejected', errors.getvalue())
                self.assertEqual(raw.read_bytes(), corrupt)

    def test_cli_read_budget_rejects_before_decoding(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            raw = Path(temporary) / 'session.mdojoxr'
            raw.write_bytes(recording_bytes())
            with patch.object(activity, 'MAX_RECORDING_BYTES', 8), \
                 patch.object(activity, 'read_session', side_effect=AssertionError('oversized read')), \
                 patch.object(sys, 'argv', ['recording_activity.py', str(raw)]), \
                 redirect_stderr(io.StringIO()), redirect_stdout(io.StringIO()):
                self.assertEqual(activity.main(), 2)

    def test_cli_does_not_retain_all_decoded_frames(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            path = Path(temporary) / 'session.mdojoxr'
            original = recording_bytes()
            path.write_bytes(original)
            decode = session_reader.parse_tracking_frame
            live = weakref.WeakSet()
            peak = 0
            decoded = 0

            def observed_decode(raw):
                nonlocal peak, decoded
                frame = decode(raw)
                live.add(frame)
                peak = max(peak, len(live))
                decoded += 1
                return frame

            output = io.StringIO()
            with patch.object(session_reader, 'parse_tracking_frame', side_effect=observed_decode), \
                 patch.object(activity, 'parse_tracking_frame', side_effect=observed_decode, create=True), \
                 patch.object(sys, 'argv', ['recording_activity.py', str(path)]), redirect_stdout(output):
                self.assertEqual(activity.main(), 0)
            result = json.loads(output.getvalue())
            self.assertEqual(result['recording']['frames'], 421)
            self.assertEqual(sum(b['samples'] for b in result['timeline']['bins']), 421)
            self.assertGreaterEqual(decoded, 421)
            self.assertLessEqual(peak, 4, 'CLI retained a recording-sized collection of decoded frames')
            self.assertEqual(path.read_bytes(), original)

    def test_lazy_view_matches_eager_timeline_and_preserves_sequence_access(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            path = Path(temporary) / 'session.mdojoxr'
            original = recording_bytes()
            path.write_bytes(original)
            session = session_reader.read_session(path)
            eager = [session_reader.parse_tracking_frame(raw) for raw in session.frames]
            view = session_reader.DecodedFrameSequence(session)
            self.assertEqual(len(view), len(eager))
            self.assertEqual(view[0], eager[0])
            self.assertEqual(view[-1], eager[-1])
            self.assertEqual(view[1:5:2], eager[1:5:2])
            self.assertEqual(view[-3:], eager[-3:])
            self.assertEqual(view[::-1], eager[::-1])
            for index in (len(eager), -len(eager) - 1):
                with self.assertRaises(IndexError):
                    view[index]
            self.assertEqual(activity.activity_timeline(view), activity.activity_timeline(eager))
            self.assertEqual(list(view), eager)  # Reiteration decodes afresh, without a cache.
            self.assertEqual(path.read_bytes(), original)
            empty = session_reader.DecodedFrameSequence(replace(session, frames=[]))
            self.assertFalse(empty)
            self.assertEqual(empty[:], [])
            self.assertEqual(activity.activity_timeline(empty), activity.activity_timeline([]))

    def test_growth_after_preflight_is_bounded_before_header_decoding(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            raw = Path(temporary) / 'session.mdojoxr'
            original = recording_bytes()
            raw.write_bytes(original)
            # Size admission sees the original file; opening sees growth.
            opened = io.BytesIO(original + b'x')
            output, errors = io.StringIO(), io.StringIO()
            with patch.object(activity, 'MAX_RECORDING_BYTES', len(original)), \
                 patch.object(Path, 'open', return_value=opened), \
                 patch.object(opened, 'read', wraps=opened.read) as actual_read, \
                 patch.object(session_reader, '_parse_session_header',
                              side_effect=AssertionError('oversized bytes reached the parser')), \
                 patch.object(sys, 'argv', ['recording_activity.py', str(raw)]), \
                 redirect_stdout(output), redirect_stderr(errors):
                self.assertEqual(activity.main(), 2)
                actual_read.assert_called_once_with(len(original) + 1)
            self.assertEqual(output.getvalue(), '')
            self.assertIn('byte budget', errors.getvalue())
            self.assertEqual(raw.read_bytes(), original)

    def test_shared_reader_budget_boundaries_and_legacy_results(self):
        parent = ROOT / 'build/contract-recording-activity'
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temporary:
            raw = Path(temporary) / 'session.mdojoxr'
            original = recording_bytes()
            raw.write_bytes(original)
            legacy = session_reader.read_session(raw)
            self.assertEqual(session_reader.read_session(raw, max_bytes=len(original)), legacy)
            self.assertEqual(session_reader.read_session(raw, max_bytes=len(original) + 1), legacy)
            for budget in (0, len(original) - 1):
                with self.subTest(budget=budget), \
                     patch.object(session_reader, '_parse_session_header',
                                  side_effect=AssertionError('budget rejection must precede decoding')):
                    with self.assertRaisesRegex(session_reader.SessionFormatError, 'byte budget'):
                        session_reader.read_session(raw, max_bytes=budget)
            for budget in (-1, True, False, 1.5, '128', sys.maxsize):
                with self.subTest(budget=budget), \
                     patch.object(Path, 'open', side_effect=AssertionError('invalid budget reached IO')):
                    with self.assertRaisesRegex(ValueError, 'byte budget'):
                        session_reader.read_session(raw, max_bytes=budget)
            # The cap admits bytes, not recording integrity or completeness.
            partial = original + b'tail'
            raw.write_bytes(partial)
            admitted = session_reader.read_session(raw, max_bytes=len(partial))
            self.assertTrue(admitted.dropped_tail)
            self.assertEqual(admitted, session_reader.read_session(raw))
            corrupt = bytearray(original)
            corrupt[session_reader.HEADER_SIZE + session_reader.CHUNK_HEADER_SIZE + 35] ^= 1
            raw.write_bytes(corrupt)
            with self.assertRaisesRegex(session_reader.SessionFormatError, 'CRC'):
                session_reader.read_session(raw, max_bytes=len(corrupt))
            self.assertEqual(raw.read_bytes(), corrupt)


if __name__ == '__main__':
    unittest.main()
