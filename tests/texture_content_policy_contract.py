#!/usr/bin/env python3
"""Offline content admission contracts; no native upload or pixel claims."""
from contextlib import redirect_stdout
from copy import deepcopy
import io
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import check_gfx_profile_evidence as evidence
import material_texture_assignments_contract as fixtures
from gfx_texture_content import SCHEMA, validate_content, validate_scene_texture_content
from quest_scene_identity import scene_identity_digest, validate_native_scene
from room01s_pair_analysis import analyze_recipe_pairs
from room01s_recipe_comparison import (ASSIGNMENT_POLICY, CONTENT_POLICY, CURRENT_POLICY,
    FILTERING_POLICY, POLICY, comparison_limits, project_pair_for_policy,
    recipe_facts_for_policy)


def content_row(digest='a'):
    return {'sha256': digest * 64, 'byteCount': 4, 'width': 1, 'height': 1,
            'mipLevels': 1, 'format': 37, 'role': 0, 'sourceDecodeSucceeded': True}


def scene_fixture():
    scene = fixtures.scene_fixture()
    scene['adoption']['textureContent'] = {
        'schema': SCHEMA,
        'room': {'state': 'known', 'textureSlots': 3,
                 'textures': [content_row(), content_row('b'), content_row()]},
        'deck': {'state': 'known', 'textureSlots': 0, 'textures': []}}
    return scene


def recipe_snapshot(run_id, recipe):
    admitted = fixtures.recipe_snapshot(run_id, recipe)
    admitted['profile']['metadata']['scene'] = scene_fixture()
    return admitted


def pair():
    return (recipe_snapshot('control', 'composite-fxaa'),
            recipe_snapshot('candidate', 'direct2'))


class TextureContentPolicyContract(unittest.TestCase):
    def test_flow_room_and_deck_facts_keep_all_existing_scope_checks(self):
        for room in ('room05b', 'room05c'):
            scene = scene_fixture()
            scene['room'] = room
            with self.subTest(room=room):
                validate_scene_texture_content(scene)
                broken = deepcopy(scene)
                broken['adoption']['textureSampling']['room']['textureSlots'] += 1
                with self.assertRaises(ValueError):
                    validate_scene_texture_content(broken)
                broken = deepcopy(scene)
                del broken['adoption']['materialTextureAssignments']['deck']
                with self.assertRaises(ValueError):
                    validate_scene_texture_content(broken)
                broken = deepcopy(scene)
                broken['adoption']['textureContent']['room']['textures'][0]['byteCount'] += 1
                with self.assertRaises(ValueError):
                    validate_scene_texture_content(broken)

    def test_optional_facts_preserve_aliases_empty_history_and_fallback(self):
        scene = scene_fixture()
        saved = deepcopy(scene)
        facts = validate_scene_texture_content(scene)
        self.assertEqual(facts['room']['textures'][0], facts['room']['textures'][2])
        self.assertEqual(facts['deck']['textures'], [])
        self.assertEqual(scene, saved)
        facts['room']['textures'][0]['sourceDecodeSucceeded'] = False
        validate_scene_texture_content(scene)  # Fallback remains descriptive, not malformed.
        for scope in ('room', 'deck'):
            unknown = deepcopy(scene)
            unknown['adoption']['textureContent'][scope].update(state='unknown', textures=[])
            self.assertEqual(validate_scene_texture_content(unknown)[scope]['state'], 'unknown')
        del scene['adoption']['textureContent']
        self.assertIsNone(validate_scene_texture_content(scene))

    def test_packed_shapes_cover_all_payload_formats(self):
        # Fixed expected sizes include non-square, non-block-aligned mip chains.
        for fmt, width, height, levels, size in (
                (37, 1, 1, 1, 4), (43, 1, 1, 1, 4),
                (141, 7, 5, 3, 96), (145, 7, 5, 3, 96), (146, 7, 5, 3, 96),
                (155, 7, 5, 3, 96), (157, 7, 5, 3, 96), (158, 7, 5, 3, 96),
                (165, 13, 7, 4, 144), (166, 13, 7, 4, 144)):
            with self.subTest(format=fmt):
                row = content_row()
                row.update(format=fmt, width=width, height=height, mipLevels=levels, byteCount=size)
                summary = {'state': 'known', 'textureSlots': 1, 'textures': [row]}
                assignments = {'state': 'known', 'textureSlots': 1,
                               'textures': [{'format': fmt, 'mipLevels': levels}]}
                validate_content(summary, assignments)
                row['byteCount'] += 1
                with self.assertRaisesRegex(ValueError, 'packed mip byte count'):
                    validate_content(summary, assignments)

    def test_malformed_content_rejects_before_policy_projection(self):
        mutations = [
            (('state',), True), (('textureSlots',), True), (('textureSlots',), 4),
            (('textures',), []), (('textures', 0, 'sha256'), 'A' * 64),
            (('textures', 0, 'sha256'), 'z' * 64),
            (('textures', 0, 'byteCount'), True), (('textures', 0, 'byteCount'), 5),
            (('textures', 0, 'byteCount'), 1 << 64),
            (('textures', 0, 'width'), 0), (('textures', 0, 'width'), 1 << 32),
            (('textures', 0, 'height'), True), (('textures', 0, 'mipLevels'), 2),
            (('textures', 0, 'format'), 97), (('textures', 0, 'role'), 5),
            (('textures', 0, 'sourceDecodeSucceeded'), 1)]
        for path, value in mutations:
            with self.subTest(path=path, value=value):
                scene = scene_fixture()
                target = scene['adoption']['textureContent']['room']
                for key in path[:-1]:
                    target = target[key]
                target[path[-1]] = value
                with self.assertRaises(ValueError):
                    validate_scene_texture_content(scene)
        scene = scene_fixture()
        scene['adoption']['textureContent']['room']['textures'][0]['unexpected'] = 1
        with self.assertRaisesRegex(ValueError, 'row shape'):
            validate_scene_texture_content(scene)

    def test_scope_coverage_and_assignment_format_are_required(self):
        for mutation in ('schema', 'room', 'deck', 'assignments', 'format', 'partial-unknown'):
            with self.subTest(mutation=mutation):
                scene = scene_fixture()
                facts = scene['adoption']['textureContent']
                if mutation == 'schema': facts['schema'] = 'v999'
                if mutation == 'room': scene['room'] = 'forest-astra'
                if mutation == 'deck': del facts['deck']
                if mutation == 'assignments': del scene['adoption']['materialTextureAssignments']
                if mutation == 'format': facts['room']['textures'][0]['format'] = 43
                if mutation == 'partial-unknown': facts['room']['state'] = 'unknown'
                with self.assertRaises(ValueError):
                    validate_scene_texture_content(scene)

    def test_capacity_unknown_and_overflow_are_distinct(self):
        row = content_row()
        summary = {'state': 'known', 'textureSlots': 512, 'textures': [row] * 512}
        assignments = {'state': 'unknown', 'textureSlots': 512}
        validate_content(summary, assignments)
        summary['textureSlots'] = assignments['textureSlots'] = 513
        summary['textures'].append(row)
        with self.assertRaises(ValueError): validate_content(summary, assignments)
        summary.update(state='unknown', textures=[])
        validate_content(summary, assignments)  # Honest unknown counts may exceed snapshot capacity.
        row = content_row()
        row.update(width=0xffffffff, height=0xffffffff, mipLevels=32, byteCount=(1 << 64) - 1)
        with self.assertRaisesRegex(ValueError, 'packed mip byte count'):
            validate_content({'state': 'known', 'textureSlots': 1, 'textures': [row]},
                             {'state': 'unknown', 'textureSlots': 1})

    def test_v7_copies_single_run_and_pair_facts_without_normalizing_content(self):
        left, right = pair()
        before = deepcopy((left, right))
        single = recipe_facts_for_policy(left, CONTENT_POLICY)
        result = evidence.compare_room01s_recipes(left, right, policy=CONTENT_POLICY)
        self.assertTrue(result['admitted'], result['reasons'])
        self.assertEqual(result['wholeFrame']['schema'], 'mdojoxr.gfxWholeFramePair.v1')
        self.assertIn('CPU upload inputs', result['limits'])
        projections, _ = project_pair_for_policy(left, right, CONTENT_POLICY)
        self.assertEqual(projections[0]['profile']['metadata']['scene'],
                         before[0]['profile']['metadata']['scene'])
        single['textureContent']['room']['textures'][0]['sha256'] = 'c' * 64
        result['recipes'][0]['textureContent']['room']['textures'][0]['sha256'] = 'd' * 64
        self.assertEqual((left, right), before)
        self.assertEqual(result['recipes'][1]['textureContent'],
                         before[1]['profile']['metadata']['scene']['adoption']['textureContent'])

    def test_v7_accepts_known_empty_scopes(self):
        left, right = pair()
        for admitted in (left, right):
            adoption = admitted['profile']['metadata']['scene']['adoption']
            for field in ('textureContent', 'materialTextureAssignments', 'textureSampling'):
                adoption[field]['room'] = deepcopy(adoption[field]['deck'])
        self.assertTrue(evidence.compare_room01s_recipes(left, right, policy=CONTENT_POLICY)['admitted'])

    def test_absent_unknown_and_fallback_only_fail_the_new_prerequisite(self):
        for mutation in ('absent', 'room-unknown', 'deck-unknown', 'fallback'):
            with self.subTest(mutation=mutation):
                left, right = pair()
                for admitted in (left, right):
                    adoption = admitted['profile']['metadata']['scene']['adoption']
                    if mutation == 'absent': del adoption['textureContent']
                    elif mutation == 'fallback':
                        adoption['textureContent']['room']['textures'][0]['sourceDecodeSucceeded'] = False
                    else:
                        adoption['textureContent'][mutation.split('-')[0]].update(state='unknown', textures=[])
                for policy in (POLICY, FILTERING_POLICY, ASSIGNMENT_POLICY):
                    self.assertTrue(evidence.compare_room01s_recipes(left, right, policy=policy)['admitted'])
                result = evidence.compare_room01s_recipes(left, right, policy=CONTENT_POLICY)
                reason = ('recipe-requires-known-room-deck-texture-content' if mutation == 'absent' else
                          'recipe-requires-successful-room-deck-texture-decode' if mutation == 'fallback' else
                          'recipe-requires-complete-room-deck-texture-content')
                self.assertEqual(result['reasons'], [reason])
                with self.assertRaisesRegex(ValueError, reason):
                    recipe_facts_for_policy(left, CONTENT_POLICY)

    def test_v7_rejects_changed_bytes_and_logical_order(self):
        for mutation in ('digest', 'order'):
            left, right = pair()
            rows = right['profile']['metadata']['scene']['adoption']['textureContent']['room']['textures']
            if mutation == 'digest': rows[0]['sha256'] = 'c' * 64
            else: rows[0], rows[1] = rows[1], rows[0]
            with self.subTest(mutation=mutation):
                result = evidence.compare_room01s_recipes(left, right, policy=CONTENT_POLICY)
                self.assertEqual(result['reasons'], ['recipe-shared-texture-content-differs'])
                # Existing policies already compare supplied full-scene facts.
                self.assertFalse(evidence.compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)['admitted'])

    def test_v7_retains_existing_admission_capture_assignment_and_device_gates(self):
        for mutation in ('not-admitted', 'capture', 'apk', 'render-fallback', 'assignment',
                         'sampling', 'device', 'workload'):
            left, right = pair()
            profile = right['profile']
            adoption = profile['metadata']['scene']['adoption']
            if mutation == 'not-admitted': right['baselineAdmitted'] = False
            if mutation == 'capture': del right['run']['workload']['captureRenderInputsSchema']
            if mutation == 'apk': right['run']['binary']['sha256'] = 'd' * 64
            if mutation == 'render-fallback': profile['identity']['renderRecipe']['presentation']['downgraded'] = True
            if mutation == 'assignment': adoption['materialTextureAssignments']['room']['materials'][0][0] = 9
            if mutation == 'sampling': adoption['textureSampling']['room']['state'] = 'unknown'
            if mutation == 'device': profile['metadata']['deviceId'] += 1
            if mutation == 'workload': right['run']['workload']['startingState'] = 'other'
            with self.subTest(mutation=mutation):
                self.assertFalse(evidence.compare_room01s_recipes(left, right, policy=CONTENT_POLICY)['admitted'])

    def test_content_changes_digest_and_cannot_replace_bound_profile_bytes(self):
        from gfx_profile_evidence_contract import EvidenceContract
        fixture = EvidenceContract()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        scene = scene_fixture()
        changed = deepcopy(scene)
        changed['adoption']['textureContent']['room']['textures'][0]['sha256'] = 'c' * 64
        self.assertNotEqual(scene_identity_digest(scene), scene_identity_digest(changed))
        with self.assertRaisesRegex(ValueError, 'completion/profile'):
            validate_native_scene({'scene': scene, 'roomState': 'adopted'}, {'scene': changed}, 'room01s')
        profile = deepcopy(fixture.profile)
        profile['metadata']['scene'] = scene
        path, run = fixture.fixture('content', profile)
        self.assertTrue(evidence.admit(path)['baselineAdmitted'])
        receipt = fixture.base / run['receipt']['path']
        doc = json.loads(receipt.read_text())
        doc['metadata']['scene'] = changed
        receipt.write_text(json.dumps(doc))
        with self.assertRaisesRegex(ValueError, 'identity mismatch'):
            evidence.admit(path)

    def test_partial_v7_cohort_cannot_claim_complete_analysis(self):
        result = analyze_recipe_pairs([], recipes=['composite-fxaa', 'direct2'], repeats=3,
                                      matrix_status='complete', comparison_policy=CONTENT_POLICY)
        self.assertEqual(result['status'], 'partial')
        self.assertEqual(result['treatments'][0]['screeningResult'], 'inconclusive')

    def test_explicit_cli_dispatch_and_legacy_defaults(self):
        self.assertEqual(CURRENT_POLICY, ASSIGNMENT_POLICY)
        self.assertEqual(evidence.compare_room01s_recipes(*pair())['policy'], POLICY)
        self.assertIn('CPU upload inputs', comparison_limits(CONTENT_POLICY))
        for explicit in (False, True):
            output = io.StringIO()
            args = ['check_gfx_profile_evidence.py', 'control.json', 'candidate.json']
            if explicit: args += ['--comparison-policy', CONTENT_POLICY]
            with self.subTest(explicit=explicit), patch.object(sys, 'argv', args), \
                 patch.object(evidence, 'admit', side_effect=pair()), redirect_stdout(output):
                self.assertEqual(evidence.main(), 0 if explicit else 1)
            result = json.loads(output.getvalue())
            self.assertEqual('recipeComparison' in result, explicit)
            if explicit:
                self.assertEqual(result['recipeComparison']['policy'], CONTENT_POLICY)


if __name__ == '__main__':
    unittest.main()
