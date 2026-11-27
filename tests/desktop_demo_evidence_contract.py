#!/usr/bin/env python3
"""Real-file assessment contracts, without native execution or gameplay claims."""
from copy import deepcopy
import json
from pathlib import Path
import shutil
import struct
import sys
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import desktop_demo_evidence as demo
import report_session as review
import gfx_profile_evidence_contract as profile_fixtures
import material_texture_assignments_contract as scene_fixtures
from compare_reach_practice_contract import recording
from check_report_objective_outcome import valid_context
from check_visual_provenance import write_healthy_ppm, write_uniform_ppm
from check_attack_exposure_review import receipt as exposure_fixture
from attack_exposure_review import COUNTS, FOLLOWUP_OUTCOMES, RESOLUTIONS
from mdojo_session import (HEADER_SIZE, CHUNK_HEADER_SIZE, CHUNK_FOOTER_SIZE,
                           CHUNK_HDR_FMT, CHUNK_FTR_FMT, FRAME_FMT_V1, SOURCE_DESKTOP)

SESSION_ID, FRAME_COUNT, CAPTURE_STEP = 73, 421, 60


def recording_bytes(*, seconds=30., grip=1., tracked=True, source=SOURCE_DESKTOP):
    # Reuse the existing v2 fixture writer and published wire constants. Change
    # only the first frame's input/validity fields, then reseal its actual CRC.
    raw = bytearray(recording(source=source, step=seconds / (FRAME_COUNT - 1), session_id=SESSION_ID))
    offset = HEADER_SIZE + CHUNK_HEADER_SIZE
    values = list(struct.unpack_from(FRAME_FMT_V1, raw, offset))
    values[24], values[34] = int(tracked), grip
    struct.pack_into(FRAME_FMT_V1, raw, offset, *values)
    crc = zlib.crc32(raw[offset:-CHUNK_FOOTER_SIZE])
    header = list(struct.unpack_from(CHUNK_HDR_FMT, raw, HEADER_SIZE))
    header[4] = crc
    struct.pack_into(CHUNK_HDR_FMT, raw, HEADER_SIZE, *header)
    struct.pack_into(CHUNK_FTR_FMT, raw, len(raw) - CHUNK_FOOTER_SIZE, b'CHND', crc)
    return bytes(raw)


def combat_fixture():
    policy = dict(exercise='deflection', coverageDegrees=0, centerAzimuthDegrees=0., encounterSeed=1)
    block = {**policy, 'firstStep': 1, 'lastStep': FRAME_COUNT, 'firstFrame': 0,
             'lastFrame': FRAME_COUNT - 1, 'firstSourceSeconds': 0., 'lastSourceSeconds': 30.,
             'activeRulesSeconds': 30., 'targetHits': 1, 'deflections': 1, 'offHandBlocks': 1,
             'returnedDroneHits': 0, 'playerHits': 0, 'modeledCutKills': 0,
             'contactPolicy': 'legacy-sphere-v1', 'modeledCutRule': 'disabled'}
    exposure = exposure_fixture()
    exposure.update(policy='block-exposure-v5', lastAttackId=2, lastContinuity=1, blockCount=1)
    exposure['buckets'][4].update(admitted=2, launched=2, resolved=2)
    ranged = {'kind': 'ranged', **dict.fromkeys(COUNTS, 0)}
    ranged.update(admitted=2, launched=2, resolved=2)
    resolutions = [int(name in ('blade', 'guard')) for name in RESOLUTIONS]
    exposure['blocks'] = [{
        'blockIndex': 1, 'firstAttackId': 1, 'lastAttackId': 2,
        'firstContinuity': 1, 'lastContinuity': 1, 'segmentCount': 1,
        'kinds': [ranged, {'kind': 'melee', **dict.fromkeys(COUNTS, 0)}],
        'warningBearings': [0, 0, 0, 0, 2, 0, 0, 0, 0],
        'commitBearings': [0, 0, 0, 0, 2, 0, 0, 0, 0],
        'resolutions': resolutions, 'resolutionsByKind': [resolutions.copy(), [0] * len(RESOLUTIONS)],
        'cutFollowups': {'started': 0, 'pending': 0, 'outcomes': [0] * len(FOLLOWUP_OUTCOMES)}}]
    return {'schema': review.COMBAT_SCHEMA, 'mode': 'basic', 'recordingSessionId': SESSION_ID,
            'frames': FRAME_COUNT, 'deflections': 1, 'offHandBlocks': 1, 'hitsTaken': 0,
            'dronesDestroyed': 0, 'modeledCutKills': 0, 'basicDrill': {'targetActions': 1},
            'basicTraining': {'available': True, 'policy': 'basic-exercise-v2',
                'researchPolicy': 'disabled', 'blockCapacity': 8, 'blockCount': 1,
                'rejectedRequests': 0, 'pending': False, 'lastRequest': 'none',
                'pendingPolicy': policy, 'blocks': [block]}, 'attackExposure': exposure}


class DesktopDemoEvidenceContract(unittest.TestCase):
    def setUp(self):
        self.profile_fixture = profile_fixtures.EvidenceContract()
        self.profile_fixture.setUp()
        self.addCleanup(self.profile_fixture.tearDown)
        self.base = self.profile_fixture.base
        self.case = 0

    def write_json(self, path, value):
        path.write_text(json.dumps(value, allow_nan=False), encoding='utf-8')

    def edit_json(self, path, change):
        value = json.loads(path.read_text())
        change(value)
        self.write_json(path, value)

    def fixture(self, *, room='room01', **recording_options):
        self.case += 1
        root = self.base / f'run-{self.case}'
        (root / 'session').mkdir(parents=True)
        raw = root / 'session/session.mdojoxr'
        raw.write_bytes(recording_bytes(**recording_options))
        profile = deepcopy(self.profile_fixture.profile)
        profile['workloadControl'] = demo.WORKLOAD
        profile['metadata'].update(platform='desktop-wsi', graphicsProfile='desktop')
        scene = scene_fixtures.scene_fixture()
        scene['room'] = scene['adoption']['effectiveRoom'] = room
        profile['metadata']['scene'] = scene
        self.write_json(root / 'profile.json', profile)
        context = valid_context(mode='basic', objective='none', goal=0, termination='source-time-limit')
        context.update(schema=review.SESSION_CONTEXT_SCHEMA, recordingSessionId=SESSION_ID,
            gameplayDerivationRevision=26, gameplayDerivationRevisionName='mdojoxr.gameplayDerivation.v26',
            basicTrainingPolicy='basic-exercise-v2', basicResearchPolicy='disabled',
            combatAttackExposure='block-exposure-v5', recordingPolicy='required',
            sourceTimeLimitSeconds=30, sourceElapsedSeconds=30., rulesElapsedSeconds=30.,
            recordedTrackingFrames=FRAME_COUNT, completedSessionSteps=FRAME_COUNT,
            sceneSaberAsset='adopted', sceneSaberSurfaceDetail='material-factors',
            sceneSaberAssetFailureCode='none', campaignStartLevel='none',
            tuningReachEmphasis=0., tuningSymmetryEmphasis=0., tuningSmoothnessEmphasis=0.,
            screenshotEvidenceStatus='published', screenshotEvidenceDetail='scheduled',
            firstOperationalFailure=dict(stage='none', resultKind='none', result=0, nativeStage=0,
                message='', detail='', textTruncated=False, textEncoding='latin1-bytes'))
        self.write_json(review.session_context_sidecar_path(raw), context)
        self.write_json(review.combat_sidecar_path(raw), combat_fixture())
        self.write_json(review.movement_sidecar_path(raw), {
            'schema': review.MOVEMENT_SCHEMA, 'recordingSessionId': SESSION_ID,
            'frames': FRAME_COUNT, 'durationSeconds': 30.,
            'derivation': {'revision': 4, 'revisionName': 'mdojoxr.movementDerivation.v4'}})
        self.write_json(review.achievements_sidecar_path(raw), {
            'schema': review.ACHIEVEMENTS_SCHEMA, 'recordingSessionId': SESSION_ID,
            'count': 0, 'unlocked': []})
        self.write_json(review.outcome_manifest_sidecar_path(raw), {
            'schema': review.SESSION_OUTCOME_SCHEMA, 'recordingSessionId': SESSION_ID,
            'frames': FRAME_COUNT, 'artifacts': deepcopy(review.SESSION_OUTCOME_ARTIFACTS)})
        write_healthy_ppm(root / 'capture.ppm')
        self.bind_capture(root, raw)
        return root, raw

    def bind_capture(self, root, raw):
        image = root / 'capture.ppm'
        signal, maximum = review.ppm_p6_signal(image)
        self.write_json(review.presentation_evidence_sidecar_path(raw), {
            'schema': review.PRESENTATION_EVIDENCE_SCHEMA, 'recordingSessionId': SESSION_ID,
            'frames': FRAME_COUNT, 'requestedFrame': CAPTURE_STEP, 'imagePath': str(image),
            'imageFormat': 'ppm-p6', 'imageWidth': 64, 'imageHeight': 64,
            'imageBytes': image.stat().st_size, 'imageFnv1a64': review.fnv1a64_file(image),
            'nonBlackPixelCount': signal, 'maxChannelValue': maximum})

    def assess(self, root, **overrides):
        return demo.recorded_demo_receipt(root, **{
            'source_seconds': 30, 'screenshot_frame': CAPTURE_STEP, 'exit_code': 0,
            'expected_room': 'room01', **overrides})

    def test_complete_current_schema_fixture_passes_without_writing_inputs(self):
        for room in ('room01', 'room01s'):
            root, _ = self.fixture(room=room)
            before = {str(p.relative_to(root)): p.read_bytes() for p in root.rglob('*') if p.is_file()}
            result = self.assess(root, expected_room=room)
            self.assertTrue(result['passed'], (result['failedChecks'], result['errors']))
            self.assertEqual(len(result['checks']), 25)
            self.assertEqual(result['facts']['events'], {'targetCuts': 1, 'deflections': 1, 'offHandBlocks': 1})
            self.assertEqual(result['facts']['recording']['frames'], FRAME_COUNT)
            self.assertEqual(result['facts']['context']['gameplayDerivationRevision'], 26)
            timeline = result['facts']['recording']['activityTimeline']
            self.assertEqual(timeline['schema'], 'mdojoxr.recordingActivity.v1')
            self.assertTrue(timeline['available'])
            self.assertEqual(sum(bucket['samples'] for bucket in timeline['bins']), FRAME_COUNT)
            self.assertEqual(sum(bucket['rightGripSamples'] for bucket in timeline['bins']), 1)
            self.assertLessEqual(len(timeline['bins']), 64)
            bookmarks = timeline['reviewBookmarks']
            self.assertEqual(bookmarks['schema'], 'mdojoxr.recordingReviewBookmarks.v1')
            self.assertLessEqual(len(bookmarks['motionWindows']), 3)
            self.assertLessEqual(len(bookmarks['sampleGaps']), 3)
            pair = timeline['pairedHandActivity']
            self.assertEqual(pair['schema'], 'mdojoxr.pairedHandActivity.v1')
            self.assertGreater(pair['summary']['steps'], 0)
            self.assertEqual(pair['summary']['steps'],
                             sum(bucket['pairedHands']['steps'] for bucket in timeline['bins']))
            coverage = timeline['pairedObservationCoverage']
            self.assertEqual(coverage['schema'], 'mdojoxr.pairedObservationCoverage.v1')
            self.assertAlmostEqual(coverage['summary']['spanSeconds'], timeline['sourceSeconds'])
            self.assertAlmostEqual(coverage['summary']['comparableSeconds'],
                                   pair['summary']['observedSeconds'])
            self.assertGreaterEqual(coverage['summary']['comparableFraction'], 0.)
            self.assertLessEqual(coverage['summary']['comparableFraction'], 1.)
            self.assertEqual(before, {str(p.relative_to(root)): p.read_bytes() for p in root.rglob('*') if p.is_file()})

    def test_each_missing_event_fails_independently_of_images_and_exit(self):
        for event, block_key, summary_key, resolution in (
                ('targetCuts', 'targetHits', None, None),
                ('deflections', 'deflections', 'deflections', 'blade'),
                ('offHandBlocks', 'offHandBlocks', 'offHandBlocks', 'guard')):
            root, raw = self.fixture()
            def zero_event(combat):
                combat['basicTraining']['blocks'][0][block_key] = 0
                if summary_key: combat[summary_key] = 0
                else: combat['basicDrill']['targetActions'] = 0
                if resolution:
                    block = combat['attackExposure']['blocks'][0]
                    for row in (block['resolutions'], block['resolutionsByKind'][0]):
                        row[RESOLUTIONS.index(resolution)] = 0
                        row[0] += 1
            self.edit_json(review.combat_sidecar_path(raw), zero_event)
            with self.subTest(event=event):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertEqual(result['failedChecks'], [event])
                self.assertEqual(result['errors'], {})
                self.assertTrue(result['facts']['recording']['activityTimeline']['available'])
                self.assertTrue(result['checks']['captureHealth'])
                self.assertTrue(result['checks']['nativeCleanExit'])

    def test_raw_corruption_or_dropped_tail_cannot_be_repaired_by_sidecars(self):
        for mutation in ('crc', 'footer', 'tail'):
            root, raw = self.fixture()
            data = bytearray(raw.read_bytes())
            if mutation == 'crc': data[HEADER_SIZE + CHUNK_HEADER_SIZE + 35] ^= 1
            if mutation == 'footer': del data[-1:]
            if mutation == 'tail': data += b'partial'
            raw.write_bytes(data)
            with self.subTest(mutation=mutation):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertFalse(result['checks']['recordingIntegrity'])
                self.assertNotIn('activityTimeline', result['facts'].get('recording', {}))
                self.assertFalse(result['checks']['artifactSetCommitted'])
                self.assertFalse(result['checks']['targetCuts'])
                self.assertTrue(result['checks']['captureSmoke'])
                self.assertTrue(result['checks']['captureHealth'])

    def test_raw_source_tracking_duration_and_assistance_are_independent(self):
        for options, failed in (({'source': 1}, 'desktopSource'), ({'tracked': False}, 'trackedPoses'),
                                ({'seconds': 20.}, 'sourceDuration'), ({'grip': 0.}, 'assistanceInputObserved')):
            root, _ = self.fixture(**options)
            with self.subTest(options=options):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertTrue(result['checks']['recordingIntegrity'])
                self.assertFalse(result['checks'][failed])
                self.assertTrue(result['checks']['captureHealth'])

    def test_zero_or_multiple_recordings_preserve_independent_capture_facts(self):
        for count in (0, 2):
            root, raw = self.fixture()
            if count == 0: raw.unlink()
            else: shutil.copyfile(raw, raw.with_name('other.mdojoxr'))
            with self.subTest(count=count):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertEqual(result['facts']['recordingCandidates'], count)
                self.assertFalse(result['checks']['oneRecording'])
                self.assertTrue(result['checks']['captureHealth'])

    def test_context_and_combat_identity_or_count_mismatches_reject(self):
        for member, key, value in (
                ('context', 'recordingSessionId', SESSION_ID + 1),
                ('context', 'recordedTrackingFrames', FRAME_COUNT - 1),
                ('combat', 'recordingSessionId', SESSION_ID + 1),
                ('combat', 'frames', FRAME_COUNT - 1)):
            root, raw = self.fixture()
            path = (review.session_context_sidecar_path if member == 'context' else review.combat_sidecar_path)(raw)
            self.edit_json(path, lambda doc: doc.update({key: value}))
            with self.subTest(member=member, key=key):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertFalse(result['checks'][member + 'Bound'])
                self.assertTrue(result['checks']['recordingIntegrity'])

    def test_context_duration_policy_step_and_termination_gates(self):
        for change, gate in (
                ({'completedSessionSteps': FRAME_COUNT - 1}, 'completedStepCount'),
                ({'sourceElapsedSeconds': 31., 'rulesElapsedSeconds': 31.}, 'sourceElapsedMatchesRecording'),
                ({'recordingPolicy': 'best-effort'}, 'recordingRequiredAndCompleted'),
                ({'terminationReason': 'frame-limit'}, 'cleanSourceTimeTermination'),
                ({'sceneSaberAsset': 'procedural-fallback', 'sceneSaberSurfaceDetail': 'not-available',
                  'sceneSaberAssetFailureCode': 'runtime-fallback'}, 'roomAndSaberAdopted')):
            root, raw = self.fixture()
            self.edit_json(review.session_context_sidecar_path(raw), lambda doc: doc.update(change))
            with self.subTest(change=change):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertTrue(result['checks']['contextBound'], result['errors'])
                self.assertFalse(result['checks'][gate])

    def test_profile_workload_and_requested_room_cannot_substitute_for_each_other(self):
        for mutation, gate in (('workload', 'workloadVersion'), ('historical-v2', 'workloadVersion'),
                               ('room', 'requestedRoomAdopted')):
            root, _ = self.fixture()
            if mutation == 'workload':
                self.edit_json(root / 'profile.json', lambda doc: doc.update(workloadControl='existing-session-no-scripted-route'))
            if mutation == 'historical-v2':
                self.edit_json(root / 'profile.json', lambda doc: doc.update(workloadControl='scripted-desktop-basic-demo-v2-source-time'))
            result = self.assess(root, expected_room='room01s' if mutation == 'room' else 'room01')
            with self.subTest(mutation=mutation):
                self.assertFalse(result['passed'])
                self.assertFalse(result['checks'][gate])
                self.assertTrue(result['checks']['recordingIntegrity'])

    def test_missing_invalid_or_mismatched_artifact_members_cannot_commit(self):
        for member in ('context', 'combat', 'movement', 'achievements', 'manifest'):
            path_for = {'context': review.session_context_sidecar_path, 'combat': review.combat_sidecar_path,
                        'movement': review.movement_sidecar_path, 'achievements': review.achievements_sidecar_path,
                        'manifest': review.outcome_manifest_sidecar_path}[member]
            for mutation in ('missing', 'identity', 'schema'):
                root, raw = self.fixture()
                path = path_for(raw)
                if mutation == 'missing': path.unlink()
                else: self.edit_json(path, lambda doc: doc.update(
                    {('recordingSessionId' if mutation == 'identity' else 'schema'):
                     (SESSION_ID + 1 if mutation == 'identity' else 'unsupported.v999')}))
                with self.subTest(member=member, mutation=mutation):
                    result = self.assess(root)
                    self.assertFalse(result['passed'])
                    self.assertFalse(result['checks']['artifactSetCommitted'])
                    self.assertTrue(result['checks']['captureHealth'])

    def test_capture_binding_and_image_quality_are_independent(self):
        for change in ({'recordingSessionId': SESSION_ID + 1}, {'frames': FRAME_COUNT - 1},
                       {'requestedFrame': CAPTURE_STEP + 1}, {'imageFnv1a64': '0' * 16}):
            root, raw = self.fixture()
            self.edit_json(review.presentation_evidence_sidecar_path(raw), lambda doc: doc.update(change))
            with self.subTest(change=change):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertFalse(result['checks']['captureBound'])
                self.assertTrue(result['checks']['captureHealth'])
                self.assertTrue(result['checks']['targetCuts'])
        root, raw = self.fixture()
        foreign = self.base / 'foreign.ppm'
        shutil.copyfile(root / 'capture.ppm', foreign)
        self.edit_json(review.presentation_evidence_sidecar_path(raw),
                       lambda doc: doc.update(imagePath=str(foreign)))
        result = self.assess(root)
        self.assertFalse(result['checks']['captureBound'])
        self.assertTrue(result['checks']['captureHealth'])
        self.assertIn('this run', result['errors']['captureBinding'])
        root, raw = self.fixture()
        write_uniform_ppm(root / 'capture.ppm', b'\0\0\0')
        self.bind_capture(root, raw)
        result = self.assess(root)
        self.assertFalse(result['passed'])
        self.assertTrue(result['checks']['captureBound'])
        self.assertFalse(result['checks']['captureSmoke'])
        self.assertFalse(result['checks']['captureHealth'])

    def test_malformed_json_retains_other_independent_facts(self):
        for contents in ('[]', '{"schema":', '{"schema":"first","schema":"second"}',
                         '{"value":NaN}'):
            root, raw = self.fixture()
            review.session_context_sidecar_path(raw).write_text(contents)
            with self.subTest(contents=contents):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertIn('context', result['errors'])
                self.assertFalse(result['checks']['contextBound'])
                self.assertTrue(result['checks']['recordingIntegrity'])
                self.assertTrue(result['checks']['captureHealth'])

    def test_read_budgets_reject_before_expensive_consumer_work(self):
        for limit, consumer, gate in (('MAX_RECORDING_BYTES', 'read_session', 'recordingIntegrity'),
                                      ('MAX_CAPTURE_BYTES', 'read_ppm', 'captureHealth')):
            root, _ = self.fixture()
            with self.subTest(limit=limit), patch.object(demo, limit, 8), \
                 patch.object(demo, consumer, side_effect=AssertionError('oversized input reached reader')):
                result = self.assess(root)
            self.assertFalse(result['passed'])
            self.assertFalse(result['checks'][gate])
            self.assertTrue(any('oversized' in message for message in result['errors'].values()))
        root, raw = self.fixture()
        review.session_context_sidecar_path(raw).write_bytes(b' ' * (1024 * 1024 + 1))
        result = self.assess(root)
        self.assertFalse(result['passed'])
        self.assertIn('oversized', result['errors']['context'])
        self.assertTrue(result['checks']['captureHealth'])

    def test_evidence_paths_cannot_escape_the_owned_run(self):
        for member in ('recording', 'capture', 'session-directory'):
            root, raw = self.fixture()
            outside = self.base / f'outside-{self.case}'
            if member == 'session-directory':
                (root / 'session').rename(outside)
                (root / 'session').symlink_to(outside, target_is_directory=True)
            else:
                path = raw if member == 'recording' else root / 'capture.ppm'
                path.rename(outside)
                path.symlink_to(outside)
            with self.subTest(member=member):
                result = self.assess(root)
                self.assertFalse(result['passed'])
                self.assertTrue(any('escapes' in message for message in result['errors'].values()))

    def test_recording_growth_after_snapshot_cannot_reach_decoding(self):
        root, raw = self.fixture()
        original = raw.read_bytes()
        read = demo.read_session

        def grow_after_snapshot(path, **kwargs):
            self.assertEqual(kwargs, {'max_bytes': len(original), 'include_input_digest': True})
            path.write_bytes(original + b'x')
            return read(path, **kwargs)

        # The producer's path/size/hash snapshot succeeds before the mutation.
        # Admission must still stop at the shared reader before header parsing.
        with patch.object(demo, 'MAX_RECORDING_BYTES', len(original)), \
             patch.object(demo, 'read_session', side_effect=grow_after_snapshot), \
             patch('mdojo_session._parse_session_header',
                   side_effect=AssertionError('oversized recording reached decoding')):
            result = self.assess(root)
        self.assertFalse(result['passed'])
        self.assertFalse(result['checks']['recordingIntegrity'])
        self.assertIn('byte budget', result['errors']['recording'])
        self.assertNotIn('activityTimeline', result['facts'].get('recording', {}))
        self.assertTrue(result['checks']['captureHealth'])

    def test_mid_assessment_capture_mutation_cannot_publish_a_pass(self):
        root, _ = self.fixture()
        read = demo.read_ppm
        def mutate_after_read(path):
            image = read(path)
            data = bytearray(path.read_bytes())
            data[-1] ^= 1
            path.write_bytes(data)
            return image
        with patch.object(demo, 'read_ppm', side_effect=mutate_after_read):
            result = self.assess(root)
        self.assertFalse(result['passed'])
        self.assertFalse(result['checks']['inputsUnchanged'])
        self.assertIn('inputStability', result['errors'])
        self.assertTrue(result['checks']['captureSmoke'])
        self.assertTrue(result['checks']['captureHealth'])

    def test_native_failure_and_partial_files_retain_assessment(self):
        for exit_code in (None, 1, 124, True):
            root, _ = self.fixture()
            with self.subTest(exit_code=exit_code):
                result = self.assess(root, exit_code=exit_code)
                self.assertFalse(result['passed'])
                self.assertFalse(result['checks']['nativeCleanExit'])
                self.assertTrue(result['checks']['targetCuts'])
                self.assertTrue(result['checks']['captureHealth'])
        empty = self.base / 'empty-run'
        empty.mkdir()
        result = self.assess(empty, exit_code=124)
        self.assertEqual(result['status'], 'assessed')
        self.assertFalse(result['passed'])
        self.assertIn('profile', result['errors'])
        self.assertIn('captureHealth', result['errors'])


if __name__ == '__main__':
    unittest.main()
