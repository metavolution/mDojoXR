#!/usr/bin/env python3
"""Offline geometry-policy contracts; no file/package or device acceptance claim."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from material_texture_assignments_contract import recipe_snapshot
from check_gfx_profile_evidence import compare, compare_room01s_geometry, compare_room01s_recipes
from gfx_texture_content import SCHEMA as CONTENT_SCHEMA
from quest_scene_identity import path_fingerprint
from room01s_geometry_comparison import POLICY, FADE_POLICY, project_geometry_pair
import room01s_geometry_matrix as matrix
from room01s_visual_recipe import LEAN_SCHEMA, SHELL_SCHEMA


def geometry_snapshot(run_id, *, shell=False, target_revision=2, content_revision=8):
    # Reuse admitted-value fixtures. Sealed package admission belongs to S2.
    item = recipe_snapshot(run_id, 'direct2')
    item['packagedContentAdmitted'] = True
    item['contentIdentities'].update(shaders='c' * 64, saber='d' * 64)
    metadata = item['profile']['metadata']
    metadata['verifiedStyleTextureBytes'] = 0
    source = 'room01s-shell-v1.glb' if shell else 'room01s-complete.glb'
    metadata['roomPathFingerprint'] = path_fingerprint('assets/gltf/' + source)
    stamp = metadata['room01sVisualRecipe']
    stamp['schema'] = SHELL_SCHEMA if shell else LEAN_SCHEMA
    visual = stamp['recipe']
    visual.update(fusedHexGlow=False, ledBars=not shell, targetGlowRevision=target_revision,
                  saberGlowRevision=2, floorGuideCount=4, floorUnlit=True)
    workload = item['run']['workload']
    adoption = metadata['scene']['adoption']
    if shell:
        visual['geometry'] = dict(selection='shell-v1', revision=1, meshCount=12,
            vertexCount=2072, triangleCount=1036, materialCount=5,
            preparedGeometrySha256='e' * 64, ownsFloor=True, ownsFixtures=True)
        workload.update(room01sGeometry='shell-v1', room01sGeometryRevision=1,
                        preparedGeometrySha256='e' * 64)
        adoption['effectiveRoom'] = 'room01s-shell-v1'
        for key in ('textureSampling', 'materialTextureAssignments', 'textureContent'):
            adoption.pop(key, None)
        item['contentIdentities']['room'] = 'f' * 64
    else:
        visual.update(content='lean', contentRevision=content_revision, roomMaterialCount=5,
                      spatialPartitionRevision=1, spatialPartitionMeshCount=3,
                      spatialPartitionChunkCount=47)
        workload.update(room01sContent='lean', room01sContentRevision=content_revision)
        adoption['textureContent'] = {'schema': CONTENT_SCHEMA}
        for scope, materials in (('room', 8), ('deck', 1)):
            adoption['textureSampling'][scope] = dict(state='empty', textureSlots=0, entries=[])
            adoption['materialTextureAssignments'][scope] = dict(state='known', textureSlots=0,
                materialSlots=materials, textures=[], materials=[[-1] * 18 for _ in range(materials)])
            adoption['textureContent'][scope] = dict(state='known', textureSlots=0, textures=[])
    return item


class GeometryComparisonContract(unittest.TestCase):
    def setUp(self):
        self.control = geometry_snapshot('control')
        self.candidate = geometry_snapshot('candidate', shell=True)

    def test_distinct_paths_admit_without_mutating_original_evidence(self):
        before = deepcopy((self.control, self.candidate))
        strict = compare(self.control, self.candidate)
        self.assertIn('metadata-roomPathFingerprint-differs', strict)
        self.assertIn('content-differs', strict)
        result = compare_room01s_geometry(self.control, self.candidate)
        self.assertTrue(result['admitted'], result['reasons'])
        self.assertIsNotNone(result.get('wholeFrame'), result.get('analysisReasons'))
        self.assertEqual(result['strictReasons'], strict)
        fingerprints = [item['profile']['metadata']['roomPathFingerprint'] for item in before]
        self.assertNotEqual(*fingerprints)
        self.assertEqual([facts['roomPathFingerprint'] for facts in result['geometries']], fingerprints)
        self.assertEqual((self.control, self.candidate), before)
        # A consumer changing a returned fact cannot change the input evidence.
        result['geometries'][0]['visualRecipe']['authoringRevision'] = 99
        self.assertEqual((self.control, self.candidate), before)

    def test_pinned_policy_versions_admit_only_their_own_complete_facts(self):
        cases = ((POLICY, 8, 2), (FADE_POLICY, 10, 4))
        for policy, content_revision, target_revision in cases:
            with self.subTest(policy=policy):
                control = geometry_snapshot('control', content_revision=content_revision,
                                            target_revision=target_revision)
                candidate = geometry_snapshot('candidate', shell=True,
                                              target_revision=target_revision)
                before = deepcopy((control, candidate))
                result = compare_room01s_geometry(control, candidate, policy=policy)
                self.assertTrue(result['admitted'], result['reasons'])
                self.assertIsNotNone(result.get('wholeFrame'), result.get('analysisReasons'))
                self.assertEqual(result['policy'], policy)
                self.assertIn(f'imported-Lean{content_revision}/shell1', result['limits'])
                self.assertTrue(any(f'imported Lean{content_revision}' in description
                                    for description in result['permittedDifferences']))
                self.assertEqual((control, candidate), before)
                result['geometries'][0]['visualRecipe']['targetGlowRevision'] = 99
                self.assertEqual((control, candidate), before)
                other = FADE_POLICY if policy == POLICY else POLICY
                rejected = compare_room01s_geometry(control, candidate, policy=other)
                self.assertFalse(rejected['admitted'])
                self.assertTrue(rejected['reasons'])
                from room01s_recipe_comparison import POLICIES
                for recipe_policy in POLICIES:
                    with self.subTest(recipe_policy=recipe_policy):
                        self.assertFalse(compare_room01s_recipes(
                            control, candidate, policy=recipe_policy)['admitted'])

    def test_v2_rejects_mixed_revisions_and_unshared_evidence(self):
        control = geometry_snapshot('control', content_revision=10, target_revision=4)
        candidate = geometry_snapshot('candidate', shell=True, target_revision=4)
        mutations = (
            ('control', ('profile', 'metadata', 'room01sVisualRecipe', 'recipe', 'targetGlowRevision'), 2),
            ('candidate', ('profile', 'metadata', 'room01sVisualRecipe', 'recipe', 'targetGlowRevision'), 2),
            ('control', ('profile', 'metadata', 'room01sVisualRecipe', 'recipe', 'contentRevision'), 8),
            ('candidate', ('profile', 'metadata', 'room01sVisualRecipe', 'recipe', 'saberGlowRevision'), 1),
            ('candidate', ('run', 'binary', 'sha256'), '9' * 64),
            ('candidate', ('packagedContentAdmitted',), False),
            ('candidate', ('profile', 'identity', 'renderRecipe', 'presentation', 'samples'), 4),
            ('candidate', ('profile', 'metadata', 'deviceId'), 99),
        )
        for role, keys, value in mutations:
            with self.subTest(role=role, keys=keys):
                changed_control, changed_candidate = deepcopy((control, candidate))
                target = changed_control if role == 'control' else changed_candidate
                for key in keys[:-1]:
                    target = target[key]
                target[keys[-1]] = value
                result = compare_room01s_geometry(changed_control, changed_candidate,
                                                 policy=FADE_POLICY)
                self.assertFalse(result['admitted'])
                self.assertTrue(result['reasons'])

        wrong_control = geometry_snapshot('control', content_revision=8, target_revision=4)
        rejected = compare_room01s_geometry(wrong_control, candidate, policy=FADE_POLICY)
        self.assertFalse(rejected['admitted'])
        self.assertIn('geometry-requires-complete-imported-lean10', rejected['reasons'])
    def test_undeclared_differences_still_reject(self):
        mutations = [
            (('run', 'binary', 'sha256'), '9' * 64),
            (('contentIdentities', 'shaders'), '9' * 64),
            (('contentIdentities', 'saber'), '9' * 64),
            (('profile', 'metadata', 'deviceId'), 99),
            (('profile', 'identity', 'sceneExtent', 'width'), 1024),
            (('profile', 'identity', 'renderRecipe', 'presentation', 'samples'), 4),
            (('profile', 'identity', 'imageFormation', 'exposureScale'), 1.25),
            (('profile', 'identity', 'syntheticView', 'generator', 'headHeightM'), 1.7),
        ]
        for keys, value in mutations:
            with self.subTest(keys=keys):
                candidate = deepcopy(self.candidate)
                target = candidate
                for key in keys[:-1]:
                    target = target[key]
                target[keys[-1]] = value
                result = compare_room01s_geometry(self.control, candidate)
                self.assertFalse(result['admitted'])
                self.assertTrue(result['reasons'])

    def test_package_and_role_admission_precede_projection(self):
        for key in ('baselineAdmitted', 'packagedContentAdmitted'):
            candidate = deepcopy(self.candidate)
            candidate[key] = False
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'package-bound-baseline'):
                project_geometry_pair(self.control, candidate)
        swapped = compare_room01s_geometry(self.candidate, self.control)
        self.assertFalse(swapped['admitted'])

    def test_legacy_recipe_policies_still_reject_geometry_treatment(self):
        from room01s_recipe_comparison import POLICIES
        for policy in POLICIES:
            with self.subTest(policy=policy):
                result = compare_room01s_recipes(self.control, self.candidate, policy=policy)
                self.assertFalse(result['admitted'])

    def test_same_role_path_drift_still_fails_existing_cohort_anchor(self):
        # Only the admitted row-reader seam is stubbed: exercise the real pair
        # comparator and anchoring, without broadening into S3 sealed-file tests.
        anchor = (deepcopy(self.control), deepcopy(self.candidate))
        for changed_role in (None, 'imported', 'shell-v1'):
            with self.subTest(changed_role=changed_role):
                evidence = {'imported': deepcopy(self.control), 'shell-v1': deepcopy(self.candidate)}
                rows = []
                for sequence, role in ((3, 'shell-v1'), (4, 'imported')):
                    item = evidence[role]
                    item['runId'] += '-repeat2'
                    if changed_role == role:
                        item['profile']['metadata']['roomPathFingerprint'] += 1
                    rows.append(dict(run='build/geometry-policy-fixture/' + role, repeat=2,
                        sequence=sequence, benchmarkSha256='b' * 64,
                        apkSha256=item['run']['binary']['sha256'],
                        geometryEligibility=dict(policy=POLICY, eligible=True, facts=dict(geometry=role)),
                        room01sGeometry=role, runControl=dict(status='complete', cleanup='stopped')))
                by_path = {str((ROOT / row['run']).resolve()): row for row in rows}
                def read_row(run, budget_ms, *, geometry_comparison):
                    self.assertTrue(geometry_comparison)
                    row = by_path[str(run.resolve())]
                    return deepcopy(row), evidence[row['room01sGeometry']]
                with patch.object(matrix, 'read_matrix_row', side_effect=read_row):
                    pair, _ = matrix.collect_geometry_pair(rows, root=ROOT, repeat=2,
                        budget_ms=1000 / 72, pinned_sha=self.control['run']['binary']['sha256'],
                        anchor=anchor)
                self.assertTrue(pair['admitted'], pair['reasons'])
                expected = ([] if changed_role is None else
                    ['geometry-cohort-' + changed_role + '-metadata-roomPathFingerprint-differs'])
                self.assertEqual(pair['cohortReasons'], expected)


if __name__ == '__main__':
    unittest.main()
