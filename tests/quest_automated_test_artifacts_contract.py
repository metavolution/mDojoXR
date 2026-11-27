#!/usr/bin/env python3
"""Offline fixtures for current-run bindings and explicit historical inspection."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import check_quest_automated_test as validator
from quest_scene_identity import ASTRA_URI, path_fingerprint
from quest_operating_evidence import SCHEMA as OPERATING_SCHEMA, snapshot_reference


class AutomationArtifactsContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/quest-automation-validator'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.base = Path(self.temp.name)
        self.sequence = 0

    def tearDown(self):
        self.temp.cleanup()

    def test_series_requires_every_window_and_contiguous_identity(self):
        root = self.prepare()
        profile = validator.load(root / 'gfx-profile.json')
        second = deepcopy(profile)
        second['firstMeasuredSubmission'] += 1080
        second['lastObservedSubmission'] += 1080
        profile['series'] = {'schema': 'mdojoxr.gfx-profile-series.v1', 'status': 'complete',
            'targetWindows': 2, 'completedWindows': 2,
            'workloadProgression': 'continuous-canonical-script-no-reset',
            'windows': [deepcopy(profile), second]}
        validator.validate_series(profile, 2)
        for mutation in ('missing', 'overlap', 'identity', 'primary', 'incomplete'):
            bad = deepcopy(profile)
            if mutation == 'missing': bad['series']['windows'].pop()
            if mutation == 'overlap':
                bad['series']['windows'][1]['firstMeasuredSubmission'] -= 1
                bad['series']['windows'][1]['lastObservedSubmission'] -= 1
            if mutation == 'identity': bad['series']['windows'][1]['identity']['renderer'] += 1
            if mutation == 'primary': bad['series']['windows'][0]['metrics']['averageMs'] = 5
            if mutation == 'incomplete': bad['series']['completedWindows'] = 1
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                validator.validate_series(bad, 2)
        with self.assertRaises(ValueError): validator.validate_series(profile, 1)

    def prepare(self, detail='high', scale='native', room='room01', budget=None, scene_scale='native',
                eye_resolution='recommended', room01s_render='auto', material_assignments=False,
                room01s_content='reference', room01s_geometry='imported',
                current_geometry_fixture=False):
        self.sequence += 1
        root = self.base / str(self.sequence)
        root.mkdir()
        apk = b'fixture APK, not a deployable binary'
        (root / 'candidate.apk').write_bytes(apk)
        (root / 'apk.sha256').write_text(hashlib.sha256(apk).hexdigest() + '  candidate.apk\n')
        (root / 'eye-scale.txt').write_text(scale + '\n')
        (root / 'launch.log').write_text(f'fixture launch: detail={detail} scale={scale}\n')
        validator.record_request(root, detail, scale, room=room, scene_scale=scene_scale,
                                 eye_resolution=eye_resolution, room01s_render=room01s_render,
                                 room01s_content=room01s_content, room01s_geometry=room01s_geometry)
        request = json.loads((root / 'request.json').read_text())
        done = {'schema': 'mdojoxr.questAutomatedTest.v3', 'success': True,
                'runToken': request['runToken'], 'outputDirectory': request['outputDirectory'],
                'steps': 1200, 'input': 'synthetic-mock-saber', 'score': 4,
                'scope': 'device-render-only-no-human-controller-or-display-claim', 'views': 'synthetic-stereo-64mm',
                'sourceStepHz': 72, 'capture': 'published', 'profile': 'complete',
                'room01sRenderRecipe': room01s_render}
        width, height = int(32 * validator.SCALES[scale]), int(24 * validator.SCALES[scale])
        if eye_resolution == 'panel':
            width, height = 2064, 2208
        eye = {'recommendedWidth': 32, 'recommendedHeight': 24, 'width': width, 'height': height}
        profile = {
            'schema': 'mdojoxr.gfx-profile.v1', 'protocol': 'room01-gpu-180-900',
            'scope': 'retired-renderer-command-interval',
            'workloadControl': 'scripted-basic-v1-fixed-72hz-input',
            'status': 'complete', 'reason': 'window-complete', 'facility': 'ready',
            'histogramBucketMs': .25, 'warmupTarget': 180, 'warmupObserved': 180,
            'measurementTarget': 900, 'measurementObserved': 900,
            'available': 900, 'unavailable': 0,
            'firstMeasuredSubmission': 181, 'lastObservedSubmission': 1080,
            'metrics': {'averageMs': 6, 'p50Ms': 6, 'p95Ms': 7, 'p99Ms': 8, 'maxMs': 9},
            'identity': {'deviceGeneration': 1, 'renderer': 1, 'presentation': 1,
                         'qualityTier': 4 if detail == 'high' else 0,
                         'views': 2, 'width': width, 'height': height,
                         'sceneExtent': {'width': max(1, int(width * validator.SCALES[scene_scale])),
                                         'height': max(1, int(height * validator.SCALES[scene_scale]))}},
            'metadata': {'platform': 'quest-openxr-synthetic-render-test',
                'gpu': 'fixture', 'vendorId': 1, 'deviceId': 2, 'driverVersion': 3, 'apiVersion': 4,
                'graphicsProfile': 'mobile', 'graphicsDetail': detail, 'qualityGeneration': 1,
                'stylePublicationSha256': '', 'verifiedStyleTextureBytes': 0,
                'roomState': 'adopted', 'saberState': 'adopted', 'roomPathFingerprint': 7,
                'desktopPresentMode': None, 'cpuTimingEnabled': False,
                'room01sRenderRecipe': room01s_render,
                'automationRunToken': request['runToken'],
                'automationOutputDirectory': request['outputDirectory'],
                'xrPresentation': {'requestedLinearScale': validator.SCALES[scale],
                                   'viewCount': 2, 'eyes': [eye, deepcopy(eye)]}}}
        if eye_resolution == 'panel':
            profile['metadata']['xrPresentation'].update(
                extentMode='fixed', requestedLinearScale=None,
                requestedExtent=dict(validator.PANEL_EXTENT))
        scene = {'room': room, 'recipe': None, 'adoption': {
            'effectiveRoom': room, 'roomAdopted': True,
            'petalsAdopted': False, 'petalsDrawEligible': False,
            'blossomsAdopted': room == 'forest-astra',
            'blossomsDrawEligible': room == 'forest-astra'}}
        if room == 'forest-astra':
            profile['metadata']['roomState'] = 'procedural-requested'
            fields = dict(terrainGridX=56, terrainGridZ=64, textureEdge=32, maxTrees=30,
                          maxBoulders=12, maxFerns=72, maxGrassClusters=270,
                          flowerColonies=8, flowersPerColony=6,
                          canopyShadowLeafStride=2, fernShadowCasterRadius=9)
            fields.update(budget or {})
            scene['recipe'] = dict(seed=20831, generatorRevision=4, budget=fields)
            profile['metadata']['roomPathFingerprint'] = path_fingerprint(ASTRA_URI)
        profile['metadata']['scene'] = scene
        if room == 'room01s':
            # Reuse the focused recipe-value fixture; this layer adds actual
            # request/completion/capture files and seals them with production IO.
            from material_texture_assignments_contract import recipe_snapshot
            source = recipe_snapshot('fixture', 'composite-fxaa' if room01s_render == 'auto'
                                     else room01s_render)['profile']
            if room01s_content == 'lean':
                from room01s_geometry_comparison_contract import geometry_snapshot
                source = geometry_snapshot('fixture', shell=room01s_geometry == 'shell-v1',
                    content_revision=10 if current_geometry_fixture else 8,
                    target_revision=4 if current_geometry_fixture else 2)['profile']
                scene = deepcopy(source['metadata']['scene'])
                profile['metadata'].update(scene=scene,
                    roomPathFingerprint=source['metadata']['roomPathFingerprint'],
                    stylePublicationSha256=source['metadata']['stylePublicationSha256'])
            for key in ('renderCoverageSchema', 'renderedSamples', 'renderRecipeSchema', 'stageLayout'):
                profile[key] = source[key]
            for key in ('renderRecipe', 'imageFormation', 'syntheticView'):
                profile['identity'][key] = deepcopy(source['identity'][key])
            for key in ('presentationPlan', 'room01sVisualRecipe'):
                profile['metadata'][key] = deepcopy(source['metadata'][key])
            plan = profile['metadata']['presentationPlan']
            if detail == 'low':
                plan.update(requestedSamples=1, samples=1, fxaa=False)
                profile['identity']['renderRecipe']['presentation'] = deepcopy(plan)
                profile['identity']['renderRecipe']['bloomEnabled'] = False
                profile['metadata']['room01sVisualRecipe']['recipe']['meleePaletteBloom'] = False
            if material_assignments:
                profile['metadata']['stylePublicationSha256'] = source['metadata']['stylePublicationSha256']
                for key in ('textureSampling', 'materialTextureAssignments'):
                    scene['adoption'][key] = deepcopy(source['metadata']['scene']['adoption'][key])
            done['room01sVisualRecipe'] = deepcopy(profile['metadata']['room01sVisualRecipe'])
            done['captureRenderInputs'] = {
                'schema': validator.CAPTURE_INPUT_SCHEMA, 'eye': 0,
                'renderer': profile['identity']['renderer'], 'views': 2,
                'sceneExtent': deepcopy(profile['identity']['sceneExtent']),
                'outputExtent': {'width': width, 'height': height},
                **{key: deepcopy(profile['identity'][key])
                   for key in ('renderRecipe', 'imageFormation', 'syntheticView')}}
        done['scene'] = deepcopy(scene)
        self.write(root, 'gfx-profile.json', profile)
        (root / 'left-eye.ppm').write_bytes(
            f'P6\n{width} {height}\n255\n'.encode() + bytes((50, 100, 200)) * (width * height))
        done['captureSha256'] = validator.digest(root / 'left-eye.ppm')
        self.write(root, 'completed.json', done)
        return root

    def write(self, root, name, doc):
        (root / name).write_text(json.dumps(doc) + '\n')

    def mutate(self, root, name, keys, value):
        doc = json.loads((root / name).read_text())
        target = doc
        for key in keys[:-1]:
            target = target[key]
        target[keys[-1]] = value
        self.write(root, name, doc)

    def test_native_and_scaled_high_low_admission(self):
        for detail in ('high', 'low'):
            for scale in ('native', '0.75', '0.5'):
                with self.subTest(detail=detail, scale=scale):
                    root = self.prepare(detail, scale)
                    validator.seal(root)
                    result = validator.check(root)
                    self.assertTrue(result['freshRunAdmitted'])
                    self.assertTrue(result['launchCorrelated'])
                    self.assertEqual(result['runToken'], result['request']['runToken'])
                    self.assertEqual(result['scope'], 'device-render-only-no-human-controller-or-display-claim')
                    self.assertEqual(result['request']['graphicsDetail'], detail)
                    self.assertEqual(result['request']['eyeScale'], scale)
                    self.assertEqual(set(result['bindings']['files']), set(validator.MEMBERS))
                    self.assertEqual(result['bindings']['files']['candidate.apk'], result['request']['apkSha256'])

    def test_independent_scene_scale_and_output_capture(self):
        for eye in validator.SCALES:
            for scene in validator.SCALES:
                root = self.prepare(scale=eye, scene_scale=scene)
                validator.seal(root)
                result = validator.check(root)
                self.assertEqual(result['request']['sceneScale'], scene)
                self.assertEqual(result['eyeExtent'], [int(32 * validator.SCALES[eye]),
                                                       int(24 * validator.SCALES[eye])])

    def test_panel_request_binds_exact_native_output_and_scene(self):
        root = self.prepare(eye_resolution='panel')
        validator.seal(root)
        result = validator.check(root)
        self.assertEqual(result['eyeExtent'], [2064, 2208])
        self.assertEqual(result['request']['eyeResolution'], 'panel')
        self.assertIsNone(result['xrScaleIdentity']['requestedLinearScale'])
        # A fixed image must never be admitted as an old recommended request.
        request = validator.load(root / 'request.json')
        del request['eyeResolution']
        with self.assertRaisesRegex(ValueError, 'requested scale'):
            validator.check_artifacts(root, request)

    def thermal_collection(self, root):
        request = validator.load(root / 'request.json')
        for name in ('thermal-start.txt', 'thermal-end.txt'):
            (root / name).write_bytes(b'raw fixture observation\xff\n')
        return {'schema': 'mdojoxr.questAutomationCollection.v1',
                'runToken': request['runToken'], 'deviceKey': 'adb-serial:QUEST-UNIT-A',
                'operatingEvidence': {
                    'schema': OPERATING_SCHEMA, 'runToken': request['runToken'],
                    'deviceKey': 'adb-serial:QUEST-UNIT-A', 'snapshots': {
                        'beforeLaunch': snapshot_reference(root, 'thermal-start.txt'),
                        'afterCompletion': snapshot_reference(root, 'thermal-end.txt')}}}

    def test_thermal_members_are_conditional_exact_and_rechecked(self):
        root = self.prepare()
        collection = self.thermal_collection(root)
        self.write(root, 'collection.json', collection)
        validator.seal(root)
        sealed = validator.check(root)
        self.assertEqual(set(sealed['bindings']['files']),
                         set(validator.MEMBERS) | {'collection.json', 'thermal-start.txt', 'thermal-end.txt'})
        for name in ('thermal-start.txt', 'thermal-end.txt'):
            original = (root / name).read_bytes()
            (root / name).write_bytes(b'changed')
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'thermal snapshot identity'):
                validator.check(root)
            (root / name).write_bytes(original)
        bindings = validator.load(root / 'bindings.json')
        del bindings['files']['thermal-end.txt']
        self.write(root, 'bindings.json', bindings)
        with self.assertRaisesRegex(ValueError, 'incomplete automation file bindings'):
            validator.check(root)

    def test_claimed_thermal_structure_rejects_before_sealing(self):
        mutations = [
            ('operatingEvidence', None),
            ('operatingEvidence.schema', 'future'),
            ('operatingEvidence.runToken', 'b' * 32),
            ('operatingEvidence.deviceKey', 'adb-serial:OTHER-UNIT'),
            ('operatingEvidence.snapshots', {}),
            ('operatingEvidence.snapshots.beforeLaunch.path', '../thermal-start.txt'),
            ('operatingEvidence.snapshots.afterCompletion.path', 'thermal-start.txt'),
            ('operatingEvidence.snapshots.beforeLaunch.sha256', 'bad'),
            ('operatingEvidence.snapshots.beforeLaunch.bytes', True),
            ('operatingEvidence.snapshots.beforeLaunch.bytes', 2.0),
        ]
        for field, value in mutations:
            with self.subTest(field=field, value=value):
                root = self.prepare()
                collection = self.thermal_collection(root)
                target = collection
                parts = field.split('.')
                for key in parts[:-1]:
                    target = target[key]
                target[parts[-1]] = value
                self.write(root, 'collection.json', collection)
                with self.assertRaisesRegex(ValueError, 'operating evidence|thermal snapshot'):
                    validator.seal(root)
                self.assertFalse((root / 'bindings.json').exists())

    def test_thermal_mutation_during_sealing_does_not_publish_bindings(self):
        root = self.prepare()
        self.write(root, 'collection.json', self.thermal_collection(root))
        original = validator.check_artifacts
        def change_after_inspection(*args):
            result = original(*args)
            (root / 'thermal-start.txt').write_bytes(b'late replacement')
            return result
        with patch.object(validator, 'check_artifacts', side_effect=change_after_inspection):
            with self.assertRaisesRegex(ValueError, 'thermal snapshot identity'):
                validator.seal(root)
        self.assertFalse((root / 'bindings.json').exists())

    def test_panel_rejects_scaling_wrong_extent_and_wrong_mode(self):
        root = self.prepare()
        request = validator.load(root / 'request.json')
        for field in ('eyeScale', 'sceneScale'):
            bad = dict(request, eyeResolution='panel')
            bad[field] = '0.75'
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, 'unscaled'):
                validator.validate_request(root, bad)
        xr = {'viewCount': 2, 'extentMode': 'fixed', 'requestedExtent': dict(validator.PANEL_EXTENT),
              'effectiveEyeExtents': [[2064, 2208], [2064, 2208]], 'requestedLinearScale': None}
        for field, value in (('extentMode', 'recommended-scale'),
                             ('requestedExtent', {'width': 2112, 'height': 2208}),
                             ('effectiveEyeExtents', [[2064, 2208], [1680, 1760]])):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, 'panel resolution'):
                validator.validate_requested_allocation(dict(xr, **{field: value}), 'native', 'panel')

    def test_old_request_without_resolution_retains_recommended_semantics(self):
        root = self.prepare()
        request = validator.load(root / 'request.json')
        del request['eyeResolution']
        self.write(root, 'request.json', request)
        validator.seal(root)
        self.assertTrue(validator.check(root)['freshRunAdmitted'])

    def test_new_request_uses_room_default_without_reinterpreting_historical_requests(self):
        for room in ('room01', 'room01s', 'forest-astra'):
            root = self.prepare(room=room)
            original = validator.load(root / 'request.json')
            (root / 'request.json').unlink()
            validator.record_request(root, 'high', 'native', original['runToken'], room)
            request = validator.load(root / 'request.json')
            self.assertEqual(request['eyeResolution'], 'panel' if room == 'room01s' else 'recommended')
        for field in ('eye', 'scene'):
            root = self.prepare(room='room01s')
            original = validator.load(root / 'request.json')
            (root / 'request.json').unlink()
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, 'unscaled'):
                validator.record_request(root, 'high', '0.75' if field == 'eye' else 'native',
                    original['runToken'], 'room01s', '0.75' if field == 'scene' else 'native')
            self.assertFalse((root / 'request.json').exists())

    def test_wrong_or_missing_committed_scene_extent_rejected(self):
        for scene in ({'width': 32, 'height': 24}, None):
            root = self.prepare(scene_scale='0.75')
            self.mutate(root, 'gfx-profile.json', ['identity', 'sceneExtent'], scene)
            with self.assertRaisesRegex(ValueError, 'scene extent disagree'):
                validator.seal(root)

    def test_invalid_scene_request_rejected(self):
        root = self.prepare()
        request = json.loads((root / 'request.json').read_text())
        request['sceneScale'] = '0.25'
        with self.assertRaisesRegex(ValueError, 'invalid scene scale'):
            validator.validate_request(root, request)

    def test_each_sealed_member_rejects_mutation_and_missing_files(self):
        for name in validator.MEMBERS:
            for missing in (False, True):
                with self.subTest(member=name, missing=missing):
                    root = self.prepare()
                    validator.seal(root)
                    target = root / name
                    if missing:
                        target.unlink()
                    else:
                        target.write_bytes(target.read_bytes() + b'changed')
                    with self.assertRaises((ValueError, OSError)):
                        validator.check(root)
                    self.assertFalse((root / 'verified.json').exists())

    def test_astra_room_identity_high_low_scaled_admission(self):
        for detail in ('high', 'low'):
            for scale in validator.SCALES:
                root = self.prepare(detail, scale, room='forest-astra')
                validator.seal(root)
                result = validator.check(root)
                self.assertEqual(result['request']['room'], 'forest-astra')
                self.assertEqual(json.loads((root/'gfx-profile.json').read_text())['metadata']['scene']['recipe']['seed'], 20831)

    def test_room01s_identity_and_fallback_rejection(self):
        for detail in ('high', 'low'):
            root = self.prepare(detail=detail, room='room01s')
            validator.seal(root)
            self.assertEqual(validator.check(root)['request']['room'], 'room01s')
        for key, value in [('effectiveRoom', 'room01'), ('effectiveRoom', 'procedural-shell'),
                           ('roomAdopted', False)]:
            root = self.prepare(room='room01s')
            for file, keys in [('gfx-profile.json', ['metadata', 'scene', 'adoption', key]),
                               ('completed.json', ['scene', 'adoption', key])]:
                self.mutate(root, file, keys, value)
            with self.assertRaisesRegex(ValueError, 'fallback content'):
                validator.seal(root)
        root = self.prepare(room='room01s')
        request = validator.load(root / 'request.json')
        request['room'] = 'room01'
        # Keep the replacement request valid so this case reaches native scene
        # identity, rather than failing at Room01s-only request attribution.
        request.pop('room01sVisualRecipeSchema', None)
        request.pop('captureRenderInputsSchema', None)
        self.write(root, 'request.json', request)
        with self.assertRaisesRegex(ValueError, 'scene identity'):
            validator.seal(root)

    def test_room_recipe_and_native_adoption_mismatches_reject(self):
        cases = [
            ('request.json', ['room'], 'room01'),
            ('request.json', ['room'], '../forest-astra'),
            ('completed.json', ['scene'], None),
            ('completed.json', ['scene', 'recipe', 'seed'], 99),
            ('gfx-profile.json', ['metadata', 'scene'], {'room': 'room01', 'recipe': None}),
            ('gfx-profile.json', ['metadata', 'scene', 'recipe', 'budget', 'maxTrees'], True),
            ('gfx-profile.json', ['metadata', 'scene', 'recipe', 'generatorRevision'], 0),
            ('gfx-profile.json', ['metadata', 'roomPathFingerprint'], 7),
            ('gfx-profile.json', ['metadata', 'roomState'], 'fallback')]
        for name, keys, value in cases:
            with self.subTest(keys=keys):
                root = self.prepare(room='forest-astra')
                self.mutate(root, name, keys, value)
                with self.assertRaises(ValueError):
                    validator.seal(root)
                self.assertFalse((root/'bindings.json').exists())

    def test_matching_reports_cannot_admit_partial_scene(self):
        for field, value in [('effectiveRoom', 'deck-fallback'),
                             ('roomAdopted', False),
                             ('blossomsAdopted', False),
                             ('blossomsDrawEligible', False),
                             ('petalsAdopted', True),
                             ('roomAdopted', 1)]:
            with self.subTest(field=field, value=value):
                root = self.prepare(room='forest-astra')
                self.mutate(root, 'gfx-profile.json',
                            ['metadata', 'scene', 'adoption', field], value)
                self.mutate(root, 'completed.json', ['scene', 'adoption', field], value)
                with self.assertRaises(ValueError):
                    validator.seal(root)
                self.assertFalse((root/'bindings.json').exists())

    def test_old_scene_unaware_request_cannot_be_new_baseline(self):
        root = self.prepare()
        self.mutate(root, 'request.json', ['schema'], 'mdojoxr.questAutomationRequest.v2')
        with self.assertRaisesRegex(ValueError, 'request schema'):
            validator.seal(root)

    def test_apk_or_checksum_cannot_be_rebound_by_sealing(self):
        for name in ('candidate.apk', 'apk.sha256'):
            root = self.prepare()
            (root / name).write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'APK|checksum'):
                validator.seal(root)
            self.assertFalse((root / 'bindings.json').exists())

    def test_missing_or_incomplete_bindings_fail_closed(self):
        root = self.prepare()
        with self.assertRaises(OSError):
            validator.check(root)
        validator.seal(root)
        self.mutate(root, 'bindings.json', ['files'], {})
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            validator.check(root)

    def test_request_and_receipt_mismatches(self):
        cases = [
            ('gfx-profile.json', ['metadata', 'graphicsDetail'], 'low', 'requested recipe'),
            ('request.json', ['eyeScale'], '0.75', 'request file'),
            ('completed.json', ['scope'], 'live-display-accepted', 'scope'),
            ('completed.json', ['scope'], 'device-render-only', 'scope'),
            ('completed.json', ['views'], 'live-stereo', 'provenance'),
            ('completed.json', ['sourceStepHz'], 90, 'provenance'),
            ('completed.json', ['capture'], 'failed', 'provenance'),
            ('completed.json', ['profile'], 'waiting', 'provenance')]
        for name, keys, value, reason in cases:
            with self.subTest(keys=keys):
                root = self.prepare()
                self.mutate(root, name, keys, value)
                with self.assertRaisesRegex(ValueError, reason):
                    validator.seal(root)
                self.assertFalse((root / 'bindings.json').exists())
        root = self.prepare('high', '0.75')
        native = self.prepare()
        (root / 'gfx-profile.json').write_bytes((native / 'gfx-profile.json').read_bytes())
        (root / 'left-eye.ppm').write_bytes((native / 'left-eye.ppm').read_bytes())
        request = json.loads((root / 'request.json').read_text())
        self.mutate(root, 'gfx-profile.json', ['metadata', 'automationRunToken'], request['runToken'])
        self.mutate(root, 'gfx-profile.json', ['metadata', 'automationOutputDirectory'], request['outputDirectory'])
        self.mutate(root, 'completed.json', ['captureSha256'], validator.digest(root / 'left-eye.ppm'))
        with self.assertRaisesRegex(ValueError, 'requested scale'):
            validator.seal(root)

    def test_full_profile_protocol_rejection(self):
        cases = [(['protocol'], 'other'), (['warmupObserved'], 179),
                 (['measurementObserved'], 899), (['lastObservedSubmission'], 1081),
                 (['workloadControl'], 'existing-session-no-scripted-route'),
                 (['metrics', 'p99Ms'], 100), (['metrics', 'averageMs'], float('nan')),
                 (['facility'], 'unsupported'), (['identity'], None)]
        for keys, value in cases:
            with self.subTest(keys=keys):
                root = self.prepare()
                self.mutate(root, 'gfx-profile.json', keys, value)
                with self.assertRaises(ValueError):
                    validator.seal(root)

    def test_stereo_and_pixel_allocation_must_agree(self):
        root = self.prepare()
        doc = json.loads((root / 'gfx-profile.json').read_text())
        doc['identity']['views'] = 1
        doc['metadata']['xrPresentation']['viewCount'] = 1
        doc['metadata']['xrPresentation']['eyes'].pop()
        self.write(root, 'gfx-profile.json', doc)
        with self.assertRaisesRegex(ValueError, 'stereo'):
            validator.seal(root)
        root = self.prepare()
        (root / 'left-eye.ppm').write_bytes(b'P6\n16 16\n255\n' + bytes((50, 100, 200)) * 256)
        self.mutate(root, 'completed.json', ['captureSha256'], validator.digest(root / 'left-eye.ppm'))
        with self.assertRaisesRegex(ValueError, 'left-eye'):
            validator.seal(root)

    def test_old_plausibility_rejections_remain(self):
        for name, keys, value in [
            ('completed.json', ['success'], False), ('completed.json', ['steps'], 1199),
            ('completed.json', ['score'], 0), ('completed.json', ['input'], 'live-xr'),
            ('gfx-profile.json', ['available'], 0), ('gfx-profile.json', ['unavailable'], 1),
            ('gfx-profile.json', ['status'], 'waiting'),
            ('gfx-profile.json', ['metrics', 'averageMs'], .0007)]:
            root = self.prepare()
            self.mutate(root, name, keys, value)
            with self.assertRaises(ValueError):
                validator.seal(root)
        for payload in (bytes(32 * 24 * 3), bytes((50, 100, 200)) * (32 * 24 - 1)):
            root = self.prepare()
            (root / 'left-eye.ppm').write_bytes(b'P6\n32 24\n255\n' + payload)
            self.mutate(root, 'completed.json', ['captureSha256'], validator.digest(root / 'left-eye.ppm'))
            with self.assertRaises(ValueError):
                validator.seal(root)

    def test_mixed_exports_reject_after_sealing(self):
        left, right = self.prepare(), self.prepare('low', '0.5')
        validator.seal(left)
        for name in ('completed.json', 'gfx-profile.json', 'left-eye.ppm'):
            # Make each source member different; same canonical completion bytes
            # legitimately share a digest, so use a distinct score for this case.
            if name == 'completed.json':
                self.mutate(right, name, ['score'], 5)
            (left / name).write_bytes((right / name).read_bytes())
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            validator.check(left)

    def test_late_mutation_rejects_sealing_and_admission(self):
        original = validator.check_artifacts
        for admitting in (False, True):
            root = self.prepare()
            if admitting:
                validator.seal(root)
            def mutate_after_inspection(*args):
                result = original(*args)
                self.mutate(root, 'completed.json', ['score'], 5)
                return result
            with patch.object(validator, 'check_artifacts', side_effect=mutate_after_inspection):
                with self.assertRaisesRegex(ValueError, 'changed during'):
                    (validator.check if admitting else validator.seal)(root)

    def test_duplicate_json_keys_reject_before_publication(self):
        root = self.prepare()
        data = (root / 'completed.json').read_text()
        (root / 'completed.json').write_text(data.replace('"success": true', '"success": false, "success": true'))
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            validator.seal(root)

    def test_archive_is_explicit_read_only_and_unbound(self):
        root = self.prepare()
        (root / 'eye-scale.txt').unlink()
        self.mutate(root, 'completed.json', ['scope'], 'device-render-only')
        legacy = {'status': 'complete', 'available': 900, 'unavailable': 0,
                  'metadata': {'platform': 'quest-openxr-synthetic-render-test', 'roomState': 'adopted'},
                  'metrics': {'averageMs': 12.5, 'p95Ms': 13}}
        self.write(root, 'gfx-profile.json', legacy)
        result = validator.check(root, archive=True)
        self.assertFalse(result['freshRunAdmitted'])
        self.assertEqual(result['bindingStatus'], 'unbound-archive')
        with self.assertRaises(OSError):
            validator.check(root)
        before = {p.name: p.read_bytes() for p in root.iterdir()}
        completed = self.cli(root, '--archive')
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertFalse(json.loads(completed.stdout)['freshRunAdmitted'])
        self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir()})

    def cli(self, root, *options):
        return subprocess.run([sys.executable, str(ROOT / 'tools/check_quest_automated_test.py'),
                               str(root), *options], text=True, capture_output=True, timeout=10)

    def test_cli_runner_sequence_and_exclusive_outputs(self):
        root = self.prepare('low', '0.75')
        token = json.loads((root / 'request.json').read_text())['runToken']
        (root / 'request.json').unlink()
        for args in (('--record-request', '--detail', 'low', '--eye-scale', '0.75', '--run-token', token), ('--seal',), ()):
            run = self.cli(root, *args)
            self.assertEqual(run.returncode, 0, run.stderr)
        verified = (root / 'verified.json').read_bytes()
        self.assertTrue(json.loads(verified)['freshRunAdmitted'])
        before = {p.name: p.read_bytes() for p in root.iterdir()}
        for args in ((), ('--seal',), ('--record-request', '--detail', 'low', '--eye-scale', '0.75')):
            self.assertEqual(self.cli(root, *args).returncode, 2)
        self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir()})

    def test_stale_same_workload_exports_reject_even_with_recomputed_host_bindings(self):
        current, old = self.prepare(), self.prepare()
        self.assertNotEqual(json.loads((current / 'request.json').read_text())['runToken'],
                            json.loads((old / 'request.json').read_text())['runToken'])
        for name in ('completed.json', 'gfx-profile.json', 'left-eye.ppm'):
            (current / name).write_bytes((old / name).read_bytes())
        with self.assertRaisesRegex(ValueError, 'launch token/directory'):
            validator.seal(current)
        self.assertFalse((current / 'bindings.json').exists())
        self.write(current, 'bindings.json', {'schema': 'mdojoxr.questAutomationBindings.v1',
                                             'files': validator.member_digests(current)})
        with self.assertRaisesRegex(ValueError, 'launch token/directory'):
            validator.check(current)

    def test_invalid_or_missing_launch_identity_rejects(self):
        for token in ('', 'a' * 31, 'a' * 33, 'A' * 32, '../' + 'a' * 29, 'g' * 32, None):
            root = self.prepare()
            self.mutate(root, 'request.json', ['runToken'], token)
            with self.assertRaisesRegex(ValueError, 'launch token'):
                validator.seal(root)
        for name, keys, value in (
                ('completed.json', ['runToken'], None),
                ('completed.json', ['outputDirectory'], 'automation/other'),
                ('gfx-profile.json', ['metadata', 'automationRunToken'], 'b' * 32),
                ('gfx-profile.json', ['metadata', 'automationOutputDirectory'], 'automation/other'),
                ('request.json', ['outputDirectory'], '../other')):
            root = self.prepare()
            self.mutate(root, name, keys, value)
            with self.assertRaisesRegex(ValueError, 'launch|identity|directory'):
                validator.seal(root)

    def test_resealing_cannot_replace_native_capture(self):
        root = self.prepare()
        (root / 'left-eye.ppm').write_bytes(b'P6\n32 24\n255\n' + bytes((100, 50, 220)) * (32 * 24))
        with self.assertRaisesRegex(ValueError, 'native capture digest'):
            validator.seal(root)
        self.assertFalse((root / 'bindings.json').exists())

    def test_legacy_request_is_only_historical_inspection(self):
        root = self.prepare()
        self.mutate(root, 'request.json', ['schema'], 'mdojoxr.questAutomationRequest.v1')
        self.mutate(root, 'completed.json', ['schema'], 'mdojoxr.questAutomatedTest.v1')
        for name, keys in (('completed.json', ('runToken', 'outputDirectory', 'captureSha256')),
                           ('request.json', ('runToken', 'outputDirectory'))):
            doc = json.loads((root / name).read_text())
            for key in keys:
                del doc[key]
            self.write(root, name, doc)
        with self.assertRaisesRegex(ValueError, 'request schema'):
            validator.seal(root)
        archive = validator.check(root, archive=True)
        self.assertFalse(archive['freshRunAdmitted'])
        self.assertFalse(archive['launchCorrelated'])

    def test_cli_rejection_preserves_inputs_and_existing_result(self):
        root = self.prepare()
        validator.seal(root)
        self.mutate(root, 'completed.json', ['score'], 5)
        self.assertEqual(self.cli(root).returncode, 2)
        self.assertFalse((root / 'verified.json').exists())
        (root / 'verified.json').write_bytes(b'previous result')
        before = {p.name: p.read_bytes() for p in root.iterdir()}
        self.assertEqual(self.cli(root).returncode, 2)
        self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir()})


if __name__ == '__main__':
    unittest.main()
