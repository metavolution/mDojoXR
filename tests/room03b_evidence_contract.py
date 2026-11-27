#!/usr/bin/env python3
"""Offline Room03B native attribution contracts; synthetic receipts prove no device run."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools')); sys.path.insert(0, str(ROOT / 'tests'))
import quest_room03b2 as p
from quest_scene_identity import validate_scene_identity, validate_native_scene
from quest_packaged_content import packaged_content
from quest_render_recipe import validate_native_recipe
from check_quest_automated_test import record_request, validate_request
from room03b2_evidence_contract import capabilities
from room04b1_evidence_contract import receipt_fixture as b1_receipt, make_apk
import quest_automated_test_artifacts_contract as automation_fixtures
import collect_quest_profile_run as collector
import check_quest_automated_test as automation
from check_gfx_profile_evidence import admit
from report_session import presentation_evidence_for_report, fnv1a64_file


def module_digest(caps):
    names = ['core', 'math', 'patterns', 'surfaces', 'geometry', 'botany', 'environment', 'worlds']
    s = 'procedural2B[' + ' '.join('proc2B_' + name + '=' + ('Y' if e['available'] else 'n')
        for name, e in zip(names, caps['modules'])) + ']'
    return hashlib.sha256(s.encode()).hexdigest()


def scene(variant='zen'):
    uri = p.ROOM03B_URIS[variant]; caps = capabilities()
    domain_keys = ('uniqueTriangles', 'expandedTriangles', 'instances', 'textureBytes', 'materials',
                   'texturedUnlitMaterials', 'corePbrMaterials', 'extendedPbrMaterials', 'livingChannels')
    domains = []
    for name in ('architecture', 'garden', 'floor'):
        values = dict(zip(domain_keys, (2, 4, 2, 16, 2, 0, 2, 0, 1)))
        domains.append({'id': name, 'contentSha256': hashlib.sha256(name.encode()).hexdigest(), **values})
    recipe_sha = hashlib.sha256((p.ROOM03B_SCHEMA + '|' + uri + '|high').encode()).hexdigest()
    f = {'schema': 'mdojoxr.room03b.generation.v2', 'uri': uri, 'worldVariant': variant, 'tier': 'high',
         'recipeSha256': recipe_sha, 'modulesSha256': module_digest(caps), 'budgetSha256': '1' * 64,
         'winningSeed': 47282490712102, 'candidatesEvaluated': 1, 'domains': domains,
         'cpu': {**{k: sum(d[k] for d in domains) for k in domain_keys}, 'minKeepoutClearanceMeters': 0.1,
                 'aestheticScore': 0.5, 'compileMs': 20.0},
         'native': {'staticBatches': 3, 'windSwayBatches': 1, 'replayItems': 5, 'replayItemLimit': 128,
                    'scope': 'environment-static-wind-living-including-owned-floor'}}
    text = 'mdojoxr.room03b.output.v2|' + recipe_sha + '|' + f['modulesSha256'] + '|' + f['budgetSha256']
    text += ''.join('|' + d['id'] + '|' + d['contentSha256'] for d in domains)
    f['outputSha256'] = hashlib.sha256(text.encode()).hexdigest()
    return {'room': 'room03b', 'recipe': {'schema': p.ROOM03B_SCHEMA, 'uri': uri, 'requestedUri': uri,
            'worldVariant': variant, 'tier': 'high', 'floor': 'owned-procedural2b-court-floor-v1'},
        'adoption': {'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
          'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room03b',
          'requestedProceduralUri': uri, 'procedural2b': f}}


def receipt(variant='zen'):
    profile, done, req = b1_receipt(); native = scene(variant)
    profile['metadata']['scene'] = deepcopy(native); done['scene'] = deepcopy(native)
    sample = done.pop('room03b2Capture'); sample['schema'] = 'mdojoxr.room03b.capture.v1'
    sample['sourcePresentationTimeSeconds'] = 10.0
    sample['effectiveUri'] = native['recipe']['uri']; sample['outputSha256'] = native['adoption']['procedural2b']['outputSha256']
    done['room03bCapture'] = sample
    req['room'] = 'room03b'; req.pop('room04b1Recipe')
    req['room03bRecipe'] = {'schema': p.ROOM03B_SCHEMA, 'requestedUri': native['recipe']['uri']}
    return profile, done, req


class Room03BEvidenceContract(unittest.TestCase):
    def test_five_canonical_variants_and_frame_binding(self):
        for name in p.ROOM03B_URIS:
            profile, done, req = receipt(name)
            with self.subTest(name=name):
                validate_scene_identity(done['scene'], 'room03b')
                validate_native_scene(profile['metadata'], done, 'room03b')
                validate_native_recipe(profile, done, req)
                for key, value in [('effectiveUri', p.ROOM03B_URIS['sith' if name != 'sith' else 'zen']),
                                   ('outputSha256', '0' * 64), ('qualityGeneration', 8), ('completedStep', 1119), ('sourcePresentationTimeSeconds', float('nan'))]:
                    altered = deepcopy(done); altered['room03bCapture'][key] = value
                    with self.assertRaises(ValueError): validate_native_recipe(profile, altered, req)
                altered = deepcopy(done); del altered['room03bCapture']
                with self.assertRaises(ValueError): validate_native_recipe(profile, altered, req)
                altered = deepcopy(req); altered['room03bRecipe']['requestedUri'] += '&seed=42'
                with self.assertRaises(ValueError): p.validate_room03b_request(altered)

    def test_facts_and_package_digest(self):
        native = scene(); f = native['adoption']['procedural2b']; p.validate_room03b_facts(f)
        for key in ('recipeSha256', 'outputSha256'):
            altered = deepcopy(f); altered[key] = '0' * 64
            with self.assertRaises(ValueError): p.validate_room03b_facts(altered)
        altered = deepcopy(f); altered['worldVariant'] = []
        with self.assertRaises(ValueError): p.validate_room03b_facts(altered)
        altered = deepcopy(f); altered['cpu']['instances'] += 1
        with self.assertRaises(ValueError): p.validate_room03b_facts(altered)
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
            apk = Path(tmp) / 'candidate.apk'; caps = capabilities(); make_apk(apk, caps)
            packaged_content(apk, 'room03b', proc2b_requested_uri=f['uri'], proc2b_modules_sha256=f['modulesSha256'])
            caps['modules'][0]['available'] = False; make_apk(apk, caps)
            with self.assertRaises(ValueError):
                packaged_content(apk, 'room03b', proc2b_requested_uri=f['uri'], proc2b_modules_sha256=f['modulesSha256'])

    def test_recorded_request_is_variant_specific(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
            root = Path(tmp); data = b'offline candidate'; (root / 'candidate.apk').write_bytes(data)
            (root / 'apk.sha256').write_text(hashlib.sha256(data).hexdigest() + '  candidate.apk\n')
            (root / 'eye-scale.txt').write_text('native\n')
            record_request(root, 'high', 'native', 'a' * 32, 'room03b', 'native', 1, 'panel', 'direct4',
                           room03b_variant='forest')
            value = json.loads((root / 'request.json').read_text()); validate_request(root, value)
            self.assertEqual(value['room03bRecipe']['requestedUri'], p.ROOM03B_URIS['forest'])

    def test_desktop_report_retains_only_valid_bound_capture(self):
        _, done, _ = receipt()
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
            image = Path(tmp) / 'frame.ppm'; image.write_bytes(b'offline frame')
            evidence = {'schema': 'mdojoxr.presentationEvidence.v1', 'recordingSessionId': 10,
                        'frames': 1200, 'requestedFrame': 1120, 'imagePath': str(image),
                        'imageBytes': image.stat().st_size, 'imageFnv1a64': fnv1a64_file(image),
                        'room03bCapture': done['room03bCapture']}
            report, status = presentation_evidence_for_report(evidence, 1200, 10)
            self.assertEqual(status, 'accepted')
            self.assertEqual(report['room03bCapture'], done['room03bCapture'])
            evidence['room03bCapture'] = {**evidence['room03bCapture'], 'completedStep': 1119}
            self.assertEqual(presentation_evidence_for_report(evidence, 1200, 10)[1], 'invalid-animation-capture')

    def test_offline_collection_and_independent_readmission(self):
        fixture = automation_fixtures.AutomationArtifactsContract(); fixture.setUp(); self.addCleanup(fixture.tearDown)
        root = fixture.prepare('high', 'native', room='room03b', eye_resolution='panel', room01s_render='direct4')
        old = json.loads((root / 'request.json').read_text()); make_apk(root / 'candidate.apk', capabilities())
        (root / 'apk.sha256').write_text(hashlib.sha256((root / 'candidate.apk').read_bytes()).hexdigest() + '  candidate.apk\n')
        (root / 'request.json').unlink()
        record_request(root, 'high', 'native', old['runToken'], 'room03b', 'native', 1, 'panel', 'direct4')
        source, sample, _ = receipt(); profile = automation.load(root / 'gfx-profile.json'); done = automation.load(root / 'completed.json')
        for key in ('renderCoverageSchema', 'renderedSamples', 'renderRecipeSchema', 'stageLayout'): profile[key] = source[key]
        for key in ('renderRecipe', 'imageFormation', 'syntheticView'): profile['identity'][key] = deepcopy(source['identity'][key])
        profile['metadata'].update(scene=deepcopy(sample['scene']), roomState='procedural-requested',
                                   presentationPlan=deepcopy(source['metadata']['presentationPlan']))
        done['scene'] = deepcopy(sample['scene']); done['room03bCapture'] = deepcopy(sample['room03bCapture'])
        done['room03bCapture']['qualityGeneration'] = profile['metadata']['qualityGeneration']
        done['captureRenderInputs'] = deepcopy(sample['captureRenderInputs']); done['captureAfterProfileWindow'] = True
        fixture.write(root, 'gfx-profile.json', profile); fixture.write(root, 'completed.json', done)
        (root / 'device-serial.txt').write_text('QUEST-UNIT-A\n')
        collector.begin(root); collector.finish(root); automation.seal(root)
        automation.write_new(root / 'verified.json', automation.check(root))
        result = admit(collector.collect(root)); self.assertTrue(result['baselineAdmitted'])
        self.assertEqual(result['run']['workload']['scene'], 'room03b')

if __name__ == '__main__': unittest.main()
