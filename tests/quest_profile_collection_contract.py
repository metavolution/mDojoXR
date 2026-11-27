#!/usr/bin/env python3
"""Offline collection and comparison contracts; no APK/device acceptance claim."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch
from zipfile import ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import collect_quest_profile_run as collector
import check_quest_automated_test as validator
from check_gfx_profile_evidence import admit, compare, compare_room01s_recipes
import quest_automated_test_artifacts_contract as fixtures
from quest_operating_evidence import MAX_SNAPSHOT_BYTES, THERMAL_FILES
from quest_packaged_content import ROOM01S_SHELL


class QuestProfileCollectionContract(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.AutomationArtifactsContract()
        self.fixture.setUp()
        self.addCleanup(self.fixture.tearDown)

    def make_apk(self, root, room=b'GLB-fixture', broken_id=False, extra=False,
                 include_copy=True, include_shell=False):
        entries = {collector.ROOM: room, collector.STYLE: b'{"fixture":true}',
                   'shaders/mesh.vert.spv': b'SPIRV-fixture', 'assets/fonts/default.ttf': b'font-fixture'}
        if include_copy:
            entries[collector.ROOM01S] = b'independent-copy-GLB-fixture'
        if include_shell:
            entries[ROOM01S_SHELL] = b'complete-shell-GLB-fixture'
        content_id = hashlib.sha256(''.join(name + '\n' + hashlib.sha256(raw).hexdigest() + '\n'
            for name, raw in sorted(entries.items())).encode()).hexdigest()
        entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' +
            ('0' * 64 if broken_id else content_id) + '\n' +
            ''.join(name + '\n' for name in sorted(entries))).encode()
        if extra:
            entries['unlisted.bin'] = b'not declared'
        with ZipFile(root / 'candidate.apk', 'w') as archive:
            for name, raw in sorted(entries.items()):
                archive.writestr(ZipInfo(collector.PREFIX + name, (2026, 1, 1, 0, 0, 0)), raw)
        (root / 'apk.sha256').write_text(validator.digest(root / 'candidate.apk') + '  candidate.apk\n')
        (root / 'request.json').unlink()
        request = json.loads((root / 'original-request.json').read_text())
        validator.record_request(root, request['graphicsDetail'], request['eyeScale'], request['runToken'],
                                 request['room'], request.get('sceneScale', 'native'),
                                 request.get('profileWindows', 1), request.get('eyeResolution', 'recommended'),
                                 request.get('room01sRenderRecipe', 'auto'),
                                 request.get('room01sContent', 'reference'),
                                 request.get('room01sGeometry', 'imported'))

    def prepare(self, detail='high', scale='native', serial='QUEST-UNIT-A', selected_room='room01',
                budget=None, eye_resolution='recommended', render_recipe='auto',
                 material_assignments=False, thermal=False, room01s_content='reference',
                room01s_geometry='imported', current_geometry_fixture=False, **apk_options):
        root = self.fixture.prepare(detail, scale, room=selected_room, budget=budget,
                                    eye_resolution=eye_resolution, room01s_render=render_recipe,
                                    material_assignments=material_assignments,
                                    room01s_content=room01s_content, room01s_geometry=room01s_geometry,
                                    current_geometry_fixture=current_geometry_fixture)
        (root / 'original-request.json').write_bytes((root / 'request.json').read_bytes())
        apk_options.setdefault('include_shell', room01s_geometry == 'shell-v1')
        self.make_apk(root, **apk_options)
        (root / 'original-request.json').unlink()
        (root / 'device-serial.txt').write_text(serial + '\n')
        if thermal:
            (root / 'thermal-start.txt').write_bytes(b'before-launch raw observation\xff\n')
        collector.begin(root)
        if thermal:
            (root / 'thermal-end.txt').write_bytes(b'after-completion raw observation\xfe\n')
        collector.finish(root)
        self.fixture.mutate(root, 'completed.json', ['captureAfterProfileWindow'], True)
        validator.seal(root)
        validator.write_new(root / 'verified.json', validator.check(root))
        return root

    def test_thermal_observations_survive_actual_collection_and_admission(self):
        roots = [self.prepare(thermal=True), self.prepare('low', thermal=True)]
        admitted = []
        for root in roots:
            before = {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()}
            result = admit(collector.collect(root))
            admitted.append(result)
            self.assertTrue(result['baselineAdmitted'])
            collection = validator.load(root / 'collection.json')
            self.assertEqual(result['run']['operatingEvidence'], collection['operatingEvidence'])
            self.assertEqual(collection['operatingEvidence']['runToken'], collection['runToken'])
            self.assertEqual(collection['operatingEvidence']['deviceKey'], collection['deviceKey'])
            self.assertNotIn('operatingEvidence', result['run']['workload'])
            for name in THERMAL_FILES.values():
                self.assertEqual(validator.load(root / 'bindings.json')['files'][name],
                                 validator.digest(root / name))
            self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()})
        # Raw run-specific observations must not silently redefine existing policies.
        self.assertEqual(compare(*admitted), [])

    def test_historical_absence_stays_unknown_and_cannot_be_promoted(self):
        root = self.prepare()
        for name in THERMAL_FILES.values():
            (root / name).write_bytes(b'unbound historical side file')
        path = collector.collect(root)
        result = admit(path)
        self.assertTrue(result['baselineAdmitted'])
        self.assertNotIn('operatingEvidence', result['run'])
        self.assertFalse(set(THERMAL_FILES.values()) & validator.load(root / 'bindings.json')['files'].keys())
        run = result['run']
        run['operatingEvidence'] = None
        path.write_text(json.dumps(run))
        with self.assertRaisesRegex(ValueError, 'operating evidence disagrees'):
            admit(path)
        del run['automationEvidence']
        path.write_text(json.dumps(run))
        with self.assertRaisesRegex(ValueError, 'requires sealed automation'):
            admit(path)

    def test_thermal_begin_and_finish_require_bounded_phase_correct_files(self):
        for mutation in ('end-before-start', 'empty-start', 'oversize-start',
                         'changed-start', 'missing-start', 'missing-end', 'empty-end',
                         'oversize-end', 'unbound-late-pair'):
            with self.subTest(mutation=mutation):
                root = self.fixture.prepare()
                (root / 'device-serial.txt').write_text('QUEST-UNIT-A\n')
                if mutation == 'end-before-start':
                    (root / 'thermal-end.txt').write_bytes(b'premature')
                elif mutation != 'unbound-late-pair':
                    raw = (b'' if mutation == 'empty-start' else
                           b'x' * (MAX_SNAPSHOT_BYTES + 1) if mutation == 'oversize-start' else b'start')
                    (root / 'thermal-start.txt').write_bytes(raw)
                if mutation in ('end-before-start', 'empty-start', 'oversize-start'):
                    with self.assertRaises(ValueError):
                        collector.begin(root)
                    self.assertFalse((root / 'collection-start.json').exists())
                else:
                    collector.begin(root)
                    if mutation == 'changed-start':
                        (root / 'thermal-start.txt').write_bytes(b'changed')
                    if mutation == 'missing-start':
                        (root / 'thermal-start.txt').unlink()
                    if mutation == 'unbound-late-pair':
                        (root / 'thermal-start.txt').write_bytes(b'too late')
                    if mutation != 'missing-end':
                        raw = (b'' if mutation == 'empty-end' else
                               b'x' * (MAX_SNAPSHOT_BYTES + 1) if mutation == 'oversize-end' else b'end')
                        (root / 'thermal-end.txt').write_bytes(raw)
                    with self.assertRaises(ValueError):
                        collector.finish(root)
                    self.assertFalse((root / 'collection.json').exists())
                self.assertFalse((root / 'benchmark').exists())

    def test_snapshot_byte_limit_is_inclusive(self):
        root = self.fixture.prepare()
        (root / 'device-serial.txt').write_text('QUEST-UNIT-A\n')
        for name in THERMAL_FILES.values():
            if name == 'thermal-end.txt':
                collector.begin(root)
            (root / name).write_bytes(b'x' * MAX_SNAPSHOT_BYTES)
        collector.finish(root)
        validator.seal(root)
        self.assertTrue(validator.check(root)['freshRunAdmitted'])

    def test_thermal_mutation_after_sealing_blocks_collection(self):
        for name in THERMAL_FILES.values():
            with self.subTest(name=name):
                root = self.prepare(thermal=True)
                (root / name).write_bytes(b'replaced after sealing')
                with self.assertRaisesRegex(ValueError, 'thermal snapshot identity'):
                    collector.collect(root)
                self.assertFalse((root / 'benchmark').exists())

    def test_thermal_mutation_during_preparation_rolls_back(self):
        root = self.prepare(thermal=True)
        original = collector.packaged_content
        def change_after_read(*args, **kwargs):
            payloads = original(*args, **kwargs)
            (root / 'thermal-end.txt').write_bytes(b'late replacement')
            return payloads
        with patch.object(collector, 'packaged_content', side_effect=change_after_read):
            with self.assertRaisesRegex(ValueError, 'thermal snapshot identity'):
                collector.collect(root)
        self.assertFalse((root / 'benchmark').exists())
        self.assertFalse(list(root.glob('.benchmark-*')))

    def test_generic_admission_rechecks_thermal_bytes_and_exact_projection(self):
        for mutation in ('missing-projection', 'changed-projection', 'changed-file', 'dropped-binding'):
            with self.subTest(mutation=mutation):
                root = self.prepare(thermal=True)
                path = collector.collect(root)
                run = validator.load(path)
                if mutation == 'missing-projection':
                    del run['operatingEvidence']
                elif mutation == 'changed-projection':
                    run['operatingEvidence']['deviceKey'] = 'adb-serial:OTHER-UNIT'
                elif mutation == 'changed-file':
                    (root / 'thermal-end.txt').write_bytes(b'changed after collection')
                else:
                    bindings = validator.load(root / 'bindings.json')
                    del bindings['files']['thermal-start.txt']
                    self.fixture.write(root, 'bindings.json', bindings)
                    verification = validator.load(root / 'verified.json')
                    verification.update(bindings=bindings, bindingsSha256=validator.digest(root / 'bindings.json'))
                    self.fixture.write(root, 'verified.json', verification)
                    for role, name in (('bindings', 'bindings.json'), ('verification', 'verified.json')):
                        run['automationEvidence'][role]['sha256'] = validator.digest(root / name)
                path.write_text(json.dumps(run))
                with self.assertRaises(ValueError):
                    admit(path)

    def test_generic_admission_rejects_hash_consistent_malformed_thermal_claim(self):
        for mutation in ('path', 'identity', 'phases', 'bytes'):
            with self.subTest(mutation=mutation):
                root = self.prepare(thermal=True)
                path = collector.collect(root)
                collection = validator.load(root / 'collection.json')
                evidence = collection['operatingEvidence']
                if mutation == 'path':
                    evidence['snapshots']['beforeLaunch']['path'] = '../thermal-start.txt'
                elif mutation == 'identity':
                    evidence['runToken'] = 'b' * 32
                elif mutation == 'phases':
                    del evidence['snapshots']['afterCompletion']
                else:
                    evidence['snapshots']['beforeLaunch']['bytes'] = True
                self.fixture.write(root, 'collection.json', collection)
                # Forge consistent outer hashes/verification flags deliberately;
                # generic admission must independently validate semantic claims.
                bindings = validator.load(root / 'bindings.json')
                bindings['files']['collection.json'] = validator.digest(root / 'collection.json')
                self.fixture.write(root, 'bindings.json', bindings)
                verification = validator.load(root / 'verified.json')
                verification.update(bindings=bindings, bindingsSha256=validator.digest(root / 'bindings.json'))
                self.fixture.write(root, 'verified.json', verification)
                run = validator.load(path)
                run['operatingEvidence'] = evidence
                for role, name in (('collection', 'collection.json'), ('bindings', 'bindings.json'),
                                   ('verification', 'verified.json')):
                    run['automationEvidence'][role]['sha256'] = validator.digest(root / name)
                path.write_text(json.dumps(run))
                with self.assertRaisesRegex(ValueError, 'operating evidence|thermal snapshot'):
                    admit(path)

    def test_same_apk_high_low_are_admissible_and_comparable(self):
        high, low = self.prepare(), self.prepare('low')
        a_path, b_path = collector.collect(high), collector.collect(low)
        a, b = admit(a_path), admit(b_path)
        self.assertTrue(a['baselineAdmitted'] and b['baselineAdmitted'])
        self.assertEqual(compare(a, b), [])
        self.assertNotEqual(a['runId'], b['runId'])
        self.assertEqual(a['contentIdentities'], b['contentIdentities'])
        self.assertEqual(a['run']['workload']['deviceKey'], 'adb-serial:QUEST-UNIT-A')
        self.assertEqual(a['run']['schema'], 'mdojoxr.gfx-profile-run.v1')
        self.assertEqual(a_path.parent.joinpath('room01-complete.glb').read_bytes(), b'GLB-fixture')

    def test_sealed_assignment_pair_reaches_v6_and_rejects_resealed_permutations(self):
        from room01s_recipe_comparison import ASSIGNMENT_POLICY
        control_root = self.prepare(selected_room='room01s', eye_resolution='panel',
                                    render_recipe='composite-fxaa', material_assignments=True)
        direct_root = self.prepare(selected_room='room01s', eye_resolution='panel',
                                   render_recipe='direct2', material_assignments=True)
        control = admit(collector.collect(control_root))
        direct = admit(collector.collect(direct_root))
        result = compare_room01s_recipes(control, direct, policy=ASSIGNMENT_POLICY)
        self.assertTrue(result['admitted'], result['reasons'])
        self.assertIsNotNone(result['wholeFrame'])
        self.assertEqual(control['run']['binary']['sha256'], direct['run']['binary']['sha256'])
        self.assertEqual(control['run']['workload']['captureRenderInputsSchema'], 'captured-render-inputs-v1')
        self.assertIn('materialTextureAssignments', result['recipes'][0])
        import quest_benchmark_loop as matrix
        summary = matrix.summarize(direct_root, 1000 / 72, comparison_policy=ASSIGNMENT_POLICY)
        self.assertTrue(summary['recipeEligibility']['eligible'])
        self.assertEqual(summary['recipeEligibility']['facts']['materialTextureAssignments'],
                         result['recipes'][1]['materialTextureAssignments'])

        # A valid re-seal is deliberately insufficient to qualify a changed
        # assignment as the same treatment. Keep its histogram exactly equal.
        # Collector refuses replacement output; remove only this test-owned
        # published fixture directory before deliberately publishing a new run.
        import shutil
        shutil.rmtree(direct_root / 'benchmark')
        for name in ('gfx-profile.json', 'completed.json'):
            doc = validator.load(direct_root / name)
            scene = doc['metadata']['scene'] if name == 'gfx-profile.json' else doc['scene']
            row = scene['adoption']['materialTextureAssignments']['room']['materials'][0]
            row[0], row[3] = row[3], row[0]
            self.fixture.write(direct_root, name, doc)
        (direct_root / 'bindings.json').unlink()
        validator.seal(direct_root)
        (direct_root / 'verified.json').unlink()
        validator.write_new(direct_root / 'verified.json', validator.check(direct_root))
        changed = admit(collector.collect(direct_root))
        self.assertTrue(changed['baselineAdmitted'])
        self.assertEqual(control['profile']['metadata']['scene']['adoption']['textureSampling'],
                         changed['profile']['metadata']['scene']['adoption']['textureSampling'])
        rejected = compare_room01s_recipes(control, changed, policy=ASSIGNMENT_POLICY)
        self.assertFalse(rejected['admitted'])
        self.assertEqual(rejected['reasons'], ['recipe-shared-material-assignments-differ'])

    def test_scaled_runs_are_inspectable_but_not_matched_pairs(self):
        native = admit(collector.collect(self.prepare()))
        for token in ('0.75', '0.5'):
            scaled = admit(collector.collect(self.prepare(scale=token)))
            self.assertTrue(scaled['baselineAdmitted'])
            self.assertIn('xr-requestedLinearScale-differs', compare(native, scaled))

    def test_room01s_collects_own_packaged_bytes_and_cannot_compare_as_original(self):
        original = admit(collector.collect(self.prepare()))
        path = collector.collect(self.prepare(selected_room='room01s'))
        copied = admit(path)
        self.assertTrue(copied['baselineAdmitted'])
        content = next(item for item in copied['run']['content'] if item['role'] == 'room')
        self.assertEqual(content['path'], 'room01s-complete.glb')
        self.assertEqual((path.parent / content['path']).read_bytes(), b'independent-copy-GLB-fixture')
        self.assertIn('external-workload-differs', compare(original, copied))
        self.assertNotEqual(original['run']['workload']['sceneRecipeSha256'],
                            copied['run']['workload']['sceneRecipeSha256'])
        self.assertEqual(copied['profile']['metadata']['scene']['adoption']['effectiveRoom'], 'room01s')

    def test_missing_packaged_room01s_does_not_collect_original_as_copy(self):
        root = self.prepare(selected_room='room01s', include_copy=False)
        with self.assertRaisesRegex(ValueError, 'empty packaged room/style/shader evidence'):
            collector.collect(root)
        self.assertFalse((root / 'benchmark').exists())

    def test_astra_collects_procedural_recipe_and_separates_scenes(self):
        room01 = admit(collector.collect(self.prepare()))
        astra_path = collector.collect(self.prepare(selected_room='forest-astra'))
        astra = admit(astra_path)
        self.assertTrue(astra['baselineAdmitted'])
        self.assertIn('external-workload-differs', compare(room01, astra))
        recipe = json.loads(astra_path.parent.joinpath('scene-recipe.json').read_text())
        self.assertEqual(recipe, {})  # Identity remains in native scene, not the synthetic descriptor.
        self.assertEqual(astra['profile']['metadata']['scene']['recipe']['budget']['maxGrassClusters'], 270)
        content = next(x for x in astra['run']['content'] if x['role']=='room')
        self.assertEqual(content['path'], 'scene-recipe.json')
        changed = admit(collector.collect(self.prepare(selected_room='forest-astra', budget={'maxGrassClusters': 300})))
        self.assertIn('external-workload-differs', compare(astra, changed))
        self.assertEqual(astra['contentIdentities'], changed['contentIdentities'])
        self.assertNotEqual(astra['run']['workload']['sceneRecipeSha256'],
                            changed['run']['workload']['sceneRecipeSha256'])

    def test_collected_scene_cannot_be_relabelled_or_replace_recipe_with_glb(self):
        for replace_content in (False, True):
            path = collector.collect(self.prepare(selected_room='forest-astra'))
            run = json.loads(path.read_text())
            if replace_content:
                room = next(x for x in run['content'] if x['role']=='room')
                replacement = path.parent / 'room01-complete.glb'
                replacement.write_bytes(b'GLB-fixture')
                room.update(path=replacement.name, sha256=validator.digest(replacement))
            else:
                run['workload']['scene'] = 'room01'
            path.write_text(json.dumps(run))
            with self.assertRaisesRegex(ValueError, 'scene identity|packaged-content'):
                admit(path, require_packaged_content=True)

    def test_different_device_and_content_cannot_compare(self):
        a = admit(collector.collect(self.prepare()))
        other_device = admit(collector.collect(self.prepare(serial='QUEST-UNIT-B')))
        self.assertIn('external-workload-differs', compare(a, other_device))
        changed_room = admit(collector.collect(self.prepare(room=b'different-room')))
        self.assertIn('content-differs', compare(a, changed_room))
        self.assertIn('binary-change-needs-explicit-variants', compare(a, changed_room))

    def test_invalid_packaged_content_never_commits_output(self):
        for options in ({'broken_id': True}, {'extra': True}):
            with self.subTest(options=options):
                root = self.prepare(**options)
                with self.assertRaisesRegex(ValueError, 'manifest|content ID'):
                    collector.collect(root)
                self.assertFalse((root / 'benchmark').exists())
                self.assertFalse(list(root.glob('.benchmark-*')))

    def test_duplicate_runtime_entries_reject(self):
        root = self.prepare()
        import warnings
        with warnings.catch_warnings():
            warnings.simplefilter('ignore', UserWarning)
            with ZipFile(root / 'candidate.apk', 'a') as archive:
                archive.writestr(collector.PREFIX + collector.ROOM, b'duplicate')
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            collector.packaged_content(root / 'candidate.apk')

    def test_missing_capture_exclusion_is_not_inferred_from_step(self):
        for value in (None, False, 1):
            root = self.prepare()
            # A correctly re-sealed receipt still cannot substitute a step
            # number, missing value or truthy number for native exclusion.
            self.fixture.mutate(root, 'completed.json', ['captureAfterProfileWindow'], value)
            (root / 'bindings.json').unlink()
            validator.seal(root)
            (root / 'verified.json').unlink()
            validator.write_new(root / 'verified.json', validator.check(root))
            with self.assertRaisesRegex(ValueError, 'capture exclusion'):
                collector.collect(root)
            self.assertFalse((root / 'benchmark').exists())

    def test_serial_and_collection_interval_validation(self):
        for serial in ('', 'unknown', '192.168.3.68:5555'):
            root = self.fixture.prepare()
            (root / 'device-serial.txt').write_text(serial)
            with self.assertRaisesRegex(ValueError, 'physical ADB serial'):
                collector.begin(root)
        root = self.prepare()
        facts = json.loads((root / 'collection.json').read_text())
        facts['endedAt'] = facts['startedAt']
        self.fixture.write(root, 'collection.json', facts)
        (root / 'bindings.json').unlink()
        validator.seal(root)
        (root / 'verified.json').unlink()
        validator.write_new(root / 'verified.json', validator.check(root))
        with self.assertRaisesRegex(ValueError, 'launch interval'):
            collector.collect(root)
        self.assertFalse((root / 'benchmark').exists())

    def test_unsealed_collection_and_stale_verification_reject(self):
        root = self.prepare()
        self.fixture.mutate(root, 'verified.json', ['freshRunAdmitted'], False)
        with self.assertRaisesRegex(ValueError, 'verified output'):
            collector.collect(root)
        root = self.prepare()
        doc = json.loads((root / 'bindings.json').read_text())
        del doc['files']['collection.json']
        self.fixture.write(root, 'bindings.json', doc)
        validator.write_new(root / 'new-verification.json', validator.check(root))
        with self.assertRaisesRegex(ValueError, 'not sealed'):
            collector.collect(root)

    def test_late_mutation_rolls_back_private_preparation(self):
        root = self.prepare()
        original = collector.packaged_content
        def change_after_read(*args, **kwargs):
            payloads = original(*args, **kwargs)
            self.fixture.mutate(root, 'completed.json', ['score'], 5)
            return payloads
        with patch.object(collector, 'packaged_content', side_effect=change_after_read):
            with self.assertRaises(ValueError):
                collector.collect(root)
        self.assertFalse((root / 'benchmark').exists())
        self.assertFalse(list(root.glob('.benchmark-*')))

    def test_all_optional_automation_references_remain_bound(self):
        for role in ('collection', 'bindings', 'verification', 'completion', 'capture',
                     'deviceSerial', 'request', 'apkChecksum', 'scaleRequest'):
            with self.subTest(role=role):
                path = collector.collect(self.prepare())
                run = json.loads(path.read_text())
                source = (path.parent / run['automationEvidence'][role]['path']).resolve()
                source.write_bytes(source.read_bytes() + b'changed')
                with self.assertRaisesRegex(ValueError, 'identity mismatch'):
                    admit(path)

    def test_run_declarations_cannot_diverge_from_bound_collection(self):
        for section, key, value in ((None, 'runId', 'different-run'),
                                    (None, 'startedAt', '2026-01-01T00:00:00Z'),
                                    ('workload', 'deviceKey', 'adb-serial:OTHER-UNIT'),
                                    ('workload', 'captureDuringWindow', True)):
            path = collector.collect(self.prepare())
            run = json.loads(path.read_text())
            (run if section is None else run[section])[key] = value
            path.write_text(json.dumps(run))
            with self.assertRaises(ValueError):
                admit(path)

    def test_cli_preserves_inputs_and_refuses_existing_output(self):
        root = self.prepare()
        before = {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()}
        command = [sys.executable, str(ROOT / 'tools/collect_quest_profile_run.py'), str(root)]
        run = subprocess.run(command, text=True, capture_output=True, timeout=10)
        self.assertEqual(run.returncode, 0, run.stderr)
        path = Path(run.stdout.strip())
        self.assertTrue(admit(path)['baselineAdmitted'])
        saved = path.read_bytes()
        self.assertEqual(subprocess.run(command, capture_output=True, timeout=10).returncode, 2)
        self.assertEqual(path.read_bytes(), saved)
        self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()})

    def test_packaged_path_admission_matches_native(self):
        for name in ('assets/with\\backslash', 'C:/drive', 'assets/control\tbyte',
                     'assets/del\x7fbyte', 'assets/a//b', 'assets/./a', 'assets/../a',
                     'assets/' + 'x' * collector.RUNTIME_PATH_MAX_BYTES):
            with self.subTest(name=name):
                root = self.prepare()
                with ZipFile(root / 'candidate.apk', 'a') as archive:
                    archive.writestr(collector.PREFIX + name, b'fixture')
                with self.assertRaisesRegex(ValueError, 'invalid runtime APK path'):
                    collector.packaged_content(root / 'candidate.apk')

    def test_oversized_manifest_rejects_before_archive_read(self):
        root = self.prepare()
        with ZipFile(root / 'candidate.apk') as archive:
            entries = {info.filename: archive.read(info) for info in archive.infolist()}
        entries[collector.PREFIX + 'manifest.txt'] = b'x' * (collector.MANIFEST_MAX_BYTES + 1)
        with ZipFile(root / 'candidate.apk', 'w') as archive:
            for name, raw in entries.items():
                archive.writestr(name, raw)
        with patch.object(ZipFile, 'read', side_effect=AssertionError('manifest read before admission')):
            with self.assertRaisesRegex(ValueError, 'text bounds'):
                collector.packaged_content(root / 'candidate.apk')

    def test_collection_cannot_claim_another_launch_after_resealing(self):
        root = self.prepare()
        self.fixture.mutate(root, 'collection.json', ['runToken'], 'b' * 32)
        (root / 'bindings.json').unlink()
        with self.assertRaisesRegex(ValueError, 'collection launch token'):
            validator.seal(root)
        self.assertFalse((root / 'bindings.json').exists())
        self.assertFalse((root / 'benchmark').exists())

    def test_admitted_run_retains_native_launch_and_capture_agreement(self):
        path = collector.collect(self.prepare())
        run = json.loads(path.read_text())
        root = path.parent.parent
        done = json.loads((root / 'completed.json').read_text())
        request = json.loads((root / 'request.json').read_text())
        self.assertEqual(done['runToken'], request['runToken'])
        self.assertEqual(run['observed']['metadata']['automationRunToken'], request['runToken'])
        # Reseal every external hash coherently; generic run admission must still
        # check semantic native agreement rather than trust the verification flag.
        done['runToken'] = 'b' * 32
        (root / 'completed.json').write_text(json.dumps(done))
        bindings = json.loads((root / 'bindings.json').read_text())
        bindings['files']['completed.json'] = validator.digest(root / 'completed.json')
        (root / 'bindings.json').write_text(json.dumps(bindings))
        verification = json.loads((root / 'verified.json').read_text())
        verification['bindings'] = bindings
        verification['bindingsSha256'] = validator.digest(root / 'bindings.json')
        (root / 'verified.json').write_text(json.dumps(verification))
        for role, name in (('completion', 'completed.json'), ('bindings', 'bindings.json'), ('verification', 'verified.json')):
            run['automationEvidence'][role]['sha256'] = validator.digest(root / name)
        path.write_text(json.dumps(run))
        with self.assertRaisesRegex(ValueError, 'launch correlation'):
            admit(path)

    def test_historical_automation_run_is_inspectable_not_correlated_baseline(self):
        path = collector.collect(self.prepare())
        root = path.parent.parent
        run = json.loads(path.read_text())
        request = json.loads((root / 'request.json').read_text())
        request['schema'] = 'mdojoxr.questAutomationRequest.v1'
        for key in ('runToken', 'outputDirectory'):
            del request[key]
        self.fixture.write(root, 'request.json', request)
        done = json.loads((root / 'completed.json').read_text())
        done['schema'] = 'mdojoxr.questAutomatedTest.v1'
        for key in ('runToken', 'outputDirectory', 'captureSha256'):
            del done[key]
        self.fixture.write(root, 'completed.json', done)
        profile = json.loads((root / 'gfx-profile.json').read_text())
        for key in ('automationRunToken', 'automationOutputDirectory'):
            del profile['metadata'][key]
        self.fixture.write(root, 'gfx-profile.json', profile)
        collection = json.loads((root / 'collection.json').read_text())
        del collection['runToken']
        self.fixture.write(root, 'collection.json', collection)
        bindings = {'schema': 'mdojoxr.questAutomationBindings.v1',
                    'files': validator.member_digests(root, True)}
        self.fixture.write(root, 'bindings.json', bindings)
        verification = json.loads((root / 'verified.json').read_text())
        for key in ('launchCorrelated', 'runToken'):
            del verification[key]
        verification.update(request=request, bindings=bindings,
                            bindingsSha256=validator.digest(root / 'bindings.json'))
        self.fixture.write(root, 'verified.json', verification)
        for role, ref in run['automationEvidence'].items():
            ref['sha256'] = validator.digest(path.parent / ref['path'])
        for ref in (run['receipt'], run['roomEvidence']):
            ref['sha256'] = validator.digest(root / 'gfx-profile.json')
        run['observed'] = {'identity': profile['identity'], 'metadata': profile['metadata']}
        path.write_text(json.dumps(run))
        result = admit(path)
        self.assertTrue(result['valid'])
        self.assertFalse(result['baselineAdmitted'])
        self.assertIn('automation-launch-uncorrelated', result['reasons'])

    def test_removing_automation_bindings_cannot_promote_synthetic_baseline(self):
        path = collector.collect(self.prepare())
        run = json.loads(path.read_text())
        del run['automationEvidence']
        path.write_text(json.dumps(run))
        result = admit(path)
        self.assertTrue(result['valid'])
        self.assertFalse(result['baselineAdmitted'])
        self.assertIn('automation-launch-uncorrelated', result['reasons'])


class RuntimeManifestAdmissionContract(unittest.TestCase):
    def header(self, content_id='a' * 64):
        return ('mdojoxr-runtime-v1\nid ' + content_id + '\n').encode()

    def test_valid_line_endings_and_paths(self):
        raw = self.header() + b'assets/room with spaces.glb\nshaders/mesh.vert.spv\n'
        expected = ('a' * 64, ['assets/room with spaces.glb', 'shaders/mesh.vert.spv'])
        for text in (raw, raw[:-1], raw.replace(b'\n', b'\r\n')):
            self.assertEqual(collector.parse_runtime_manifest(text), expected)
        self.assertTrue(collector.runtime_file_path_admitted('assets/\u00e9.glb'))

    def test_malformed_identity_inventory_and_controls_reject(self):
        bad = [b'', self.header(), self.header() + b'\n', self.header() + b'a\n\n',
               self.header() + b'b\na\n', self.header() + b'a\na\n', self.header() + b'a\r']
        bad += [self.header(value) + b'a\n' for value in
                ('', '../other', '/other', 'a' * 63, 'a' * 65, 'A' * 64, 'g' * 64)]
        bad += [self.header() + name + b'\n' for name in
                (b'/a', b'\\a', b'C:/a', b'a\\b', b'a//b', b'a/', b'.', b'..',
                 b'./a', b'../a', b'a/./b', b'a/../b', b'a\tb', b'a\rb', b'a\vb',
                 b'a\fb', b'a\x7f', b'a\0b')]
        for text in bad:
            with self.subTest(text=text[:100]):
                with self.assertRaises(ValueError):
                    collector.parse_runtime_manifest(text)

    def test_inclusive_byte_path_and_inventory_limits(self):
        paths = [f'f{i:04}' for i in range(collector.RUNTIME_MAX_FILES)]
        exact_count = self.header() + ('\n'.join(paths) + '\n').encode()
        self.assertEqual(len(collector.parse_runtime_manifest(exact_count)[1]), collector.RUNTIME_MAX_FILES)
        with self.assertRaises(ValueError):
            collector.parse_runtime_manifest(exact_count + b'f4096\n')
        self.assertTrue(collector.runtime_file_path_admitted('x' * collector.RUNTIME_PATH_MAX_BYTES))
        self.assertFalse(collector.runtime_file_path_admitted('x' * (collector.RUNTIME_PATH_MAX_BYTES + 1)))
        # Limits apply to encoded bytes, not Unicode character count.
        self.assertFalse(collector.runtime_file_path_admitted('\u00e9' * 513))
        paths = [f'f{i:04}' + 'x' * 1017 for i in range(1024)]
        used = len(self.header()) + sum(len(path) + 1 for path in paths)
        for i in range(collector.MANIFEST_MAX_BYTES - used):
            paths[i] += 'x'
        exact_bytes = self.header() + ('\n'.join(paths) + '\n').encode()
        self.assertEqual(len(exact_bytes), collector.MANIFEST_MAX_BYTES)
        self.assertEqual(len(collector.parse_runtime_manifest(exact_bytes)[1]), 1024)
        with self.assertRaises(ValueError):
            collector.parse_runtime_manifest(exact_bytes + b'x')


class Room03mSelectedPackageContract(unittest.TestCase):
    """Exercise selected recipe binding with sealed synthetic evidence, not a device."""

    def setUp(self):
        self.fixture = fixtures.AutomationArtifactsContract()
        self.fixture.setUp()
        self.addCleanup(self.fixture.tearDown)

    def test_request_writer_selects_exact_uri_and_preserves_omitted_default(self):
        from quest_room03m import (URI, PANEL_STUDY_URI, PANEL_STUDY_V2_URI, CADENCE_URIS, STREAM_URIS,
                                  COUNTERFLOW_URIS, recipe_for_uri)

        def record(name, **kwargs):
            root = self.fixture.base / name
            root.mkdir()
            (root / 'candidate.apk').write_bytes(b'fixture')
            (root / 'apk.sha256').write_text(validator.digest(root / 'candidate.apk') + '  candidate.apk\n')
            (root / 'eye-scale.txt').write_text('native\n')
            validator.record_request(root, room='room03m', run_token='a' * 32, **kwargs)
            return (root / 'request.json').read_bytes()

        default = record('default')
        self.assertEqual(default, record('explicit-default', room03m_recipe=URI))
        uris = list(dict.fromkeys([*CADENCE_URIS.values(), *STREAM_URIS.values(),
                                   *COUNTERFLOW_URIS.values(), PANEL_STUDY_URI, PANEL_STUDY_V2_URI]))
        for index, uri in enumerate(uris):
            with self.subTest(uri=uri):
                request = json.loads(record('variant-' + str(index), room03m_recipe=uri))
                self.assertEqual(request['room03mRecipe'], recipe_for_uri(uri))

        for index, (room, uri) in enumerate((('room01', URI), ('room03m', ''),
                                             ('room03m', URI + '?cadence=9'),
                                             ('room03m', URI + '?cadence=2&cadence=3'))):
            root = self.fixture.base / ('invalid-' + str(index))
            root.mkdir()
            (root / 'candidate.apk').write_bytes(b'fixture')
            with self.subTest(room=room, uri=uri), self.assertRaises(ValueError):
                validator.record_request(root, room=room, room03m_recipe=uri)
            self.assertFalse((root / 'request.json').exists())

    def prepare(self, cadence=1, *, follow_stream=False, column_flow='uniform', panel_uri=None):
        from proc2a_rooms_identity_contract import f32, make_manifest, room03m_fixture
        from material_texture_assignments_contract import recipe_snapshot
        from quest_room03m import recipe_for_cadence, recipe_for_uri, recipe_digest_for_uri

        root = self.fixture.prepare(room='room03m', eye_resolution='panel',
                                    room01s_render='direct4')
        entries = {
            collector.ROOM: b'fixture-room', collector.STYLE: b'{"fixture":true}',
            'shaders/mesh.vert.spv': b'spirv-fixture',
            'shaders/mesh_opaque_unlit_textured.vert.spv': b'vertex-fixture',
            'shaders/mesh_opaque_unlit_textured.frag.spv': b'fragment-fixture',
            'assets/fonts/default.ttf': b'font-fixture',
            'assets/procedural2A/capabilities.json': json.dumps(make_manifest()).encode(),
        }
        content_id = hashlib.sha256(''.join(name + '\n' + hashlib.sha256(raw).hexdigest() + '\n'
            for name, raw in sorted(entries.items())).encode()).hexdigest()
        entries['manifest.txt'] = ('mdojoxr-runtime-v1\nid ' + content_id + '\n' +
            ''.join(name + '\n' for name in sorted(entries))).encode()
        with ZipFile(root / 'candidate.apk', 'w') as archive:
            for name, raw in sorted(entries.items()):
                archive.writestr(collector.PREFIX + name, raw)
        apk_hash = validator.digest(root / 'candidate.apk')
        (root / 'apk.sha256').write_text(apk_hash + '  candidate.apk\n')
        request = validator.load(root / 'request.json')
        request.update(apkSha256=apk_hash,
                       room03mRecipe=(recipe_for_uri(panel_uri) if panel_uri else
                           recipe_for_cadence(cadence, follow_stream=follow_stream, column_flow=column_flow)))
        self.fixture.write(root, 'request.json', request)
        scene = room03m_fixture(cadence, follow_stream=follow_stream, column_flow=column_flow)
        if panel_uri:
            scene['recipe'] = recipe_for_uri(panel_uri)
            scene['adoption']['requestedProceduralUri'] = panel_uri
            scene['adoption']['procedural2a']['recipeSha256'] = recipe_digest_for_uri(panel_uri)
        profile = validator.load(root / 'gfx-profile.json')
        render = recipe_snapshot('fixture', 'direct4')['profile']
        for key in ('renderCoverageSchema', 'renderedSamples', 'renderRecipeSchema', 'stageLayout'):
            profile[key] = render[key]
        for key in ('renderRecipe', 'imageFormation', 'syntheticView'):
            profile['identity'][key] = render['identity'][key]
        profile['metadata']['presentationPlan'] = render['metadata']['presentationPlan']
        profile['metadata'].update(scene=scene, roomState='procedural-requested')
        self.fixture.write(root, 'gfx-profile.json', profile)
        done = validator.load(root / 'completed.json')
        facts = scene['adoption']['procedural2a']
        seconds = f32((1120 - 1) / 72.0)
        numerator, denominator = seconds.as_integer_ratio()
        done.update(scene=scene, profileWindows=1, captureAfterProfileWindow=True,
                    room03mAnimationCapture={
                        'schema': 'mdojoxr.room03m.animationCapture.v1',
                        'clock': 'source-elapsed-render-f32-v1', 'completedStep': 1120,
                        'presentationTimeSeconds': seconds, 'outputSha256': facts['outputSha256'],
                        'animationSha256': facts['animationSha256'], 'codeFrameCount': 24,
                        'framesPerSecond': 12, 'frameIndex': numerator * 12 // denominator % 24})
        self.fixture.write(root, 'completed.json', done)
        (root / 'device-serial.txt').write_text('QUEST-UNIT-A\n')
        collector.begin(root)
        collector.finish(root)
        validator.seal(root)
        validator.write_new(root / 'verified.json', validator.check(root))
        return root

    def test_all_selected_variants_bind_default_and_explicit_admission(self):
        import check_gfx_profile_evidence as evidence
        from quest_room03m import recipe_for_cadence

        for follow_stream in (False, True):
            for cadence in (1, 2, 3, 4):
                with self.subTest(cadence=cadence, follow_stream=follow_stream):
                    root = self.prepare(cadence, follow_stream=follow_stream)
                    path = collector.collect(root)
                    selected = recipe_for_cadence(cadence, follow_stream=follow_stream)
                    self.assertEqual(validator.load(path.parent / 'scene-recipe.json'), selected)
                    with patch.object(evidence, 'validate_selected_package',
                                      wraps=evidence.validate_selected_package) as check:
                        result = admit(path)
                        self.assertEqual(check.call_count, 1)
                    self.assertTrue(result['baselineAdmitted'], result['reasons'])
                    with patch.object(evidence, 'validate_selected_package',
                                      wraps=evidence.validate_selected_package) as check:
                        self.assertTrue(admit(path, require_packaged_content=True)['baselineAdmitted'])
                        self.assertEqual(check.call_count, 1)

    def test_counterflow_selected_variants_bind_default_admission(self):
        from quest_room03m import recipe_for_cadence
        for flow in ('alternating', 'seeded'):
            with self.subTest(flow=flow):
                root = self.prepare(follow_stream=True, column_flow=flow)
                path = collector.collect(root)
                selected = recipe_for_cadence(follow_stream=True, column_flow=flow)
                result = admit(path)
                self.assertTrue(result['baselineAdmitted'], result['reasons'])
                self.assertEqual(validator.load(path.parent / 'scene-recipe.json'), selected)
                self.assertEqual(result['run']['observed']['metadata']['scene']['recipe'], selected)

    def test_panel_study_candidates_bind_selected_package_and_evidence(self):
        from quest_room03m import PANEL_STUDY_URI, PANEL_STUDY_V2_URI, recipe_for_uri
        for uri in (PANEL_STUDY_URI, PANEL_STUDY_V2_URI):
            with self.subTest(uri=uri):
                root = self.prepare(follow_stream=True, panel_uri=uri)
                path = collector.collect(root)
                selected = recipe_for_uri(uri)
                self.assertEqual(validator.load(path.parent / 'scene-recipe.json'), selected)
                result = admit(path, require_packaged_content=True)
                self.assertTrue(result['baselineAdmitted'], result['reasons'])
                self.assertEqual(result['run']['observed']['metadata']['scene']['recipe'], selected)

    def test_consistent_local_rehash_cannot_replace_selected_descriptor(self):
        import contextlib
        import io
        import check_gfx_profile_evidence as evidence
        from quest_room03m import recipe_for_cadence

        root = self.prepare(2, follow_stream=True)
        path = collector.collect(root)
        descriptor = path.parent / 'scene-recipe.json'
        run = validator.load(path)
        for replacement in ({'substituted': True}, recipe_for_cadence(),
                            recipe_for_cadence(3, follow_stream=True)):
            with self.subTest(replacement=replacement):
                descriptor.write_text(json.dumps(replacement, sort_keys=True) + '\n')
                next(item for item in run['content'] if item['role'] == 'room')['sha256'] = validator.digest(descriptor)
                path.write_text(json.dumps(run))
                with self.assertRaisesRegex(ValueError, 'packaged-content disagrees'):
                    admit(path)
        stderr = io.StringIO()
        with patch.object(sys, 'argv', ['check_gfx_profile_evidence.py', str(path)]), \
             contextlib.redirect_stderr(stderr), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(evidence.main(), 2)
        self.assertIn('packaged-content disagrees', stderr.getvalue())

    def test_mismatch_and_missing_evidence_are_not_admitted(self):
        root = self.prepare()
        path = collector.collect(root)
        originals = {name: (root / name).read_bytes()
                     for name in ('request.json', 'gfx-profile.json', 'candidate.apk')}
        original_run = path.read_bytes()
        for mutation in ('workload-relabel', 'missing-automation', 'request', 'native-module', 'apk'):
            with self.subTest(mutation=mutation):
                for name, content in originals.items():
                    (root / name).write_bytes(content)
                run = json.loads(original_run)
                if mutation == 'workload-relabel':
                    run['workload']['scene'] = 'room01'
                elif mutation == 'missing-automation':
                    del run['automationEvidence']
                elif mutation == 'request':
                    request = validator.load(root / 'request.json')
                    request['room03mRecipe']['uri'] += '?cadence=2'
                    self.fixture.write(root, 'request.json', request)
                    run['automationEvidence']['request']['sha256'] = validator.digest(root / 'request.json')
                elif mutation == 'native-module':
                    profile = validator.load(root / 'gfx-profile.json')
                    profile['metadata']['scene']['adoption']['procedural2a']['modulesSha256'] = 'a' * 64
                    self.fixture.write(root, 'gfx-profile.json', profile)
                    run['observed']['metadata'] = profile['metadata']
                    for role in ('receipt', 'roomEvidence'):
                        run[role]['sha256'] = validator.digest(root / 'gfx-profile.json')
                else:
                    (root / 'candidate.apk').write_bytes(b'changed APK')
                path.write_text(json.dumps(run))
                if mutation == 'missing-automation':
                    result = admit(path)
                    self.assertFalse(result['baselineAdmitted'])
                    self.assertIn('room03m-selected-package-unverified', result['reasons'])
                else:
                    with self.assertRaises(ValueError):
                        admit(path)

    def test_invalid_package_in_staging_cannot_publish_destination(self):
        root = self.prepare()
        original = collector.packaged_content
        def substitute(*args, **kwargs):
            payloads = original(*args, **kwargs)
            payloads['scene-recipe.json'] = b'{"substituted":true}\n'
            return payloads
        with patch.object(collector, 'packaged_content', side_effect=substitute):
            with self.assertRaisesRegex(ValueError, 'packaged-content disagrees'):
                collector.collect(root)
        self.assertFalse((root / 'benchmark').exists())
        self.assertFalse(list(root.glob('.benchmark-*')))

    def test_default_descriptor_and_invalid_uri_before_apk_read(self):
        from quest_packaged_content import packaged_content
        from quest_room03m import URI
        root = self.prepare()
        default = packaged_content(root / 'candidate.apk', 'room03m', preflight=True)
        explicit = packaged_content(root / 'candidate.apk', 'room03m', preflight=True,
                                    room03m_requested_uri=URI)
        self.assertEqual(default['scene-recipe.json'], explicit['scene-recipe.json'])
        with patch('quest_packaged_content.ZipFile', side_effect=AssertionError('opened APK')):
            with self.assertRaisesRegex(ValueError, 'invalid recipe identity'):
                packaged_content(root / 'candidate.apk', 'room03m', preflight=True,
                                 room03m_requested_uri=URI + '?cadence=9')


if __name__ == '__main__':
    unittest.main()
