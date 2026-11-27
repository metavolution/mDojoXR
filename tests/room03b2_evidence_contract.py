#!/usr/bin/env python3
"""Small, offline contracts for Room03B2 facts and target-frame attribution."""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import quest_room03b2 as validator
from quest_scene_identity import validate_scene_identity, scene_identity_digest
from quest_packaged_content import packaged_content, selected_room_asset, PREFIX, STYLE
from check_asset_preflight_report import check_report, VISUAL_CAPABILITY_FIELDS


MODULES = ('core', 'math', 'patterns', 'surfaces', 'geometry', 'botany',
           'environment', 'worlds', 'world-zen-dojo', 'world-biocyber',
           'world-hangar', 'world-forest')
CAPS = {'low': (32000, 55000, 8 * 1024**2, 48, 2),
        'med': (70000, 110000, 24 * 1024**2, 96, 4),
        'high': (160000, 420000, 96 * 1024**2, 150, 8)}


def text_bytes(value):
    data = value.encode('utf-8')
    return len(data).to_bytes(8, 'little') + data


def capabilities():
    return {'schema': 'mgfx.proc2b.capabilities.v1', 'modules': [
        {'id': name, 'version': 1, 'available': True} for name in MODULES]}


def capability_digest(manifest):
    # Independent wire assembly: the C++ module table writes LE uint64 fields.
    data = text_bytes('mgfx.proc2b.capabilities.v1')
    data += len(manifest['modules']).to_bytes(8, 'little')
    for item in manifest['modules']:
        data += text_bytes(item['id'])
        data += item['version'].to_bytes(8, 'little')
        data += int(item['available']).to_bytes(8, 'little')
    return hashlib.sha256(data).hexdigest()


def recipe_uri(tier=None, sky=True, pulsepath='loop'):
    # Fixed canonical spelling, not obtained from the parser under test.
    uri = ('procedural2B://room03b2?version=1&world=zen&seed=42&density=1' +
            ('' if tier is None else '&tier=' + tier) +
            '&warmth=0.5&curvature=0.5&symmetry=0.5&patina=0.5&emission=0.5'
            '&morphology=1&starfield=' + ('1' if sky else '0') +
            '&portal=0&animate=1&breathing=1&pulse=1&wind=0.25&intensity=1&speed=1')
    return uri + ('&pulsepath=pingpong' if pulsepath == 'pingpong' else '')


def composition_digest(facts):
    # Mirrors the documented producer wire, using no validator packing helpers.
    data = text_bytes('mgfx.proc2b.composition.v2') + text_bytes(facts['semanticSha256'])
    data += len(facts['domains']).to_bytes(8, 'little')
    for domain in facts['domains']:
        data += text_bytes(domain['id']) + text_bytes(domain['contentSha256'])
        r = domain['realization']
        data += int(r is not None).to_bytes(8, 'little')
        if r is not None:
            for key in ('secondaryRadialSegments', 'patternTileResolution', 'degradationStep'):
                data += r[key].to_bytes(8, 'little')
            for key in ('maxChordError', 'secondaryLeafFraction'):
                data += struct.pack('<f', r[key]) + b'\0' * 4
            data += int(r['microdetailEnabled']).to_bytes(8, 'little')
            data += len(r['retryReasons']).to_bytes(8, 'little')
            for reason in r['retryReasons']:
                data += reason.to_bytes(8, 'little')
    return hashlib.sha256(data + text_bytes(facts['modulesSha256'])).hexdigest()


def facts_fixture(tier='med', *, native=True, explicit=False, sky=True, pulsepath='loop'):
    domains = []
    for name in ('court', 'architecture', 'garden') + (('sky',) if sky else ()):
        domains.append({'id': name, 'contentSha256': hashlib.sha256(name.encode()).hexdigest(),
                        'uniqueTriangles': 2, 'expandedTriangles': 4, 'textureBytes': 16,
                        'placementCertified': True, 'placementWorkItems': 4,
                        'clearanceLowerBound': None, 'realization': None})
    domains[2]['realization'] = {
        'secondaryRadialSegments': 6, 'patternTileResolution': 128, 'degradationStep': 2,
        'maxChordError': 0.125, 'secondaryLeafFraction': 0.5,
        'microdetailEnabled': False, 'retryReasons': [1, 2]}
    requested = recipe_uri(tier if explicit else None, sky, pulsepath)
    facts = {'schema': 'mdojoxr.room03b2.facts.v1', 'uri': recipe_uri(tier, sky, pulsepath),
             'requestedUri': requested, 'tier': tier,
             'intentSha256': hashlib.sha256(requested.encode()).hexdigest(),
             'semanticSha256': hashlib.sha256(b'fixture layout').hexdigest(),
             'outputSha256': '', 'modulesSha256': capability_digest(capabilities()),
             'domains': domains,
             'cpu': {'uniqueTriangles': 2 * len(domains), 'expandedTriangles': 4 * len(domains),
                     'uniquePreparedTextureBytes': 16 * len(domains)}, 'native': None}
    if native:
        facts['native'] = {'replayItems': 4, 'replayItemLimit': CAPS[tier][3],
                           'staticBatches': 2, 'dynamicBatches': 1, 'livingGroups': 1,
                           'nativeTextureBytes': 256,
                           'nativeTextureByteLimit': CAPS[tier][2] * 2 + 4 * 1024**2,
                           'scope': 'environment-including-owned-court'}
    facts['outputSha256'] = composition_digest(facts)
    return facts


def capture_fixture(pulsepath='loop'):
    facts = facts_fixture(pulsepath=pulsepath)
    scene = {'room': 'room03b2', 'recipe': {
        'schema': 'mdojoxr.room03b2.recipe.v1', 'uri': facts['uri'],
        'requestedUri': facts['requestedUri'], 'tier': 'med',
        'floor': 'owned-procedural2b2-court-v1'}, 'adoption': {
            'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
            'blossomsAdopted': False, 'blossomsDrawEligible': False,
            'effectiveRoom': 'room03b2', 'requestedProceduralUri': facts['requestedUri'],
            'procedural2b': facts}}
    seconds = 1234.123456789
    done = {'scene': scene, 'steps': 1200, 'sourceStepHz': 72, 'room03b2Capture': {
        'schema': 'mdojoxr.room03b2.capture.v1',
        'clock': 'renderer-monotonic-f64-wind-f32-v1', 'outputSha256': facts['outputSha256'],
        'effectiveUri': facts['uri'], 'qualityGeneration': 7, 'completedStep': 1120,
        'presentationTimeSeconds': seconds,
        'windUniformTimeSeconds': struct.unpack('<f', struct.pack('<f', seconds))[0]}}
    request = {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': 'room03b2',
               'room03b2Recipe': {'schema': 'mdojoxr.room03b2.recipe.v1',
                                 'requestedUri': facts['requestedUri']},
               'captureRenderInputsSchema': 'captured-render-inputs-v1', 'profileWindows': 1}
    return {'metadata': {'qualityGeneration': 7}}, done, request


def replace_at(value, path, replacement):
    for key in path[:-1]:
        value = value[key]
    value[path[-1]] = replacement


class Room05cIdentityContract(unittest.TestCase):
    def test_native_scene_requires_insert_and_matching_identity(self):
        facts = facts_fixture('high', sky=False)
        facts['uri'] = facts['requestedUri'] = validator.ROOM05C_URI
        facts['intentSha256'] = hashlib.sha256(facts['requestedUri'].encode()).hexdigest()
        insert = deepcopy(facts['domains'][2])
        insert.update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['domains'].append(insert)
        facts['cpu']['uniqueTriangles'] += insert['uniqueTriangles']
        facts['cpu']['expandedTriangles'] += insert['expandedTriangles']
        facts['cpu']['uniquePreparedTextureBytes'] += insert['textureBytes']
        facts['outputSha256'] = composition_digest(facts)
        scene = {'room': 'room05c', 'recipe': {'schema': validator.ROOM05C_SCHEMA,
                 'uri': facts['uri'], 'requestedUri': facts['requestedUri'], 'tier': 'high',
                 'floor': 'owned-procedural2b2-court-v1'}, 'adoption': {
                 'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05c',
                 'requestedProceduralUri': facts['requestedUri'], 'procedural2b': facts}}
        validator.validate_room05c_scene(scene)
        validate_scene_identity(scene, validator.ROOM05C_URI)
        self.assertEqual(len(scene_identity_digest(scene)), 64)
        with self.assertRaises(ValueError): validate_scene_identity(scene, 'room05c')
        with self.assertRaises(ValueError):
            validate_scene_identity(scene, validator.ROOM05C_URI.replace('seed=42', 'seed=43'))
        bad = deepcopy(scene)
        bad['adoption']['procedural2b']['domains'][-1]['expandedTriangles'] = 0
        with self.assertRaises(ValueError): validator.validate_room05c_scene(bad)
        with self.assertRaises(ValueError): validate_scene_identity(bad, validator.ROOM05C_URI)
        bad = deepcopy(scene)
        bad['recipe']['requestedUri'] = bad['recipe']['requestedUri'].replace('seed=42', 'seed=43')
        with self.assertRaises(ValueError): validator.validate_room05c_scene(bad)

    def test_independent_recipe_and_capture_admission(self):
        uri = validator.ROOM05C_URI
        self.assertEqual(validator.canonical_room05c_uri(validator.parse_room05c_uri(uri)), uri)
        sample = {'schema': 'mdojoxr.room03b2.capture.v1', 'clock': 'renderer-monotonic-f64-wind-f32-v1',
                  'outputSha256': 'a' * 64, 'effectiveUri': uri, 'qualityGeneration': 1,
                  'completedStep': 1, 'presentationTimeSeconds': 0.0, 'windUniformTimeSeconds': 0.0}
        validator.validate_capture_sample(sample, 1)
        for bad in ('procedural2B://room05c?version=2', uri + '&seed=3', uri + '&world=zen', uri.replace('tier=high', 'tier=desktop')):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                validator.parse_room05c_uri(bad)
            with self.assertRaises(ValueError):
                validator.validate_capture_sample({**sample, 'effectiveUri': bad}, 1)

    def test_package_binds_explicit_selection_to_capabilities(self):
        uri = validator.ROOM05C_URI
        caps = capabilities()
        entries = {STYLE: b'{}', 'assets/procedural2B/capabilities.json': json.dumps(caps).encode(),
                   'shaders/basic.spv': b'shader'}
        digest = hashlib.sha256(''.join(k + '\n' + hashlib.sha256(v).hexdigest() + '\n'
                               for k, v in sorted(entries.items())).encode()).hexdigest()
        entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + digest + '\n' +
                                   ''.join(k + '\n' for k in sorted(entries))).encode()
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            apk = Path(tmp) / 'candidate.apk'
            with ZipFile(apk, 'w') as archive:
                for name, contents in entries.items(): archive.writestr(PREFIX + name, contents)
            self.assertEqual(selected_room_asset(uri), 'scene-recipe.json')
            self.assertEqual(packaged_content(apk, uri, proc2b_requested_uri=uri,
                proc2b_modules_sha256=capability_digest(caps))['scene-recipe.json'], b'{}\n')
            with self.assertRaises(ValueError):
                packaged_content(apk, uri, proc2b_requested_uri=uri.replace('seed=42', 'seed=43'), preflight=True)
            with self.assertRaises(ValueError):
                packaged_content(apk, uri, proc2b_requested_uri=uri, proc2b_modules_sha256='0' * 64)
            with self.assertRaises(ValueError): selected_room_asset('room05c')
            caps['modules'][4]['available'] = False  # geometry is mandatory
            entries['assets/procedural2B/capabilities.json'] = json.dumps(caps).encode()
            digest = hashlib.sha256(''.join(k + '\n' + hashlib.sha256(v).hexdigest() + '\n'
                                   for k, v in sorted(entries.items()) if k != 'manifest.txt').encode()).hexdigest()
            entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + digest + '\n' +
                                       ''.join(k + '\n' for k in sorted(entries) if k != 'manifest.txt')).encode()
            with ZipFile(apk, 'w') as archive:
                for name, contents in entries.items(): archive.writestr(PREFIX + name, contents)
            with self.assertRaises(ValueError):
                packaged_content(apk, uri, proc2b_requested_uri=uri, preflight=True)

class Room05bIdentityContract(unittest.TestCase):
    def fixture(self, native=True):
        facts = facts_fixture('high', native=native, sky=False)
        facts['uri'] = facts['requestedUri'] = validator.ROOM05B_URI
        facts['intentSha256'] = hashlib.sha256(facts['requestedUri'].encode()).hexdigest()
        facts['domains'][2].update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['outputSha256'] = composition_digest(facts)
        scene = {'room': 'room05b', 'recipe': {'schema': validator.ROOM05B_SCHEMA,
                 'uri': facts['uri'], 'requestedUri': facts['requestedUri'], 'tier': 'high',
                 'floor': 'owned-procedural2b2-court-v1'}, 'adoption': {
                 'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05b',
                 'requestedProceduralUri': facts['requestedUri'], 'procedural2b': facts}}
        return scene

    def test_host_domain_and_output_are_independent(self):
        scene = self.fixture()
        validator.validate_room05b_scene(scene)
        validate_scene_identity(scene, validator.ROOM05B_URI)
        self.assertEqual(len(scene_identity_digest(scene)), 64)
        for selection in ('room05b', validator.ROOM05C_URI, validator.ROOM05B_URI.replace('seed=42', 'seed=43')):
            with self.subTest(selection=selection), self.assertRaises(ValueError):
                validate_scene_identity(scene, selection)
        for field, value in (('room', 'room05c'), ('effectiveRoom', 'room05c')):
            bad = deepcopy(scene)
            (bad if field == 'room' else bad['adoption'])[field] = value
            with self.assertRaises(ValueError): validator.validate_room05b_scene(bad)
        for mutation in ('output', 'insert', 'garden', 'host'):
            bad = deepcopy(scene)
            facts = bad['adoption']['procedural2b']
            if mutation == 'output': facts['outputSha256'] = '0' * 64
            if mutation == 'insert': facts['domains'][2]['expandedTriangles'] = 0
            if mutation == 'garden': facts['domains'][2]['id'] = 'garden'
            if mutation == 'host': facts['uri'] = facts['uri'].replace('room05b', 'room05c')
            with self.subTest(mutation=mutation), self.assertRaises(ValueError): validator.validate_room05b_scene(bad)

    def test_package_binds_raw_uri_and_capability_digest(self):
        uri, caps = validator.ROOM05B_URI, capabilities()
        caps['modules'][5]['available'] = False  # Bridge has no botany domain.
        self.assertEqual(validator.validate_capabilities(caps, uri, family=validator.ROOM05B), capability_digest(caps))
        entries = {STYLE: b'{}', 'assets/procedural2B/capabilities.json': json.dumps(caps).encode(),
                   'shaders/basic.spv': b'shader'}
        digest = hashlib.sha256(''.join(k + '\n' + hashlib.sha256(v).hexdigest() + '\n'
                               for k, v in sorted(entries.items())).encode()).hexdigest()
        entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + digest + '\n' + ''.join(k + '\n' for k in sorted(entries))).encode()
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            apk = Path(tmp) / 'bridge.apk'
            with ZipFile(apk, 'w') as archive:
                for name, contents in entries.items(): archive.writestr(PREFIX + name, contents)
            self.assertEqual(packaged_content(apk, uri, proc2b_requested_uri=uri,
                proc2b_modules_sha256=capability_digest(caps))['scene-recipe.json'], b'{}\n')
            for selection in ('room05b', uri.replace('room05b', 'room05c')):
                with self.assertRaises(ValueError):
                    packaged_content(apk, selection, proc2b_requested_uri=uri, preflight=True)
            with self.assertRaises(ValueError):
                packaged_content(apk, uri, proc2b_requested_uri=uri, proc2b_modules_sha256='0' * 64)

    def test_cpu_preflight_binds_request_generation_and_schema(self):
        facts = self.fixture(native=False)['adoption']['procedural2b']
        empty = {'objects': 0, 'meshes': 0, 'materials': 0, 'textures': 0, 'triangles': 0,
                 'hasBounds': False, 'failureCode': 'none', 'sourcePathFingerprint': 'not-selected',
                 'visualCapabilities': {field: False for field in VISUAL_CAPABILITY_FIELDS},
                 'surfaceDetail': 'not-available'}
        room = {**deepcopy(empty), 'role': 'room', 'selected': False, 'ok': True,
                'readiness': 'not-selected', 'path': '', 'diagnostics': ['procedural room selected']}
        saber = {**deepcopy(empty), 'role': 'saber', 'selected': True, 'ok': True, 'readiness': 'renderable',
                 'path': 'saber.glb', 'sourcePathFingerprint': '0' * 16, 'hasBounds': True,
                 'meshes': 1, 'triangles': 1, 'surfaceDetail': 'geometry-only', 'diagnostics': []}
        preflight = {'schema': 'mdojoxr.room05b.preflight.v1', 'scope': 'cpu-only', 'nativePublished': False,
                     'uri': facts['requestedUri'], 'effectiveUri': facts['uri'], 'ok': True, 'generation': facts}
        document = {'schema': 'mdojoxr.assetPreflight.v5', 'ok': True, 'proceduralRoom': True,
                    'assets': [room, saber], 'procedural2b': preflight}
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            path = Path(tmp) / 'report.json'
            def check(value):
                path.write_text(json.dumps(value))
                return check_report(path, True, True, True)
            self.assertIsNone(check(document))
            for mutation in ('schema', 'host', 'output', 'effective', 'native'):
                bad = deepcopy(document)
                flow = bad['procedural2b']
                if mutation == 'schema': flow['schema'] = 'mdojoxr.room05b.preflight.v2'
                if mutation == 'host': flow['uri'] = flow['uri'].replace('room05b', 'room05c')
                if mutation == 'output': flow['generation']['outputSha256'] = '0' * 64
                if mutation == 'effective': flow['effectiveUri'] = flow['effectiveUri'].replace('seed=42', 'seed=43')
                if mutation == 'native': flow['nativePublished'] = True
                with self.subTest(mutation=mutation): self.assertIsNotNone(check(bad))
            failed = deepcopy(document)
            failed['ok'] = False
            failed['assets'][0]['ok'] = False
            failed['procedural2b'] = {'schema': 'mdojoxr.room05b.preflight.v1', 'scope': 'cpu-only',
                                      'nativePublished': False, 'uri': facts['requestedUri'],
                                      'ok': False, 'error': 'compilation failed'}
            path.write_text(json.dumps(failed))
            self.assertIsNone(check_report(path, True, False, True))
            failed['procedural2b']['error'] = ''
            path.write_text(json.dumps(failed))
            self.assertIsNotNone(check_report(path, True, False, True))

class Room03B2EvidenceContract(unittest.TestCase):
    def reject_facts(self, path, value):
        facts = facts_fixture()
        replace_at(facts, path, value)
        with self.assertRaises(ValueError):
            validator.validate_facts(facts)

    def test_valid_native_and_cpu_facts_across_profiles(self):
        for tier in CAPS:
            for explicit in (False, True):
                for sky in (False, True):
                    with self.subTest(tier=tier, explicit=explicit, sky=sky):
                        validator.validate_facts(facts_fixture(tier, explicit=explicit, sky=sky))
                        cpu = facts_fixture(tier, native=False, explicit=explicit, sky=sky)
                        validator.validate_facts(cpu, native=False)
                        with self.assertRaises(ValueError):
                            validator.validate_facts(cpu)
        with self.assertRaises(ValueError):
            validator.validate_facts(facts_fixture(), native=False)

    def test_recipe_aliases_and_invalid_tokens(self):
        parsed = validator.parse_uri('procedural2b://room03B2?seed=42&world=dojo&tier=mobile')
        self.assertEqual(validator.canonical_uri(parsed), recipe_uri('med'))
        for query in ('density=1e999', 'density=1e-999', 'seed=18446744073709551616',
                      'tier=ultra', 'seed=1&seed=2', 'unknown=1', 'animate=2', 'morphology=3'):
            with self.subTest(query=query), self.assertRaises(ValueError):
                validator.parse_uri('procedural2B://room03b2?' + query)

    def test_returning_pulse_recipe_and_default_compatibility(self):
        old = recipe_uri()
        self.assertEqual(validator.canonical_uri(validator.parse_uri(old)), old)
        self.assertEqual(validator.canonical_uri(validator.parse_uri(old + '&pulsepath=loop')), old)
        alternate = recipe_uri(pulsepath='pingpong')
        self.assertEqual(validator.canonical_uri(validator.parse_uri(alternate)), alternate)
        for suffix in ('pulsepath=unknown', 'pulsepath=', 'pulsepath=1',
                       'pulsepath=loop&pulsepath=pingpong'):
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                validator.parse_uri(old + '&' + suffix)

    def test_returning_pulse_capture_is_bound_to_selected_path(self):
        profile, done, request = capture_fixture('pingpong')
        validator.validate_capture(profile, done, request)
        loop_facts = facts_fixture()
        pingpong_facts = done['scene']['adoption']['procedural2b']
        self.assertEqual(loop_facts['outputSha256'], pingpong_facts['outputSha256'])
        self.assertNotEqual(loop_facts['intentSha256'], pingpong_facts['intentSha256'])
        # Same resident geometry is allowed; silently switching the captured path is not.
        done['room03b2Capture']['effectiveUri'] = recipe_uri('med')
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)

    def test_recipe_domain_and_digest_mutations(self):
        cases = [(('uri',), recipe_uri('high')), (('requestedUri',), recipe_uri('low')),
                 (('tier',), 'high'), (('intentSha256',), '0' * 64),
                 (('semanticSha256',), '0' * 64), (('modulesSha256',), '0' * 64),
                 (('outputSha256',), '0' * 64),
                 (('domains', 0, 'id'), 'architecture'),
                 (('domains', 2, 'contentSha256'), '0' * 64),
                 (('domains', 2, 'realization', 'maxChordError'), 0.25),
                 (('domains', 2, 'realization', 'retryReasons'), [1, 3]),
                 (('cpu', 'uniqueTriangles'), 9),
                 (('domains', 0, 'placementCertified'), False),
                 (('domains', 0, 'placementWorkItems'), 0)]
        for path, value in cases:
            with self.subTest(path=path):
                self.reject_facts(path, value)
        facts = facts_fixture()
        facts['domains'][0], facts['domains'][1] = facts['domains'][1], facts['domains'][0]
        facts['outputSha256'] = composition_digest(facts)
        with self.assertRaises(ValueError):
            validator.validate_facts(facts)

    def test_profile_budget_boundaries(self):
        for tier, (unique, expanded, textures, replay, living) in CAPS.items():
            facts = facts_fixture(tier)
            facts['domains'][0]['uniqueTriangles'] = unique - 6
            facts['domains'][0]['expandedTriangles'] = expanded - 12
            facts['cpu'].update(uniqueTriangles=unique, expandedTriangles=expanded,
                                uniquePreparedTextureBytes=textures)
            facts['native'].update(replayItems=replay, livingGroups=living,
                                   nativeTextureBytes=facts['native']['nativeTextureByteLimit'])
            validator.validate_facts(facts)
            for scope, field in (('cpu', 'uniqueTriangles'), ('cpu', 'expandedTriangles'),
                                 ('cpu', 'uniquePreparedTextureBytes'), ('native', 'replayItems'),
                                 ('native', 'livingGroups'), ('native', 'nativeTextureBytes'),
                                 ('native', 'replayItemLimit'), ('native', 'nativeTextureByteLimit')):
                bad = deepcopy(facts)
                bad[scope][field] += 1
                if field in ('uniqueTriangles', 'expandedTriangles'):
                    bad['domains'][0][field] += 1  # Keep aggregate equality; test the ceiling.
                with self.subTest(tier=tier, field=field), self.assertRaises(ValueError):
                    validator.validate_facts(bad)

    def test_invalid_fact_scalars_and_containers(self):
        for value in (None, [], 'facts', True):
            with self.subTest(root=value), self.assertRaises(ValueError):
                validator.validate_facts(value)
        for value in (True, '0.5', [], {}, float('nan'), float('inf'), -1, 10**1000):
            for path in (('domains', 0, 'clearanceLowerBound'),
                         ('domains', 2, 'realization', 'maxChordError'),
                         ('domains', 2, 'realization', 'secondaryLeafFraction')):
                with self.subTest(path=path, kind=type(value).__name__):
                    self.reject_facts(path, value)
        for path, value in ((('cpu',), []), (('native',), []), (('domains',), {}),
                            (('domains', 2, 'realization'), []),
                            (('domains', 2, 'realization', 'retryReasons'), [True]),
                            (('domains', 2, 'realization', 'retryReasons'), [1, 2, 3, 5]),
                            (('cpu', 'uniqueTriangles'), True)):
            with self.subTest(path=path):
                self.reject_facts(path, value)

    def test_oversized_realization_rejects_as_value_error(self):
        self.reject_facts(('domains', 2, 'realization', 'maxChordError'), 10**1000)

    def test_capability_declaration_and_digest(self):
        manifest = capabilities()
        self.assertEqual(validator.validate_capabilities(manifest, recipe_uri()),
                         capability_digest(manifest))
        for name in MODULES:
            if name in ('world-biocyber', 'world-hangar', 'world-forest'):
                continue
            bad = deepcopy(manifest)
            bad['modules'][MODULES.index(name)]['available'] = False
            with self.subTest(disabled=name), self.assertRaises(ValueError):
                validator.validate_capabilities(bad, recipe_uri())
        bad = deepcopy(manifest)
        bad['modules'][MODULES.index('botany')]['available'] = False
        no_botany = recipe_uri().replace('density=1', 'density=0')
        self.assertEqual(validator.validate_capabilities(bad, no_botany), capability_digest(bad))
        for path, value in ((('modules', 0, 'version'), True),
                            (('modules', 0, 'available'), 1),
                            (('modules', 0, 'id'), 'worlds'), (('modules',), [])):
            bad = deepcopy(manifest)
            replace_at(bad, path, value)
            with self.subTest(path=path), self.assertRaises(ValueError):
                validator.validate_capabilities(bad, recipe_uri())

    def test_valid_full_capture_and_workload_windows(self):
        for windows in (1, 2, 5):
            profile, done, request = capture_fixture()
            request['profileWindows'] = windows
            done['steps'] = windows * 1080 + 120
            done['room03b2Capture']['completedStep'] = done['steps'] - 80
            validator.validate_capture(profile, done, request)
        sample = capture_fixture()[1]['room03b2Capture']
        self.assertNotEqual(sample['presentationTimeSeconds'], sample['windUniformTimeSeconds'])

    def test_full_capture_identity_mutations(self):
        cases = [(('room03b2Capture', 'outputSha256'), '0' * 64),
                 (('room03b2Capture', 'effectiveUri'), recipe_uri('high')),
                 (('room03b2Capture', 'qualityGeneration'), 8),
                 (('room03b2Capture', 'completedStep'), 1119),
                 (('room03b2Capture', 'windUniformTimeSeconds'), 1234.0),
                 (('room03b2Capture', 'clock'), 'source-elapsed'),
                 (('sourceStepHz',), 90), (('steps',), 1201),
                 (('scene', 'recipe', 'floor'), 'legacy-floor')]
        for path, value in cases:
            profile, done, request = capture_fixture()
            replace_at(done, path, value)
            with self.subTest(path=path), self.assertRaises(ValueError):
                validator.validate_capture(profile, done, request)
        profile, done, request = capture_fixture()
        request['room03b2Recipe']['requestedUri'] = recipe_uri('med')
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)

    def test_profile_generation_requires_integer(self):
        profile, done, request = capture_fixture()
        profile['metadata']['qualityGeneration'] = 7.0
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)
        done['room03b2Capture']['qualityGeneration'] = 1
        profile['metadata']['qualityGeneration'] = True
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)

    def test_oversized_capture_time_rejects_as_value_error(self):
        profile, done, request = capture_fixture()
        done['room03b2Capture']['presentationTimeSeconds'] = 10**1000
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)

    def test_capture_numeric_types_and_ranges(self):
        for key in ('presentationTimeSeconds', 'windUniformTimeSeconds'):
            for value in (True, '1', [], {}, None, -1, float('nan'), float('inf'), 10**1000):
                profile, done, request = capture_fixture()
                done['room03b2Capture'][key] = value
                with self.subTest(key=key, kind=type(value).__name__), self.assertRaises(ValueError):
                    validator.validate_capture(profile, done, request)

    def test_capture_and_request_container_rejection(self):
        for index in range(3):
            for value in (None, [], 'invalid', True):
                args = list(capture_fixture())
                args[index] = value
                with self.subTest(argument=index, value=value), self.assertRaises(ValueError):
                    validator.validate_capture(*args)
        profile, done, request = capture_fixture()
        request = {'room': 'room01'}
        with self.assertRaises(ValueError):
            validator.validate_capture(profile, done, request)


class FixedProc2BRequestContract(unittest.TestCase):
    """Request admission must finish before package IO assumes recipe shape."""

    def cases(self):
        for variant, uri in validator.ROOM03B_URIS.items():
            yield ('room03b', 'room03bRecipe', validator.ROOM03B_SCHEMA, uri,
                   validator.validate_room03b_request, variant)
        yield ('room04b1', 'room04b1Recipe', validator.ROOM04B1_SCHEMA,
               validator.ROOM04B1_URI, validator.validate_room04b1_request, None)
        yield ('room04b3', 'room04b3Recipe', validator.ROOM04B3_SCHEMA,
               validator.ROOM04B3_URI, validator.validate_room04b3_request, None)

    def request(self, case):
        room, field, schema, uri, _, _ = case
        return {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': room,
                field: {'schema': schema, 'requestedUri': uri},
                'captureRenderInputsSchema': 'captured-render-inputs-v1',
                'profileWindows': 1, 'graphicsDetail': 'high',
                'eyeResolution': 'panel', 'eyeScale': 'native',
                'sceneScale': 'native', 'room01sRenderRecipe': 'direct4'}

    def mutations(self, request, field):
        for key in ('schema', field, 'captureRenderInputsSchema'):
            bad = deepcopy(request)
            del bad[key]
            yield 'missing-' + key, bad
        for value in (None, [], 'recipe', True):
            yield 'recipe-' + repr(value), {**request, field: value}
        for key, value in (('schema', 'wrong'), ('extra', 1)):
            bad = deepcopy(request)
            bad[field][key] = value
            yield 'recipe-key-' + key, bad
        for key in ('schema', 'requestedUri'):
            bad = deepcopy(request)
            del bad[field][key]
            yield 'missing-recipe-' + key, bad
        for value in (None, [], {}, True, '', request[field]['requestedUri'] + '&seed=42'):
            bad = deepcopy(request)
            bad[field]['requestedUri'] = value
            yield 'uri-' + repr(value), bad
        for key, value in (
                ('schema', 'mdojoxr.questAutomationRequest.v3'),
                ('captureRenderInputsSchema', 'wrong'), ('graphicsDetail', 'low'),
                ('eyeResolution', 'recommended'), ('eyeScale', '0.75'),
                ('sceneScale', '0.5'), ('room01sRenderRecipe', 'direct2'),
                ('room01sContent', 'lean'), ('room01sGeometry', 'shell-v1')):
            yield key, {**request, key: value}
        for other in ('room02sRecipe', 'room03aRecipe', 'room03mRecipe',
                      'room03xRecipe', 'room03x2Recipe', 'room03s2Recipe',
                      'room04x1Recipe', 'room04a1Recipe', 'room03bRecipe',
                      'room03b2Recipe', 'room04b1Recipe', 'room04b2Recipe',
                      'room04b3Recipe'):
            if other != field:
                yield 'conflict-' + other, {**request, other: {}}

    def setUp(self):
        import check_quest_automated_test as automation
        self.automation = automation
        parent = ROOT / 'build/audit/fixed-proc2b-request-contract'
        parent.mkdir(parents=True, exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        apk = b'offline request fixture; not a deployable APK'
        self.sha = hashlib.sha256(apk).hexdigest()
        (self.root / 'candidate.apk').write_bytes(apk)
        (self.root / 'apk.sha256').write_text(self.sha + '  candidate.apk\n')
        (self.root / 'eye-scale.txt').write_text('native\n')
        # A request contract must never escape into a native subprocess.
        self.enterContext(patch('subprocess.Popen', side_effect=AssertionError('native launch')))

    def bind(self, request):
        token = 'a' * 32
        return {**request, 'runToken': token, 'outputDirectory': 'automation/' + token,
                'apkSha256': self.sha}

    def test_all_accepted_requests_pass_direct_and_shared_admission(self):
        for case in self.cases():
            request = self.bind(self.request(case))
            with self.subTest(room=case[0], variant=case[-1]):
                case[4](request)
                self.automation.validate_request(self.root, request)

    def test_malformed_requests_reject_before_package_reader(self):
        for case in self.cases():
            request = self.bind(self.request(case))
            for name, bad in self.mutations(request, case[1]):
                with self.subTest(room=case[0], variant=case[-1], mutation=name):
                    with self.assertRaises(ValueError):
                        case[4](bad)
                    with self.assertRaises(ValueError):
                        self.automation.validate_request(self.root, bad)
                    (self.root / 'request.json').write_text(json.dumps(bad))
                    with patch.object(self.automation, 'packaged_content') as reader:
                        with self.assertRaises(ValueError):
                            self.automation.preflight_runtime_package(self.root)
                        reader.assert_not_called()

    def test_valid_preflight_forwards_exact_selected_uri(self):
        for case in self.cases():
            request = self.bind(self.request(case))
            (self.root / 'request.json').write_text(json.dumps(request))
            with self.subTest(room=case[0], variant=case[-1]), \
                    patch.object(self.automation, 'packaged_content', return_value={}) as reader:
                self.automation.preflight_runtime_package(self.root)
                reader.assert_called_once_with(
                    self.root / 'candidate.apk', case[0], selected_geometry='imported',
                    generation_revision=None, proc2b_requested_uri=case[3], preflight=True)

    def test_writer_preserves_every_accepted_selection(self):
        for case in self.cases():
            path = self.root / 'request.json'
            path.unlink(missing_ok=True)
            with self.subTest(room=case[0], variant=case[-1]):
                self.automation.record_request(
                    self.root, 'high', 'native', run_token='a' * 32,
                    room=case[0], room03b_variant=case[-1])
                request = json.loads(path.read_text())
                self.assertEqual(request[case[1]], {'schema': case[2], 'requestedUri': case[3]})
                self.automation.validate_request(self.root, request)

    def test_unselected_and_existing_room03b2_contracts_are_preserved(self):
        for case in self.cases():
            case[4]({'room': 'room01'})
            with self.assertRaises(ValueError):
                case[4]({'room': 'room01', case[1]: {}})
            for bad in (None, [], True, 'request'):
                with self.subTest(room=case[0], container=bad), self.assertRaises(ValueError):
                    case[4](bad)
        validator.validate_request(capture_fixture()[2])



class Room05cQuestAutomationContract(unittest.TestCase):
    def setUp(self):
        from check_quest_automated_test import record_request
        self.record = record_request
        self.tmp = tempfile.TemporaryDirectory(dir=ROOT)
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        caps = capabilities()
        entries = {STYLE: b'{}', 'assets/procedural2B/capabilities.json': json.dumps(caps).encode(),
                   'shaders/basic.spv': b'shader'}
        identity = hashlib.sha256(''.join(k + '\n' + hashlib.sha256(v).hexdigest() + '\n'
                                   for k, v in sorted(entries.items())).encode()).hexdigest()
        entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + identity + '\n' +
                                   ''.join(k + '\n' for k in sorted(entries))).encode()
        apk = self.root / 'candidate.apk'
        with ZipFile(apk, 'w') as archive:
            for name, contents in entries.items():
                archive.writestr(PREFIX + name, contents)
        (self.root / 'apk.sha256').write_text(hashlib.sha256(apk.read_bytes()).hexdigest() + '  candidate.apk\n')
        (self.root / 'eye-scale.txt').write_text('native\n')

    def test_record_and_package_preflight(self):
        from check_quest_automated_test import preflight_runtime_package
        from quest_scene_identity import request_scene_selection
        self.record(self.root, room='room05c-flow', run_token='a' * 32)
        request = json.loads((self.root / 'request.json').read_text())
        self.assertEqual(request['room05cRecipe']['requestedUri'], validator.ROOM05C_MOBILE_URI)
        self.assertEqual(request_scene_selection(request), validator.ROOM05C_MOBILE_URI)
        self.assertEqual(request['room01sRenderRecipe'], 'direct4')
        preflight_runtime_package(self.root)
        with self.assertRaises(ValueError):
            selected_room_asset('room05c-flow')

    def test_explicit_recipe_is_exact_and_gated(self):
        from check_quest_automated_test import validate_request
        uri = validator.ROOM05C_URI.replace('seed=42', 'seed=43')
        self.record(self.root, room='room05c-flow', room05c_recipe=uri, run_token='a' * 32)
        request = json.loads((self.root / 'request.json').read_text())
        self.assertEqual(request['room05cRecipe']['requestedUri'], uri)
        for bad in ('procedural2B://room05c', uri.replace('&tier=high', ''),
                    uri + '&seed=4', uri.replace('seed=43', 'seed=043')):
            changed = deepcopy(request); changed['room05cRecipe']['requestedUri'] = bad
            with self.subTest(uri=bad), self.assertRaises(ValueError):
                validate_request(self.root, changed)
        changed = deepcopy(request); changed['room'] = 'room03b2'
        with self.assertRaises(ValueError): validate_request(self.root, changed)
        changed = deepcopy(request); changed['room03b2Recipe'] = {'schema': validator.SCHEMA, 'requestedUri': validator.URI}
        with self.assertRaises(ValueError): validate_request(self.root, changed)
        with self.assertRaises(ValueError):
            self.record(self.root, room='room05c', run_token='a' * 32)

    def test_native_scene_and_capture_are_independent(self):
        from quest_scene_identity import request_scene_selection, validate_native_scene
        self.record(self.root, room='room05c-flow', run_token='a' * 32)
        request = json.loads((self.root / 'request.json').read_text())
        uri = request['room05cRecipe']['requestedUri']
        facts = facts_fixture('med', sky=False)
        facts['uri'] = facts['requestedUri'] = uri
        facts['intentSha256'] = hashlib.sha256(uri.encode()).hexdigest()
        insert = deepcopy(facts['domains'][2])
        insert.update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['domains'].append(insert)
        for aggregate, key in (('uniqueTriangles', 'uniqueTriangles'), ('expandedTriangles', 'expandedTriangles'), ('uniquePreparedTextureBytes', 'textureBytes')):
            facts['cpu'][aggregate] += insert[key]
        facts['outputSha256'] = composition_digest(facts)
        scene = {'room': 'room05c', 'recipe': {'schema': validator.ROOM05C_SCHEMA, 'uri': uri,
                 'requestedUri': uri, 'tier': 'med', 'floor': 'owned-procedural2b2-court-v1'},
                 'adoption': {'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05c',
                 'requestedProceduralUri': uri, 'procedural2b': facts}}
        profile = {'metadata': {'qualityGeneration': 7, 'roomState': 'procedural-requested', 'scene': scene}}
        done = {'scene': deepcopy(scene), 'steps': 1200, 'sourceStepHz': 72, 'room03b2Capture': {
            'schema': 'mdojoxr.room03b2.capture.v1', 'clock': 'renderer-monotonic-f64-wind-f32-v1',
            'outputSha256': facts['outputSha256'], 'effectiveUri': uri, 'qualityGeneration': 7,
            'completedStep': 1120, 'presentationTimeSeconds': 1.0, 'windUniformTimeSeconds': 1.0}}
        validate_native_scene(profile['metadata'], done, request_scene_selection(request))
        validator.validate_capture(profile, done, request, family=validator.ROOM05C)
        changed = deepcopy(done); changed['room03b2Capture']['outputSha256'] = '0' * 64
        with self.assertRaises(ValueError): validator.validate_capture(profile, changed, request, family=validator.ROOM05C)
        changed = deepcopy(done); changed['scene']['room'] = 'room03b2'
        with self.assertRaises(ValueError): validate_native_scene(profile['metadata'], changed, request_scene_selection(request))
        changed = deepcopy(request); changed['room05cRecipe']['requestedUri'] = uri.replace('seed=42', 'seed=43')
        with self.assertRaises(ValueError): validator.validate_capture(profile, done, changed, family=validator.ROOM05C)

    def test_complete_offline_collection_and_readmission(self):
        import quest_automated_test_artifacts_contract as fixtures
        import collect_quest_profile_run as collector
        import check_quest_automated_test as automation
        from check_gfx_profile_evidence import admit
        from room04b1_evidence_contract import receipt_fixture, make_apk
        fixture = fixtures.AutomationArtifactsContract()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        root = fixture.prepare('high', 'native', room=validator.ROOM05C_FLOW,
                               eye_resolution='panel', room01s_render='direct4')
        old = json.loads((root / 'request.json').read_text())
        make_apk(root / 'candidate.apk', capabilities())
        (root / 'apk.sha256').write_text(hashlib.sha256((root / 'candidate.apk').read_bytes()).hexdigest() + '  candidate.apk\n')
        (root / 'request.json').unlink()
        self.record(root, 'high', 'native', old['runToken'], validator.ROOM05C_FLOW,
                    'native', 1, 'panel', 'direct4')
        source, sample, _ = receipt_fixture()
        uri = validator.ROOM05C_MOBILE_URI
        facts = facts_fixture('med', sky=False)
        facts['uri'] = facts['requestedUri'] = uri
        facts['intentSha256'] = hashlib.sha256(uri.encode()).hexdigest()
        insert = deepcopy(facts['domains'][2])
        insert.update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['domains'].append(insert)
        for aggregate, key in (('uniqueTriangles', 'uniqueTriangles'), ('expandedTriangles', 'expandedTriangles'), ('uniquePreparedTextureBytes', 'textureBytes')):
            facts['cpu'][aggregate] += insert[key]
        facts['outputSha256'] = composition_digest(facts)
        scene = {'room': 'room05c', 'recipe': {'schema': validator.ROOM05C_SCHEMA, 'uri': uri,
                 'requestedUri': uri, 'tier': 'med', 'floor': 'owned-procedural2b2-court-v1'},
                 'adoption': {'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05c',
                 'requestedProceduralUri': uri, 'procedural2b': facts}}
        profile = automation.load(root / 'gfx-profile.json')
        done = automation.load(root / 'completed.json')
        for key in ('renderCoverageSchema', 'renderedSamples', 'renderRecipeSchema', 'stageLayout'):
            profile[key] = source[key]
        for key in ('renderRecipe', 'imageFormation', 'syntheticView'):
            profile['identity'][key] = deepcopy(source['identity'][key])
        profile['metadata'].update(scene=deepcopy(scene), roomState='procedural-requested',
                                   presentationPlan=deepcopy(source['metadata']['presentationPlan']))
        done['scene'] = deepcopy(scene)
        done['room03b2Capture'] = deepcopy(sample['room03b2Capture'])
        done['room03b2Capture'].update(effectiveUri=uri, outputSha256=facts['outputSha256'],
                                       qualityGeneration=profile['metadata']['qualityGeneration'])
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
        self.assertEqual(result['run']['workload']['scene'], 'room05c')
        self.assertEqual(result['run']['observed']['metadata']['scene']['recipe']['requestedUri'], uri)

if __name__ == '__main__':
    unittest.main()
