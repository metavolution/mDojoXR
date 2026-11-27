#!/usr/bin/env python3
"""Offline cyan-grid evidence contracts: fixtures do not claim native execution."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tests'))
import quest_room03b2 as proc2b
from quest_scene_identity import validate_scene_identity, validate_native_scene
from quest_packaged_content import packaged_content, PREFIX, STYLE
from quest_render_recipe import validate_native_recipe
from check_quest_automated_test import record_request, validate_request
from room03b2_evidence_contract import facts_fixture, capabilities, capability_digest, composition_digest
from material_texture_assignments_contract import recipe_snapshot
import quest_automated_test_artifacts_contract as automation_fixtures
import collect_quest_profile_run as collector
import check_quest_automated_test as automation
from check_gfx_profile_evidence import admit


def facts():
    f = facts_fixture('high', explicit=True, sky=False)
    f['uri'] = f['requestedUri'] = proc2b.ROOM04B3_URI
    f['intentSha256'] = hashlib.sha256(f['requestedUri'].encode()).hexdigest()
    for name in ('archive-wall-stars-far', 'archive-wall-stars-mid', 'archive-wall-stars-near'):
        f['domains'].append({'id': name, 'contentSha256': hashlib.sha256(name.encode()).hexdigest(),
            'uniqueTriangles': 2, 'expandedTriangles': 4, 'textureBytes': 16,
            'placementCertified': True, 'placementWorkItems': 4, 'clearanceLowerBound': None,
            'realization': None})
    f['cpu'] = {'uniqueTriangles': 12, 'expandedTriangles': 24, 'uniquePreparedTextureBytes': 96}
    f['outputSha256'] = composition_digest(f)
    return f


def scene():
    f = facts()
    return {'room': proc2b.ROOM04B3, 'recipe': {
        'schema': proc2b.ROOM04B3_SCHEMA, 'uri': f['uri'], 'requestedUri': f['requestedUri'],
        'tier': 'high', 'floor': 'owned-procedural2b2-court-v1'},
        'adoption': {'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
            'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': proc2b.ROOM04B3,
            'requestedProceduralUri': f['requestedUri'], 'procedural2b': f}}


def request():
    return {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': proc2b.ROOM04B3,
        'room04b3Recipe': {'schema': proc2b.ROOM04B3_SCHEMA, 'requestedUri': proc2b.ROOM04B3_URI},
        'captureRenderInputsSchema': 'captured-render-inputs-v1', 'profileWindows': 1,
        'graphicsDetail': 'high', 'eyeResolution': 'panel', 'eyeScale': 'native',
        'sceneScale': 'native', 'room01sRenderRecipe': 'direct4'}


def receipt_fixture():
    profile = recipe_snapshot('test', 'direct4')['profile']
    profile['metadata']['scene'] = scene()
    profile['metadata']['roomState'] = 'procedural-requested'
    profile['metadata']['qualityGeneration'] = 7
    done = {'scene': deepcopy(profile['metadata']['scene']), 'steps': 1200, 'sourceStepHz': 72,
            'room01sRenderRecipe': 'direct4'}
    secs = 1234.123456789
    done['room03b2Capture'] = {'schema': 'mdojoxr.room03b2.capture.v1',
        'clock': 'renderer-monotonic-f64-wind-f32-v1',
        'outputSha256': done['scene']['adoption']['procedural2b']['outputSha256'],
        'effectiveUri': proc2b.ROOM04B3_URI, 'qualityGeneration': 7, 'completedStep': 1120,
        'presentationTimeSeconds': secs, 'windUniformTimeSeconds': struct.unpack('<f', struct.pack('<f', secs))[0]}
    identity = profile['identity']
    done['captureRenderInputs'] = {'schema': 'captured-render-inputs-v1', 'eye': 0,
        'renderer': identity['renderer'], 'views': identity['views'], 'sceneExtent': deepcopy(identity['sceneExtent']),
        'outputExtent': {'width': identity['width'], 'height': identity['height']},
        **{key: deepcopy(identity[key]) for key in ('renderRecipe', 'imageFormation', 'syntheticView')}}
    return profile, done, request()


def make_apk(path, manifest):
    entries = {STYLE: b'{}', 'assets/procedural2B/capabilities.json': json.dumps(manifest).encode(),
               'shaders/mesh_opaque_unlit_inline.frag.spv': b'opaque',
               'shaders/mesh_translucent_unlit_inline.frag.spv': b'blend'}
    digest = hashlib.sha256(''.join(k + '\n' + hashlib.sha256(v).hexdigest() + '\n'
                             for k, v in sorted(entries.items())).encode()).hexdigest()
    entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + digest + '\n' +
        ''.join(k + '\n' for k in sorted(entries))).encode()
    with ZipFile(path, 'w') as archive:
        for key, value in entries.items(): archive.writestr(PREFIX + key, value)


class Room04B3EvidenceContract(unittest.TestCase):
    def test_scene_request_and_capture_are_bound(self):
        profile, done, req = receipt_fixture()
        proc2b.validate_room04b3_request(req)
        validate_scene_identity(done['scene'], proc2b.ROOM04B3)
        validate_native_scene(profile['metadata'], done, proc2b.ROOM04B3)
        validate_native_recipe(profile, done, req)
        for field, value in [('graphicsDetail', 'low'), ('eyeScale', '0.75'), ('sceneScale', '0.5'),
                             ('eyeResolution', 'recommended'), ('room01sRenderRecipe', 'direct2')]:
            changed = deepcopy(req);changed[field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                proc2b.validate_room04b3_request(changed)
        for uri in (proc2b.ROOM04B3_URI.replace('cyan-grid', 'orbital-night'),
                    proc2b.ROOM04B3_URI.replace('seed=42', 'seed=43'),
                    proc2b.ROOM04B3_URI.replace('density=1', 'density=0.5'),
                    proc2b.ROOM04B3_URI.replace('tier=high', 'tier=med'), proc2b.ROOM04B3_URI + '&seed=42'):
            changed = deepcopy(req);changed['room04b3Recipe']['requestedUri'] = uri
            with self.subTest(uri=uri), self.assertRaises(ValueError): proc2b.validate_room04b3_request(changed)
        changed = deepcopy(done);changed['room03b2Capture']['outputSha256'] = '0' * 64
        with self.assertRaises(ValueError): validate_native_recipe(profile, changed, req)
        changed = deepcopy(done);changed['room03b2Capture']['effectiveUri'] = proc2b.ROOM04B3_URI.replace('seed=42', 'seed=43')
        with self.assertRaises(ValueError): validate_native_recipe(profile, changed, req)
        changed = deepcopy(profile);changed['identity']['sceneExtent']['width'] -= 1
        with self.assertRaises(ValueError): validate_native_recipe(changed, done, req)
        changed = deepcopy(profile);changed['metadata']['xrPresentation']['eyes'][1]['width'] -= 1
        with self.assertRaises(ValueError): validate_native_recipe(changed, done, req)
        changed = deepcopy(profile);changed['identity']['renderRecipe']['presentation']['samples'] = 2
        with self.assertRaises(ValueError): validate_native_recipe(changed, done, req)

    def test_fact_integrity_domains_and_unsupported_producer_claim(self):
        f = facts();proc2b.validate_facts(f, family=proc2b.ROOM04B3)
        for field in ('intentSha256', 'semanticSha256', 'outputSha256', 'modulesSha256'):
            bad = deepcopy(f);bad[field] = '0' * 64
            with self.subTest(field=field), self.assertRaises(ValueError): proc2b.validate_facts(bad, family=proc2b.ROOM04B3)
        bad = deepcopy(f);bad['domains'][3]['id'] = 'archive-wall-stars-mid';bad['outputSha256'] = composition_digest(bad)
        with self.assertRaises(ValueError): proc2b.validate_facts(bad, family=proc2b.ROOM04B3)
        # Native facts do not carry producer-revision attestation. Reject a
        # fabricated new claim rather than accepting it as a known build fact.
        bad = deepcopy(f);bad['producerRevision'] = 'different-producer'
        with self.assertRaises(ValueError): proc2b.validate_facts(bad, family=proc2b.ROOM04B3)

    def test_package_capabilities_digest_and_request_identity(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
            apk = Path(tmp) / 'candidate.apk';caps = capabilities();make_apk(apk, caps)
            digest = capability_digest(caps)
            result = packaged_content(apk, proc2b.ROOM04B3, proc2b_requested_uri=proc2b.ROOM04B3_URI,
                                      proc2b_modules_sha256=digest)
            self.assertEqual(result['scene-recipe.json'], b'{}\n')
            with self.assertRaises(ValueError):
                packaged_content(apk, proc2b.ROOM04B3, proc2b_requested_uri=proc2b.ROOM04B3_URI,
                                 proc2b_modules_sha256='0' * 64)
            with self.assertRaises(ValueError):
                packaged_content(apk, proc2b.ROOM04B3, proc2b_requested_uri=proc2b.ROOM04B3_URI.replace('seed=42', 'seed=43'),
                                 proc2b_modules_sha256=digest)
            caps['modules'][7]['available'] = False;make_apk(apk, caps)
            with self.assertRaises(ValueError):
                packaged_content(apk, proc2b.ROOM04B3, proc2b_requested_uri=proc2b.ROOM04B3_URI,
                                 proc2b_modules_sha256=capability_digest(caps))

    def test_recorded_request_is_exact_and_correlated(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
            root = Path(tmp);data = b'offline candidate';(root / 'candidate.apk').write_bytes(data)
            (root / 'apk.sha256').write_text(hashlib.sha256(data).hexdigest() + '  candidate.apk\n')
            (root / 'eye-scale.txt').write_text('native\n')
            record_request(root, 'high', 'native', 'a' * 32, proc2b.ROOM04B3, 'native', 1, 'panel', 'direct4')
            value = json.loads((root / 'request.json').read_text())
            self.assertEqual(value['room04b3Recipe']['requestedUri'], proc2b.ROOM04B3_URI)
            validate_request(root, value)
            value['apkSha256'] = '0' * 64
            with self.assertRaises(ValueError): validate_request(root, value)

    def test_complete_offline_collection_and_independent_readmission(self):
        fixture = automation_fixtures.AutomationArtifactsContract()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        root = fixture.prepare('high', 'native', room=proc2b.ROOM04B3,
                               eye_resolution='panel', room01s_render='direct4')
        old = json.loads((root / 'request.json').read_text())
        make_apk(root / 'candidate.apk', capabilities())
        (root / 'apk.sha256').write_text(hashlib.sha256((root / 'candidate.apk').read_bytes()).hexdigest() + '  candidate.apk\n')
        (root / 'request.json').unlink()
        record_request(root, 'high', 'native', old['runToken'], proc2b.ROOM04B3,
                       'native', 1, 'panel', 'direct4')
        source, sample, _ = receipt_fixture()
        profile = automation.load(root / 'gfx-profile.json')
        done = automation.load(root / 'completed.json')
        for key in ('renderCoverageSchema', 'renderedSamples', 'renderRecipeSchema', 'stageLayout'):
            profile[key] = source[key]
        for key in ('renderRecipe', 'imageFormation', 'syntheticView'):
            profile['identity'][key] = deepcopy(source['identity'][key])
        profile['metadata'].update(scene=deepcopy(sample['scene']), roomState='procedural-requested',
                                   presentationPlan=deepcopy(source['metadata']['presentationPlan']))
        done['scene'] = deepcopy(sample['scene'])
        done['room03b2Capture'] = deepcopy(sample['room03b2Capture'])
        done['room03b2Capture']['qualityGeneration'] = profile['metadata']['qualityGeneration']
        done['captureRenderInputs'] = deepcopy(sample['captureRenderInputs'])
        done['captureAfterProfileWindow'] = True
        fixture.write(root, 'gfx-profile.json', profile)
        fixture.write(root, 'completed.json', done)
        (root / 'device-serial.txt').write_text('QUEST-UNIT-A\n')
        collector.begin(root); collector.finish(root)
        automation.seal(root)
        automation.write_new(root / 'verified.json', automation.check(root))
        result = admit(collector.collect(root))
        self.assertTrue(result['baselineAdmitted'])
        self.assertEqual(result['run']['workload']['scene'], proc2b.ROOM04B3)

if __name__ == '__main__': unittest.main()
