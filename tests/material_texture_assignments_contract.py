#!/usr/bin/env python3
"""Bounded adoption/serialization/policy contracts; no native/device claims."""
from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from gfx_material_texture_assignments import SCHEMA, validate_scene_material_textures
from gfx_texture_sampling import SCHEMA as SAMPLING_SCHEMA
from quest_scene_identity import (scene_identity_digest, validate_native_scene,
                                  validate_scene_identity)
from room01s_recipe_comparison import (ASSIGNMENT_POLICY, FILTERING_POLICY, POLICY,
    CURRENT_POLICY, DIRECT_DITHER_CODE, project_pair_for_policy)
from room01s_visual_recipe import BOOL_FIELDS, NUMBER_FIELDS
from check_gfx_profile_evidence import compare_room01s_recipes
from gfx_capture_render_inputs import SCHEMA as CAPTURE_SCHEMA


def texture(linear=False):
    return {'format': 37, 'mipLevels': 1, 'sampler': {
        'flags': 0, 'magFilter': 0, 'minFilter': int(linear), 'mipmapMode': 0,
        'addressU': 0, 'addressV': 0, 'addressW': 0, 'mipLodBias': 0.,
        'anisotropyEnabled': False, 'maxAnisotropy': 1., 'compareEnabled': False,
        'compareOp': 0, 'minLod': 0., 'maxLod': 0., 'borderColor': 2,
        'unnormalizedCoordinates': False}}


def scene_fixture():
    row = [-1] * 18
    row[0], row[3] = 0, 1
    alias = row.copy()
    alias[0] = 2
    room = {'state': 'known', 'textureSlots': 3, 'materialSlots': 2,
            'textures': [texture(), texture(True), texture()], 'materials': [row, alias]}
    empty = {'state': 'known', 'textureSlots': 0, 'materialSlots': 0,
             'textures': [], 'materials': []}
    return {'room': 'room01s', 'recipe': None, 'adoption': {
        'effectiveRoom': 'room01s', 'roomAdopted': True,
        'petalsAdopted': False, 'petalsDrawEligible': False,
        'blossomsAdopted': False, 'blossomsDrawEligible': False,
        'textureSampling': {'schema': SAMPLING_SCHEMA,
            'room': {'state': 'mixed', 'textureSlots': 3,
                     'entries': [{**texture(), 'count': 2}, {**texture(True), 'count': 1}]},
            'deck': {'state': 'empty', 'textureSlots': 0, 'entries': []}},
        'materialTextureAssignments': {'schema': SCHEMA, 'room': room, 'deck': empty}}}


def recipe_snapshot(run_id, recipe):
    """Admitted-value policy fixture; file/hash admission is tested separately."""
    direct = recipe != 'composite-fxaa'
    samples = {'composite-fxaa': 1, 'direct2': 2, 'direct4': 4}[recipe]
    plan = dict(requestedPath='direct' if direct else 'composite',
        effectivePath='direct' if direct else 'composite', requestedSamples=samples,
        samples=samples, downgraded=False, blocker='none', sampleCountReduced=False,
        fxaa=not direct, taa=False)
    visual = {**dict.fromkeys(BOOL_FIELDS, False), **dict.fromkeys(NUMBER_FIELDS, 0)}
    visual.update(authoringRevision=1, targetGlowRevision=int(direct),
        saberGlowRevision=int(direct), meleePaletteBloom=not direct,
        fusedHexGlow=True, ledBars=True, saberTrailEligible=True,
        bladeRadialSegments=8, sphereMeridians=8, sphereParallels=6)
    fov = [-.7, .7, .7, -.7]
    matrix = [0.] * 16
    matrix[0], matrix[5], matrix[11] = 1., -1., -1.
    view = {'schema': 'retired-synthetic-view-v1', 'projection': 'vulkan-offcentre-y-flip-v1',
        'generator': {'revision': 1, 'fovRadians': fov, 'eyeOffsetsM': [-.032, .032],
            'headHeightM': 1.6, 'yawBoundariesSeconds': [1., 2., 3., 4.],
            'yawRadians': [0.] * 5},
        'eyes': [dict(fovRadians=fov.copy(), nearM=.1, farM=100., matrixColumnMajor=matrix.copy())
                 for _ in range(2)]}
    panel = {'width': 2064, 'height': 2208}
    metadata = dict(platform='quest-openxr-synthetic-render-test', gpu='fixture',
        vendorId=1, deviceId=2, driverVersion=3, apiVersion=4, graphicsProfile='mobile',
        graphicsDetail='high', roomState='adopted', saberState='adopted', roomPathFingerprint=7,
        desktopPresentMode=None, cpuTimingEnabled=False, qualityGeneration=1,
        stylePublicationSha256='a' * 64, verifiedStyleTextureBytes=100,
        scene=scene_fixture(), room01sRenderRecipe=recipe, presentationPlan=deepcopy(plan),
        room01sVisualRecipe={'schema': 'room01s-visual-recipe-v1',
                            'deviceGeneration': 1, 'renderer': 1, 'recipe': visual},
        xrPresentation={'extentMode': 'fixed', 'requestedLinearScale': None,
            'requestedExtent': panel.copy(), 'viewCount': 2,
            'eyes': [dict(recommendedWidth=2064, recommendedHeight=2208, **panel) for _ in range(2)]})
    profile = dict(status='complete', warmupObserved=180, measurementObserved=900,
        available=900, unavailable=0, histogramBucketMs=.25,
        metrics=dict(averageMs=6., p50Ms=6., p95Ms=7., p99Ms=8., maxMs=9.),
        workloadControl='scripted-basic-v1-fixed-72hz-input',
        renderCoverageSchema='complete-view-family-v1', renderedSamples=1080,
        renderRecipeSchema='accepted-render-recipe-v1',
        stageLayout='direct-scene-hud-resolve-v1' if direct else 'composite-view-post-v1',
        identity=dict(deviceGeneration=1, renderer=1, presentation=1, qualityTier=4,
            views=2, **panel, sceneExtent=panel.copy(), syntheticView=view,
            renderRecipe=dict(presentation=plan, sceneColorFormat=37 if direct else 97,
                sceneDepthFormat=126, outputColorFormat=37, bloomEnabled=not direct,
                autoExposureEnabled=False),
            imageFormation=dict(schema='retired-image-formation-v1', exposureScale=1.,
                tonemapCurve=0, outputDomain='direct-fragment' if direct else 'quest-lean-composite',
                ditherCodeAmplitude=DIRECT_DITHER_CODE if direct else 0., autoExposureEnabled=False)),
        metadata=metadata)
    return dict(runId=run_id, baselineAdmitted=True, profile=profile,
        contentIdentities={'room': 'b' * 64}, run={
            'binary': {'sha256': 'a' * 64}, 'receipt': {'sha256': 'c' * 64},
            'automationEvidence': {}, 'workload': dict(scene='room01s',
                room01sRenderRecipe=recipe, captureRenderInputsSchema=CAPTURE_SCHEMA,
                activity='scripted-basic-72hz', cameraRoute='synthetic-stereo-64mm',
                startingState='neutral-synthetic-career', instrumentation='gpu-window-only',
                captureDuringWindow=False)})


class MaterialTextureAssignmentsContract(unittest.TestCase):
    def test_known_order_aliases_and_nonmutation(self):
        scene = scene_fixture()
        saved = deepcopy(scene)
        facts = validate_scene_material_textures(scene)
        validate_scene_identity(scene, 'room01s')
        self.assertEqual(facts['room']['materials'][1][0], 2)
        self.assertEqual(facts['room']['textures'][0], facts['room']['textures'][2])
        self.assertEqual(scene, saved)

    def test_empty_unknown_and_historical_absence(self):
        scene = scene_fixture()
        facts = scene['adoption']['materialTextureAssignments']
        self.assertEqual(validate_scene_material_textures(scene)['deck']['state'], 'known')
        facts['deck']['state'] = 'unknown'
        self.assertEqual(validate_scene_material_textures(scene)['deck']['state'], 'unknown')
        del scene['adoption']['materialTextureAssignments']
        before = deepcopy(scene)
        self.assertIsNone(validate_scene_material_textures(scene))
        validate_scene_identity(scene, 'room01s')
        self.assertEqual(scene, before)

    def test_capacity_and_untextured_materials(self):
        scene = scene_fixture()
        facts = scene['adoption']['materialTextureAssignments']['room']
        facts.update(textureSlots=512, materialSlots=256,
                     textures=[texture() for _ in range(512)], materials=[[-1] * 18 for _ in range(256)])
        scene['adoption']['textureSampling']['room'] = {
            'state': 'uniform', 'textureSlots': 512, 'entries': [{**texture(), 'count': 512}]}
        validate_scene_material_textures(scene)
        facts['textureSlots'] = 513
        with self.assertRaises(ValueError): validate_scene_material_textures(scene)
        facts.update(state='unknown', textures=[], materials=[])
        validate_scene_material_textures(scene)  # Unknown can describe a count above the snapshot cap.
        empty = scene['adoption']['materialTextureAssignments']['deck']
        empty.update(materialSlots=1, materials=[[-1] * 18])
        validate_scene_material_textures(scene)  # Authored untextured materials need no sampler slots.

    def test_malformed_and_partial_assignments_reject(self):
        mutations = [
            (['state'], True), (['textureSlots'], True), (['materialSlots'], -1),
            (['materialSlots'], 257), (['textures'], []), (['materials'], []),
            (['materials', 0], [-1] * 17), (['materials', 0], [-1] * 19),
            (['materials', 0, 0], True), (['materials', 0, 0], 0.),
            (['materials', 0, 0], -2), (['materials', 0, 0], 3),
            (['materials', 0, 17], 0), (['textures', 0, 'mipLevels'], 33),
            (['textures', 0, 'format'], 0),
            (['textures', 0, 'sampler', 'minLod'], float('nan')),
            (['textures', 0, 'sampler', 'maxLod'], float('inf')),
            (['textures', 0, 'sampler', 'anisotropyEnabled'], 1),
            (['textures', 0, 'sampler', 'minFilter'], False)]
        for path, value in mutations:
            with self.subTest(path=path, value=value):
                scene = scene_fixture()
                target = scene['adoption']['materialTextureAssignments']['room']
                for key in path[:-1]: target = target[key]
                target[path[-1]] = value
                with self.assertRaises(ValueError): validate_scene_material_textures(scene)
        for scope in ('room', 'deck'):
            scene = scene_fixture()
            scene['adoption']['materialTextureAssignments'][scope]['state'] = 'unknown'
            scene['adoption']['materialTextureAssignments'][scope]['materials'] = [[-1] * 18]
            with self.subTest(scope=scope), self.assertRaises(ValueError):
                validate_scene_material_textures(scene)

    def test_sampler_histogram_agreement_and_scope(self):
        scene = scene_fixture()
        scene['adoption']['materialTextureAssignments']['room']['textures'][0] = texture(True)
        with self.assertRaisesRegex(ValueError, 'histogram'):
            validate_scene_material_textures(scene)
        for mutation in ('missing-histogram', 'missing-scope', 'wrong-schema', 'wrong-room'):
            scene = scene_fixture()
            if mutation == 'missing-histogram': del scene['adoption']['textureSampling']
            if mutation == 'missing-scope': del scene['adoption']['materialTextureAssignments']['deck']
            if mutation == 'wrong-schema': scene['adoption']['materialTextureAssignments']['schema'] = 'v999'
            if mutation == 'wrong-room': scene['room'] = 'forest-astra'
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                validate_scene_material_textures(scene)

    def test_assignment_changes_scene_digest_and_completion_binding(self):
        scene = scene_fixture()
        changed = deepcopy(scene)
        row = changed['adoption']['materialTextureAssignments']['room']['materials'][0]
        row[0], row[3] = row[3], row[0]
        self.assertEqual(scene['adoption']['textureSampling'], changed['adoption']['textureSampling'])
        self.assertNotEqual(scene_identity_digest(scene), scene_identity_digest(changed))
        metadata = {'scene': scene, 'roomState': 'adopted'}
        self.assertEqual(validate_native_scene(metadata, {'scene': deepcopy(scene)}, 'room01s'), scene)
        with self.assertRaisesRegex(ValueError, 'completion/profile'):
            validate_native_scene(metadata, {'scene': changed}, 'room01s')

    def test_profile_receipt_and_validation_use_assignment_facts(self):
        from gfx_profile_evidence_contract import EvidenceContract
        from check_gfx_profile_evidence import admit, validate_profile
        fixture = EvidenceContract()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        profile = deepcopy(fixture.profile)
        profile['metadata']['scene'] = scene_fixture()
        path, run = fixture.fixture('assignments', profile)
        self.assertTrue(admit(path)['baselineAdmitted'])
        profile['metadata']['scene']['adoption']['materialTextureAssignments']['room']['materials'][0][0] = True
        with self.assertRaises(ValueError): validate_profile(profile)
        # Valid assignment edits must still fail the original receipt hash.
        receipt = fixture.base / run['receipt']['path']
        doc = json.loads(receipt.read_text())
        doc['metadata']['scene']['adoption']['materialTextureAssignments']['room']['materials'][0][0] = 1
        receipt.write_text(json.dumps(doc))
        with self.assertRaisesRegex(ValueError, 'identity mismatch'): admit(path)

    def test_v6_accepts_equal_complete_facts_and_copies_outputs(self):
        left, right = recipe_snapshot('control', 'composite-fxaa'), recipe_snapshot('candidate', 'direct2')
        before = deepcopy((left, right))
        result = compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)
        self.assertTrue(result['admitted'], result['reasons'])
        self.assertIn('construction', result['limits'])
        self.assertEqual(result['wholeFrame']['schema'], 'mdojoxr.gfxWholeFramePair.v1')
        self.assertEqual((left, right), before)
        facts = result['recipes'][0]['materialTextureAssignments']
        facts['room']['materials'][0][0] = 1
        self.assertEqual((left, right), before)
        self.assertEqual(result['recipes'][1]['materialTextureAssignments']['room']['materials'][0][0], 0)

    def test_v6_rejects_permutations_despite_equal_histograms(self):
        left, right = recipe_snapshot('control', 'composite-fxaa'), recipe_snapshot('candidate', 'direct4')
        row = right['profile']['metadata']['scene']['adoption']['materialTextureAssignments']['room']['materials'][0]
        row[0], row[3] = row[3], row[0]
        self.assertEqual(left['profile']['metadata']['scene']['adoption']['textureSampling'],
                         right['profile']['metadata']['scene']['adoption']['textureSampling'])
        result = compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)
        self.assertFalse(result['admitted'])
        self.assertEqual(result['reasons'], ['recipe-shared-material-assignments-differ'])
        # V5 already compares optional scene fields; v6 adds mandatory knownness.
        self.assertFalse(compare_room01s_recipes(left, right, policy=FILTERING_POLICY)['admitted'])

    def test_legacy_policies_and_absent_unknown_facts(self):
        self.assertEqual(CURRENT_POLICY, ASSIGNMENT_POLICY)
        left, right = recipe_snapshot('control', 'composite-fxaa'), recipe_snapshot('candidate', 'direct2')
        for item in (left, right):
            del item['profile']['metadata']['scene']['adoption']['materialTextureAssignments']
        self.assertTrue(compare_room01s_recipes(left, right)['admitted'])  # Existing two-arg v4 API.
        self.assertTrue(compare_room01s_recipes(left, right, policy=FILTERING_POLICY)['admitted'])
        result = compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)
        self.assertEqual(result['reasons'], ['recipe-requires-known-room-deck-material-assignments'])
        for scope in ('room', 'deck'):
            left, right = recipe_snapshot('control', 'composite-fxaa'), recipe_snapshot('candidate', 'direct2')
            for item in (left, right):
                facts = item['profile']['metadata']['scene']['adoption']['materialTextureAssignments'][scope]
                facts.update(state='unknown', textures=[], materials=[])
            result = compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)
            self.assertEqual(result['reasons'], ['recipe-requires-complete-room-deck-material-assignments'])

    def test_v6_retains_existing_run_capture_and_treatment_gates(self):
        for mutation in ('not-admitted', 'no-capture', 'other-apk', 'fallback', 'bad-index'):
            left, right = recipe_snapshot('control', 'composite-fxaa'), recipe_snapshot('candidate', 'direct2')
            if mutation == 'not-admitted': right['baselineAdmitted'] = False
            if mutation == 'no-capture': del right['run']['workload']['captureRenderInputsSchema']
            if mutation == 'other-apk': right['run']['binary']['sha256'] = 'd' * 64
            if mutation == 'fallback': right['profile']['identity']['renderRecipe']['presentation']['downgraded'] = True
            if mutation == 'bad-index':
                right['profile']['metadata']['scene']['adoption']['materialTextureAssignments']['room']['materials'][0][0] = 9
            with self.subTest(mutation=mutation):
                self.assertFalse(compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)['admitted'])
        with self.assertRaises(ValueError): project_pair_for_policy(left, right, 'v999')

    def test_policy_is_discoverable_without_launching_a_device(self):
        for script, flag in (('check_gfx_profile_evidence.py', '--comparison-policy'),
                             ('quest_benchmark_loop.py', '--room01s-comparison-policy')):
            output = subprocess.run([sys.executable, str(ROOT / 'tools' / script), '--help'],
                                    check=True, capture_output=True, text=True, cwd=ROOT)
            self.assertIn(flag, output.stdout)
            self.assertIn(ASSIGNMENT_POLICY, output.stdout)

    @unittest.skipUnless(os.environ.get('MDOJO_MATERIAL_ASSIGNMENTS_EMITTER'), 'isolated C++ emitter not supplied')
    def test_actual_cpp_scene_passes_python_validation(self):
        emitter = str(Path(os.environ['MDOJO_MATERIAL_ASSIGNMENTS_EMITTER']).resolve())
        output = subprocess.run([emitter, '--emit-scene'], check=True, capture_output=True, text=True)
        scene = json.loads(output.stdout)
        validate_scene_identity(scene, 'room01s')
        self.assertEqual(scene, scene_fixture())


if __name__ == '__main__':
    unittest.main()
