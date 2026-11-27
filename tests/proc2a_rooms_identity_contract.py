"""Synthetic evidence & identity contract tests for Procedural 2A successor rooms:
Room03s2, Room04x1 (SpaceWalk), Room03m (Digital Dojo v2), Room03x, and Room03x2.
"""
import copy
import json
import math
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import quest_room03s2 as r03s2
import quest_room04x1 as r04x1
import quest_room03m as r03m
import check_asset_preflight_report as preflight_checker
import quest_room03x as r03x
import quest_room03x2 as r03x2
from quest_scene_identity import (
    default_eye_resolution,
    scene_identity_digest,
    validate_native_scene,
    validate_scene_identity,
)
from quest_render_recipe import validate_recipe_request


CAPABILITY_IDS = (
    'core', 'hex', 'branch', 'circuit', 'botany', 'animation', 'mycelium',
    'cells', 'reaction-diffusion', 'forest', 'starfield',
)


def make_manifest(available_ids=CAPABILITY_IDS):
    available_set = set(available_ids)
    return {
        'schema': 'mgfx.proc2a.capabilities.v1',
        'modules': [
            {'id': name, 'version': 1, 'available': name in available_set}
            for name in CAPABILITY_IDS
        ],
    }


def f32(value: float) -> float:
    return struct.unpack('<f', struct.pack('<f', value))[0]


def room03s2_fixture():
    arch = 'a' * 64
    garden = 'b' * 64
    floor = 'c' * 64
    p2a = {
        'schema': 'mdojoxr.room03s2.generation.v1',
        'recipeSha256': '1' * 64,
        'modulesSha256': r03s2.module_digest_for_manifest(make_manifest()),
        'budgetSha256': r03s2.fixed_budget_digest(),
        'layoutSha256': '2' * 64,
        'architectureSha256': arch,
        'gardenSha256': garden,
        'floorSha256': floor,
        'animationSha256': r03s2.animation_digest(),
        'textureSha256': ['3' * 64, '4' * 64],
        'cpu': {
            'uniqueTriangles': 42000,
            'expandedTriangles': 84000,
            'instances': 64,
            'textureBytes': 1048576,
            'gardenTransientBytes': 4194304,
            'gardenWork': 250000,
            'materials': 12,
        },
        'native': {
            'staticBatches': 18,
            'replayItems': 24,
            'replayItemLimit': 128,
            'scope': 'environment-pre-cull-main-pass-per-eye-including-owned-floor',
        },
    }
    p2a['outputSha256'] = r03s2.combined_digest(p2a)
    return {
        'room': r03s2.ROOM,
        'recipe': copy.deepcopy(r03s2.RECIPE),
        'adoption': {
            'effectiveRoom': r03s2.ROOM,
            'requestedProceduralUri': r03s2.URI,
            'roomAdopted': True,
            'petalsAdopted': False,
            'petalsDrawEligible': False,
            'blossomsAdopted': False,
            'blossomsDrawEligible': False,
            'procedural2a': p2a,
        },
    }


def room04x1_fixture():
    p2a = {
        'schema': 'mdojoxr.room04x1.generation.v1',
        'recipeSha256': r04x1.fixed_recipe_digest(),
        'modulesSha256': r04x1.module_digest(),
        'budgetSha256': r04x1.fixed_budget_digest(),
        'layoutSha256': '5' * 64,
        'outputSha256': '6' * 64,
        'animationSha256': r04x1.animation_digest(),
        'textureSha256': [f'{i}' * 64 for i in range(1, 7)],
        'cpu': {
            'uniqueTriangles': 8400,
            'expandedTriangles': 24000,
            'instances': 21,
            'textureBytes': 524280,
            'transientBytes': 2097152,
            'work': 500000,
            'materials': 9,
            'residentStarStreaks': 384,
            'expandedStarStreaks': 1920,
        },
        'native': {
            'staticBatches': 9,
            'replayItems': 21,
            'replayItemLimit': 128,
            'scope': 'environment-pre-cull-main-pass-per-eye-including-owned-floor',
        },
    }
    return {
        'room': r04x1.ROOM,
        'recipe': copy.deepcopy(r04x1.RECIPE),
        'adoption': {
            'effectiveRoom': r04x1.ROOM,
            'requestedProceduralUri': r04x1.URI,
            'roomAdopted': True,
            'petalsAdopted': False,
            'petalsDrawEligible': False,
            'blossomsAdopted': False,
            'blossomsDrawEligible': False,
            'procedural2a': p2a,
        },
    }


def room03m_fixture(cadence=1, *, follow_stream=False, column_flow='uniform'):
    textures = [f'{i:02x}' * 32 for i in range(1, 29)]
    p2a = {
        'schema': 'mdojoxr.room03m.generation.v1',
        'recipeSha256': r03m.fixed_recipe_digest(
            cadence, follow_stream=follow_stream, column_flow=column_flow),
        'modulesSha256': r03m.module_digest(),
        'budgetSha256': r03m.fixed_budget_digest(),
        'layoutSha256': '7' * 64,
        'outputSha256': '8' * 64,
        'animationSha256': r03m.animation_digest(textures),
        'textureSha256': textures,
        'cpu': {
            'uniqueTriangles': 4096,
            'expandedTriangles': 4096,
            'instances': 28,
            'textureBytes': 2097152,
            'transientBytes': 4194304,
            'work': 600000,
            'materials': 28,
            'codeFrameCount': 24,
            'framesPerSecond': 12,
        },
        'native': {
            'architectureBatches': 4,
            'maxCodeBatches': 1,
            'residentCodeBatches': 24,
            'activeReplayItems': 5,
            'replayItemLimit': 128,
            'scope': 'environment-pre-cull-main-pass-per-eye-including-owned-floor',
        },
    }
    return {
        'room': r03m.ROOM,
        'recipe': r03m.recipe_for_cadence(
            cadence, follow_stream=follow_stream, column_flow=column_flow),
        'adoption': {
            'effectiveRoom': r03m.ROOM,
            'requestedProceduralUri': r03m.recipe_for_cadence(
                cadence, follow_stream=follow_stream, column_flow=column_flow)['uri'],
            'roomAdopted': True,
            'petalsAdopted': False,
            'petalsDrawEligible': False,
            'blossomsAdopted': False,
            'blossomsDrawEligible': False,
            'procedural2a': p2a,
        },
    }


def room03x_fixture():
    p2a = {
        'schema': 'mdojoxr.room03x.generation.v1',
        'recipeSha256': r03x.fixed_recipe_digest(),
        'modulesSha256': r03x.module_digest(),
        'budgetSha256': r03x.fixed_budget_digest(),
        'layoutSha256': '9' * 64,
        'outputSha256': 'a' * 64,
        'animationSha256': r03x.animation_digest(),
        'textureSha256': [f'{i:02x}' * 32 for i in range(1, 9)],
        'cpu': {
            'uniqueTriangles': 6400,
            'expandedTriangles': 6400,
            'instances': 8,
            'textureBytes': 1048576,
            'transientBytes': 2097152,
            'work': 400000,
            'materials': 8,
        },
        'native': {
            'staticBatches': 8,
            'replayItems': 8,
            'replayItemLimit': 128,
            'scope': 'environment-pre-cull-main-pass-per-eye-including-owned-floor',
        },
    }
    return {
        'room': r03x.ROOM,
        'recipe': copy.deepcopy(r03x.RECIPE),
        'adoption': {
            'effectiveRoom': r03x.ROOM,
            'requestedProceduralUri': r03x.URI,
            'roomAdopted': True,
            'petalsAdopted': False,
            'petalsDrawEligible': False,
            'blossomsAdopted': False,
            'blossomsDrawEligible': False,
            'procedural2a': p2a,
        },
    }


def room03x2_fixture():
    p2a = {
        'schema': 'mdojoxr.room03x2.generation.v1',
        'recipeSha256': r03x2.fixed_recipe_digest(),
        'modulesSha256': r03x2.module_digest(),
        'budgetSha256': r03x2.fixed_budget_digest(),
        'layoutSha256': 'b' * 64,
        'outputSha256': 'c' * 64,
        'animationSha256': r03x2.animation_digest(),
        'textureSha256': [f'{i:02x}' * 32 for i in range(11, 19)],
        'cpu': {
            'uniqueTriangles': 7200,
            'expandedTriangles': 7200,
            'instances': 8,
            'textureBytes': 1048576,
            'transientBytes': 2097152,
            'work': 450000,
            'materials': 8,
        },
        'native': {
            'staticBatches': 8,
            'replayItems': 8,
            'replayItemLimit': 128,
            'scope': 'environment-pre-cull-main-pass-per-eye-including-owned-floor',
        },
    }
    return {
        'room': r03x2.ROOM,
        'recipe': copy.deepcopy(r03x2.RECIPE),
        'adoption': {
            'effectiveRoom': r03x2.ROOM,
            'requestedProceduralUri': r03x2.URI,
            'roomAdopted': True,
            'petalsAdopted': False,
            'petalsDrawEligible': False,
            'blossomsAdopted': False,
            'blossomsDrawEligible': False,
            'procedural2a': p2a,
        },
    }


class Proc2ARoomsIdentityContract(unittest.TestCase):
    def test_shared_scene_identity_and_render_recipe_routing(self):
        cases = (
            (r03s2.ROOM, room03s2_fixture()),
            (r04x1.ROOM, room04x1_fixture()),
            (r03m.ROOM, room03m_fixture()),
            (r03x.ROOM, room03x_fixture()),
            (r03x2.ROOM, room03x2_fixture()),
        )
        for room_name, scene in cases:
            with self.subTest(room=room_name):
                self.assertEqual(default_eye_resolution(room_name), 'panel')
                validate_scene_identity(scene, room_name)
                validate_recipe_request(room_name, 'direct4')
                for bad_recipe in ('auto', 'direct2', 'composite-fxaa'):
                    with self.assertRaises(ValueError):
                        validate_recipe_request(room_name, bad_recipe)
                digest_val = scene_identity_digest(scene)
                self.assertEqual(len(digest_val), 64)
                metadata = {'scene': copy.deepcopy(scene), 'roomState': 'procedural-requested'}
                done = {'scene': copy.deepcopy(scene)}
                validate_native_scene(metadata, done, room_name)
                with self.assertRaises(ValueError):
                    validate_native_scene({**metadata, 'roomState': 'adopted'}, done, room_name)

    def test_room03s2_hex_optional_manifest_and_capture(self):
        full_digest = r03s2.module_digest_for_manifest(make_manifest())
        no_hex_manifest = make_manifest(tuple(m for m in CAPABILITY_IDS if m != 'hex'))
        no_hex_digest = r03s2.module_digest_for_manifest(no_hex_manifest)
        self.assertEqual(len(full_digest), 64)
        self.assertEqual(len(no_hex_digest), 64)
        self.assertNotEqual(full_digest, no_hex_digest)

        for required_mod in ('core', 'branch', 'botany'):
            missing_req = make_manifest(tuple(m for m in CAPABILITY_IDS if m != required_mod))
            with self.assertRaises(ValueError):
                r03s2.module_digest_for_manifest(missing_req)

        scene = room03s2_fixture()
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4',
            'room': r03s2.ROOM,
            'room03s2Recipe': copy.deepcopy(r03s2.RECIPE),
            'graphicsDetail': 'high',
            'eyeResolution': 'panel',
            'eyeScale': 'native',
            'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
            'sceneTheme': 'off',
            'xrFoveationRequest': 'off',
            'directDither': True,
            'localGlow': True,
            'profileWindows': 5,
        }
        r03s2.validate_requested_scene(scene, request)
        with self.assertRaises(ValueError):
            r03s2.validate_request({**request, 'room': 'room03a'})

        for windows in (1, 2, 5):
            done = {
                'scene': copy.deepcopy(scene),
                'profileWindows': windows,
                'steps': windows * 1080 + 120,
                'sourceStepHz': 72,
                'room03s2Capture': {
                    'schema': 'mdojoxr.room03s2.capture.v1',
                    'outputSha256': scene['adoption']['procedural2a']['outputSha256'],
                },
            }
            r03s2.validate_capture(done)

        bad_done = copy.deepcopy(done)
        bad_done['room03s2Capture']['outputSha256'] = 'f' * 64
        with self.assertRaises(ValueError):
            r03s2.validate_capture(bad_done)

        bad_replay = room03s2_fixture()
        bad_replay['adoption']['procedural2a']['native']['replayItems'] = 129
        with self.assertRaises(ValueError):
            r03s2.validate_scene(bad_replay)

    def test_room04x1_spacewalk_axial_motion_and_capture(self):
        scene = room04x1_fixture()
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4',
            'room': r04x1.ROOM,
            'room04x1Recipe': copy.deepcopy(r04x1.RECIPE),
            'graphicsDetail': 'high',
            'eyeResolution': 'panel',
            'eyeScale': 'native',
            'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
            'profileWindows': 2,
        }
        r04x1.validate_requested_scene(scene, request)
        self.assertEqual(r04x1.module_digest_for_manifest(make_manifest()), r04x1.module_digest())
        with self.assertRaises(ValueError):
            r04x1.module_digest_for_manifest(
                make_manifest(tuple(m for m in CAPABILITY_IDS if m != 'animation'))
            )

        for windows in (1, 2, 5):
            steps = windows * 1080 + 120
            step = steps - 80
            seconds = f32((step - 1) / 72.0)
            offsets = []
            for speed in (8.0, 12.0, 16.0):
                val = f32(math.fmod(seconds, 80.0 / speed) * speed)
                if val >= 80.0:
                    val = 0.0
                offsets.append(val)
            done = {
                'scene': copy.deepcopy(scene),
                'profileWindows': windows,
                'steps': steps,
                'sourceStepHz': 72,
                'room04x1AnimationCapture': {
                    'schema': 'mdojoxr.room04x1.animationCapture.v1',
                    'clock': 'source-elapsed-render-f32-v1',
                    'completedStep': step,
                    'presentationTimeSeconds': seconds,
                    'outputSha256': scene['adoption']['procedural2a']['outputSha256'],
                    'animationSha256': scene['adoption']['procedural2a']['animationSha256'],
                    'offsets': offsets,
                },
            }
            r04x1.validate_capture(done)

        perturbed = copy.deepcopy(done)
        perturbed['room04x1AnimationCapture']['offsets'][1] = f32(offsets[1] + 0.25)
        with self.assertRaises(ValueError):
            r04x1.validate_capture(perturbed)

        bad_batches = room04x1_fixture()
        bad_batches['adoption']['procedural2a']['native']['replayItems'] = 15
        with self.assertRaises(ValueError):
            r04x1.validate_scene(bad_batches)

    def test_room03m_digital_dojo_v2_and_code_rain_capture(self):
        scene = room03m_fixture()
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4',
            'room': r03m.ROOM,
            'room03mRecipe': copy.deepcopy(r03m.RECIPE),
            'graphicsDetail': 'high',
            'eyeResolution': 'panel',
            'eyeScale': 'native',
            'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
        }
        r03m.validate_requested_scene(scene, request)

        v1_scene = room03m_fixture()
        v1_scene['recipe']['uri'] = 'procedural2a://room03m/digital-dojo-v1'
        with self.assertRaises(ValueError):
            r03m.validate_scene(v1_scene)

        for windows in (1, 2, 5):
            steps = windows * 1080 + 120
            step = steps - 80
            seconds = f32((step - 1) / 72.0)
            num, den = float(seconds).as_integer_ratio()
            frame_index = (num * 12 // den) % 24
            done = {
                'scene': copy.deepcopy(scene),
                'profileWindows': windows,
                'steps': steps,
                'sourceStepHz': 72,
                'room03mAnimationCapture': {
                    'schema': 'mdojoxr.room03m.animationCapture.v1',
                    'clock': 'source-elapsed-render-f32-v1',
                    'completedStep': step,
                    'presentationTimeSeconds': seconds,
                    'outputSha256': scene['adoption']['procedural2a']['outputSha256'],
                    'animationSha256': scene['adoption']['procedural2a']['animationSha256'],
                    'codeFrameCount': 24,
                    'framesPerSecond': 12,
                    'frameIndex': frame_index,
                },
            }
            r03m.validate_animation_capture(done)

        wrong_frame = copy.deepcopy(done)
        wrong_frame['room03mAnimationCapture']['frameIndex'] = (frame_index + 1) % 24
        with self.assertRaises(ValueError):
            r03m.validate_animation_capture(wrong_frame)

    def test_room03m_cadence_uri_and_identity_binding(self):
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4',
            'room': r03m.ROOM,
            'room03mRecipe': copy.deepcopy(r03m.RECIPE),
            'graphicsDetail': 'high', 'eyeResolution': 'panel',
            'eyeScale': 'native', 'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
        }
        self.assertEqual(r03m.recipe_for_cadence(), r03m.RECIPE)
        self.assertEqual(r03m.fixed_recipe_digest(), r03m.fixed_recipe_digest(1))
        self.assertEqual(r03m.fixed_recipe_digest(),
                         '7d0d0bc282eb90424737605d611321107c211072872c0dca754a2f6ea875220e')
        self.assertEqual(len({r03m.fixed_recipe_digest(n) for n in (1, 2, 3, 4)}), 4)
        for cadence in (2, 3, 4):
            with self.subTest(cadence=cadence):
                scene = room03m_fixture(cadence)
                selected = {**request, 'room03mRecipe': r03m.recipe_for_cadence(cadence)}
                r03m.validate_requested_scene(scene, selected)
                validate_scene_identity(scene, r03m.ROOM)
                wrong_adoption = copy.deepcopy(scene)
                wrong_adoption['adoption']['requestedProceduralUri'] = r03m.URI
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_adoption)
                wrong_hash = copy.deepcopy(scene)
                wrong_hash['adoption']['procedural2a']['recipeSha256'] = r03m.fixed_recipe_digest()
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_hash)
                with self.assertRaises(ValueError):
                    r03m.validate_requested_scene(scene, request)
        for suffix in ('?cadence=1', '?cadence=0', '?cadence=5', '?cadence=02',
                       '?Cadence=2', '?cadence=2&cadence=2', '?cadence=2 ', '?cadence='):
            with self.subTest(suffix=suffix):
                bad = room03m_fixture()
                bad['recipe']['uri'] = r03m.URI + suffix
                bad['adoption']['requestedProceduralUri'] = bad['recipe']['uri']
                with self.assertRaises(ValueError):
                    r03m.validate_scene(bad)
                with self.assertRaises(ValueError):
                    r03m.validate_request({**request, 'room03mRecipe': bad['recipe']})
        for invalid in (0, 5, True, '2'):
            with self.assertRaises(ValueError):
                r03m.recipe_for_cadence(invalid)
            with self.assertRaises(ValueError):
                r03m.fixed_recipe_digest(invalid)

    def test_room03m_panel_study_scene_identity_and_launch_boundary(self):
        # Synthetic scene facts exercise identity admission, not native adoption.
        scene = room03m_fixture(follow_stream=True)
        scene['recipe'] = r03m.recipe_for_uri(r03m.PANEL_STUDY_URI)
        scene['adoption']['requestedProceduralUri'] = r03m.PANEL_STUDY_URI
        facts = scene['adoption']['procedural2a']
        facts['recipeSha256'] = r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_URI)
        # Pinned from the actual C++ study producer with the product floor frame.
        self.assertEqual(facts['recipeSha256'],
                         'f1521fe323f4e1b7946e7cbe196c3b1e0594286ad519714dd4c923a9bac9e932')
        self.assertNotEqual(facts['recipeSha256'], r03m.fixed_recipe_digest())
        self.assertNotEqual(facts['recipeSha256'], r03m.fixed_recipe_digest(follow_stream=True))
        r03m.validate_scene(scene)
        validate_scene_identity(scene, r03m.ROOM)

        # Uniform flow retains the existing separate-frame native residency.
        facts['schema'] = 'mdojoxr.room03m.generation.v2'
        facts['native'].update(codeReplayMode='separate-frame-scenes', residentCodeMeshes=24)
        r03m.validate_scene(scene)
        shared = copy.deepcopy(scene)
        shared['adoption']['procedural2a']['native'].update(
            codeReplayMode='shared-panel-scene', residentCodeMeshes=1)
        with self.assertRaises(ValueError):
            r03m.validate_scene(shared)
        for stream in (False, True):
            substituted = copy.deepcopy(scene)
            substituted['adoption']['procedural2a']['recipeSha256'] = \
                r03m.fixed_recipe_digest(follow_stream=stream)
            with self.assertRaises(ValueError):
                r03m.validate_scene(substituted)
        substituted = copy.deepcopy(scene)
        substituted['adoption']['requestedProceduralUri'] = r03m.URI
        with self.assertRaises(ValueError):
            r03m.validate_scene(substituted)

        for uri in (*r03m.CADENCE_URIS.values(), *r03m.STREAM_URIS.values(),
                    *r03m.COUNTERFLOW_URIS.values()):
            selection = r03m._uri_selection(uri)
            self.assertFalse(selection.panel_study)
            self.assertEqual(r03m.recipe_digest_for_uri(uri), r03m.fixed_recipe_digest(
                selection.cadence, follow_stream=selection.follow_stream,
                column_flow=selection.column_flow))
        descriptor = r03m.recipe_for_uri(r03m.PANEL_STUDY_URI)
        descriptor['uri'] = 'changed'
        self.assertEqual(r03m.recipe_for_uri(r03m.PANEL_STUDY_URI)['uri'], r03m.PANEL_STUDY_URI)
        for uri in ('room03m/panel-study-v1', r03m.PANEL_STUDY_URI + '/',
                    r03m.PANEL_STUDY_URI + '?width=2', r03m.PANEL_STUDY_URI + '?cadence=2',
                    r03m.PANEL_STUDY_URI + '?glyphs=stream', r03m.PANEL_STUDY_URI + ' ',
                    r03m.PANEL_STUDY_URI.replace('v1', 'v3')):
            with self.subTest(uri=uri), self.assertRaises(ValueError):
                r03m.recipe_for_uri(uri)
            with self.assertRaises(ValueError):
                r03m.recipe_digest_for_uri(uri)

        request = {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
                   'room03mRecipe': copy.deepcopy(scene['recipe']), 'graphicsDetail': 'high',
                   'eyeResolution': 'panel', 'eyeScale': 'native', 'sceneScale': 'native',
                   'room01sRenderRecipe': 'direct4'}
        r03m.validate_request(request)
        r03m.validate_requested_scene(scene, request)
        default_request = {**request, 'room03mRecipe': copy.deepcopy(r03m.RECIPE)}
        with self.assertRaisesRegex(ValueError, 'requested and adopted recipes disagree'):
            r03m.validate_requested_scene(scene, default_request)
        for other_room in ('room01', 'room03x', None):
            for foreign_recipe in (request['room03mRecipe'], None):
                with self.subTest(room=other_room), self.assertRaisesRegex(
                        ValueError, 'recipe requires its room selection'):
                    r03m.validate_request({**request, 'room': other_room,
                                          'room03mRecipe': foreign_recipe})

    def test_room03m_readable_panel_v2_identity_is_independent(self):
        # Preserve every existing descriptor and recipe digest byte-for-byte.
        old_uris = list(dict.fromkeys((*r03m.CADENCE_URIS.values(), *r03m.STREAM_URIS.values(),
                                      *r03m.COUNTERFLOW_URIS.values(), r03m.PANEL_STUDY_URI)))
        old_hashes = (
            '7d0d0bc282eb90424737605d611321107c211072872c0dca754a2f6ea875220e',
            '5b57f4396a5a188fc08e768f0a8b88f19d2afea3f4c36f03f6ac113d0365c029',
            '5a190f8f3537029a8f5692772401dc7acb91cc747dfa35efe6f6a5b29d128d76',
            '735acef06a26a70e9ad19cdaae17313cefc8d74e1dc134162f79be9928e05b13',
            '9d7419d2d90f00ef7756294d3e794bd8f15b554796dcd018ebefb77e446f9c1a',
            '2c60e8cf16cf7cd1f7a7ca0ddd6baa0c36c2b4ea81a2ad409da6f98f705ac353',
            '60d8c3d48ad9c5266c61c4937b10bf01ba842ed0223c64f6460703308083ec61',
            '7f6995f3f9b050459ad5e121aeabb32d8d2873f0d371857c645f1e34a9e18c1e',
            '578e6c4e3fc712ec8e0b2a43b451beb844d103503ce90a1b884b4136d5eb01ad',
            'a651e524aae99dec0dfe02495d0d92ef5969d423bcc49db67d642e5812dcfda5',
            'f1521fe323f4e1b7946e7cbe196c3b1e0594286ad519714dd4c923a9bac9e932',
        )
        self.assertEqual(len(old_uris), 11)
        for uri, digest in zip(old_uris, old_hashes):
            self.assertEqual(r03m.recipe_for_uri(uri), {**r03m.RECIPE, 'uri': uri})
            self.assertEqual(r03m.recipe_digest_for_uri(uri), digest)

        descriptor = r03m.recipe_for_uri(r03m.PANEL_STUDY_V2_URI)
        self.assertEqual(descriptor, {**r03m.RECIPE, 'uri': r03m.PANEL_STUDY_V2_URI,
                                      'readablePanelUvs': True})
        self.assertEqual(r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_V2_URI),
                         '804c4094e9a6b90004cc3b48ea3392694948ce5fba76bcf98fc4bf191e19a643')
        self.assertNotIn(r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_V2_URI), old_hashes)
        scene = room03m_fixture(follow_stream=True)
        scene['recipe'] = descriptor
        scene['adoption']['requestedProceduralUri'] = r03m.PANEL_STUDY_V2_URI
        facts = scene['adoption']['procedural2a']
        facts['recipeSha256'] = r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_V2_URI)
        facts['schema'] = 'mdojoxr.room03m.generation.v2'
        facts['native'].update(codeReplayMode='separate-frame-scenes', residentCodeMeshes=24)
        request = {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
                   'room03mRecipe': copy.deepcopy(descriptor), 'graphicsDetail': 'high',
                   'eyeResolution': 'panel', 'eyeScale': 'native', 'sceneScale': 'native',
                   'room01sRenderRecipe': 'direct4'}
        r03m.validate_requested_scene(scene, request)
        validate_scene_identity(scene, r03m.ROOM)
        for replacement in (False, 1, None):
            forged = copy.deepcopy(scene)
            forged['recipe']['readablePanelUvs'] = replacement
            with self.assertRaises(ValueError):
                r03m.validate_scene(forged)
        for field, value in (('requestedProceduralUri', r03m.PANEL_STUDY_URI),):
            forged = copy.deepcopy(scene)
            forged['adoption'][field] = value
            with self.assertRaises(ValueError):
                r03m.validate_scene(forged)
        forged = copy.deepcopy(scene)
        forged['adoption']['procedural2a']['recipeSha256'] = r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_URI)
        with self.assertRaises(ValueError):
            r03m.validate_scene(forged)
        for suffix in ('/', '?cadence=2', '?glyphs=stream', ' '):
            with self.assertRaises(ValueError):
                r03m.recipe_for_uri(r03m.PANEL_STUDY_V2_URI + suffix)

    def test_room03m_preflight_rejects_substitution_and_native_claims(self):
        facts = room03m_fixture(follow_stream=True)['adoption']['procedural2a']
        base = {'schema': 'mdojoxr.room03m.preflight.v1', 'scope': 'cpu-only',
                'nativePublished': False, 'native': None, 'ok': True,
                'uri': r03m.PANEL_STUDY_URI,
                'recipeSha256': r03m.recipe_digest_for_uri(r03m.PANEL_STUDY_URI),
                **{key: copy.deepcopy(facts[key]) for key in r03m.HASH_FIELDS - {'recipeSha256'}},
                'textureSha256': copy.deepcopy(facts['textureSha256']),
                'residentUniqueTriangles': 4096, 'activeExpandedTriangles': 4096,
                'residentInstances': 28, 'residentMaterials': 28, 'residentTextureBytes': 2097152,
                'residentCodeFrames': 24, 'framesPerSecond': 12.0, 'compilerMs': 1.5}
        variants = []
        for uri in (r03m.PANEL_STUDY_URI, r03m.PANEL_STUDY_V2_URI):
            good = copy.deepcopy(base)
            good['uri'] = uri
            good['recipeSha256'] = r03m.recipe_digest_for_uri(uri)
            if uri == r03m.PANEL_STUDY_V2_URI:
                good['readablePanelUvs'] = True
            r03m.validate_preflight(good)
            variants.append(good)
            for key, wrong in (('nativePublished', True), ('native', {}), ('scope', 'native'),
                               ('uri', uri + '/'), ('recipeSha256', '0' * 64),
                               ('residentCodeFrames', 23), ('framesPerSecond', 11),
                               ('compilerMs', float('nan')), ('compilerMs', 10**400)):
                bad = copy.deepcopy(good)
                bad[key] = wrong
                with self.subTest(uri=uri, field=key), self.assertRaises(ValueError):
                    r03m.validate_preflight(bad)
            failed = {'schema': good['schema'], 'scope': 'cpu-only', 'nativePublished': False,
                      'native': None, 'ok': False, 'uri': uri, 'error': 'compile rejected'}
            if uri == r03m.PANEL_STUDY_V2_URI:
                failed['readablePanelUvs'] = True
            r03m.validate_preflight(failed)
            failed['recipeSha256'] = good['recipeSha256']
            with self.assertRaises(ValueError):
                r03m.validate_preflight(failed)
        legacy, readable = variants
        swapped = {**legacy, 'uri': r03m.PANEL_STUDY_V2_URI, 'readablePanelUvs': True}
        with self.assertRaises(ValueError):
            r03m.validate_preflight(swapped)  # canonical v2 URI, legacy digest
        swapped = {key: value for key, value in readable.items() if key != 'readablePanelUvs'}
        swapped['uri'] = r03m.PANEL_STUDY_URI
        with self.assertRaises(ValueError):
            r03m.validate_preflight(swapped)  # canonical v1 URI, v2 digest
        for extra in (False, True, 'true'):
            with self.assertRaises(ValueError):
                r03m.validate_preflight({**legacy, 'readablePanelUvs': extra})
        for wrong in (False, 1, 'true', None):
            with self.assertRaises(ValueError):
                r03m.validate_preflight({**readable, 'readablePanelUvs': wrong})
        missing = copy.deepcopy(readable)
        del missing['readablePanelUvs']
        with self.assertRaises(ValueError):
            r03m.validate_preflight(missing)

        # Exercise the public report reader, not just the helper.
        capabilities = {field: False for field in preflight_checker.VISUAL_CAPABILITY_FIELDS}
        room = {'role': 'room', 'selected': False, 'ok': True, 'readiness': 'not-selected',
                'failureCode': 'none', 'path': '', 'sourcePathFingerprint': 'not-selected',
                'objects': 0, 'meshes': 0, 'materials': 0, 'textures': 0, 'triangles': 0,
                'hasBounds': False, 'visualCapabilities': capabilities, 'surfaceDetail': 'not-available',
                'diagnostics': ['procedural room selected']}
        saber = {**room, 'role': 'saber', 'selected': True, 'readiness': 'renderable',
                 'path': 'saber.glb', 'sourcePathFingerprint': '0' * 16, 'objects': 1,
                 'meshes': 1, 'triangles': 1, 'hasBounds': True,
                 'surfaceDetail': 'geometry-only', 'diagnostics': []}
        document = {'schema': preflight_checker.SCHEMA, 'ok': True, 'proceduralRoom': True,
                    'assets': [room, saber], 'procedural2a': readable}
        scratch = Path(__file__).resolve().parents[1] / 'docu' / 'work-tmp'
        with tempfile.TemporaryDirectory(prefix='room03m-preflight-', dir=scratch) as temp:
            path = Path(temp) / 'report.json'
            path.write_text(json.dumps(document))
            self.assertIsNone(preflight_checker.check_report(path, True, True, True))
            for schema in ('mdojoxr.room03m.preflight.v99', None, 0, False):
                document['procedural2a'] = copy.deepcopy(readable)
                document['procedural2a']['schema'] = schema
                document['procedural2a']['nativePublished'] = True
                path.write_text(json.dumps(document))
                self.assertIsNotNone(preflight_checker.check_report(path, True, True, True),
                                     'changing the schema must not bypass native/CPU admission')
            document['procedural2a'] = copy.deepcopy(readable)
            document['procedural2a']['recipeSha256'] = '0' * 64
            path.write_text(json.dumps(document))
            self.assertIn('invalid CPU preflight identities', preflight_checker.check_report(path, True, True, True))

    def test_room03m_resolved_scene_single_admission(self):
        cases = [(cadence, stream, 'uniform') for stream in (False, True)
                 for cadence in (1, 2, 3, 4)]
        cases.extend((1, True, flow) for flow in ('alternating', 'seeded'))
        for cadence, stream, flow in cases:
            with self.subTest(cadence=cadence, stream=stream, flow=flow):
                scene = room03m_fixture(cadence, follow_stream=stream, column_flow=flow)
                request = {
                    'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
                    'graphicsDetail': 'high', 'eyeResolution': 'panel',
                    'eyeScale': 'native', 'sceneScale': 'native',
                    'room01sRenderRecipe': 'direct4',
                    'room03mRecipe': copy.deepcopy(scene['recipe']),
                }
                with patch.object(r03m, '_uri_selection', wraps=r03m._uri_selection) as uri, \
                     patch.object(r03m, '_selection_for_options', wraps=r03m._selection_for_options) as options, \
                     patch.object(r03m, '_descriptor', wraps=r03m._descriptor) as descriptor, \
                     patch.object(r03m, '_recipe_digest', wraps=r03m._recipe_digest) as digest:
                    r03m.validate_scene(scene)
                    self.assertEqual((uri.call_count, options.call_count,
                                      descriptor.call_count, digest.call_count), (1, 1, 1, 1))
                    self.assertEqual(uri.call_args.args, (scene['recipe']['uri'],))
                    selection = digest.call_args.args[0]
                    self.assertEqual((selection.uri, selection.cadence, selection.follow_stream,
                                      selection.column_flow), (scene['recipe']['uri'], cadence, stream, flow))

                # Request and native scene are independent authorities: each
                # needs one URI resolution and one option admission.
                with patch.object(r03m, '_uri_selection', wraps=r03m._uri_selection) as uri, \
                     patch.object(r03m, '_selection_for_options', wraps=r03m._selection_for_options) as options, \
                     patch.object(r03m, '_descriptor', wraps=r03m._descriptor) as descriptor, \
                     patch.object(r03m, '_recipe_digest', wraps=r03m._recipe_digest) as digest:
                    r03m.validate_requested_scene(scene, request)
                    self.assertEqual((uri.call_count, options.call_count,
                                      descriptor.call_count, digest.call_count), (2, 2, 2, 1))

    def test_room03m_resolved_value_and_factory_isolation(self):
        for uri in (*r03m.CADENCE_URIS.values(), *r03m.STREAM_URIS.values(),
                    *r03m.COUNTERFLOW_URIS.values()):
            with self.subTest(uri=uri):
                selection = r03m._uri_selection(uri)
                with self.assertRaises(AttributeError):
                    selection.uri = 'changed'
                first = r03m.recipe_for_uri(uri)
                second = r03m.recipe_for_uri(uri)
                self.assertIsNot(first, second)
                first['uri'] = 'changed'
                first['extra'] = True
                self.assertEqual(r03m.recipe_for_uri(uri), second)
                self.assertEqual(second['uri'], selection.uri)
                self.assertEqual(r03m.recipe_for_cadence(
                    selection.cadence, follow_stream=selection.follow_stream,
                    column_flow=selection.column_flow), second)
        self.assertEqual(r03m.recipe_for_cadence(), r03m.RECIPE)
        self.assertEqual(r03m.fixed_recipe_digest(), r03m.fixed_recipe_digest(
            1, follow_stream=False, column_flow='uniform'))
        for value in (None, False, 1, '', r03m.URI + '?flow=seeded'):
            with self.subTest(uri=value), self.assertRaises(ValueError):
                r03m.recipe_for_uri(value)
        for kwargs in ({'cadence': True}, {'follow_stream': 1}, {'column_flow': None},
                       {'column_flow': 'seeded'},
                       {'cadence': 2, 'follow_stream': True, 'column_flow': 'seeded'}):
            with self.subTest(options=kwargs):
                with self.assertRaises(ValueError):
                    r03m.recipe_for_cadence(**kwargs)
                with self.assertRaises(ValueError):
                    r03m.fixed_recipe_digest(**kwargs)

    def test_room03m_invalid_mutated_route_maps_still_reject(self):
        invalid_uri = r03m.URI + '?custom'
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
            'graphicsDetail': 'high', 'eyeResolution': 'panel',
            'eyeScale': 'native', 'sceneScale': 'native', 'room01sRenderRecipe': 'direct4',
            'room03mRecipe': {**r03m.RECIPE, 'uri': invalid_uri},
        }
        scene = room03m_fixture()
        scene['recipe']['uri'] = invalid_uri
        scene['adoption']['requestedProceduralUri'] = invalid_uri
        for table, key in ((r03m.COUNTERFLOW_URIS, 'other'), (r03m.CADENCE_URIS, 'bad')):
            with self.subTest(key=key), patch.dict(table, {key: invalid_uri}):
                with self.assertRaises(ValueError):
                    r03m.recipe_for_uri(invalid_uri)
                with self.assertRaises(ValueError):
                    r03m.validate_request(request)
                with self.assertRaises(ValueError):
                    r03m.validate_scene(scene)

    def test_room03m_counterflow_uri_and_identity_binding(self):
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
            'graphicsDetail': 'high', 'eyeResolution': 'panel',
            'eyeScale': 'native', 'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
        }
        identities = {r03m.fixed_recipe_digest(n, follow_stream=stream)
                      for stream in (False, True) for n in (1, 2, 3, 4)}
        for flow in ('alternating', 'seeded'):
            with self.subTest(flow=flow):
                scene = room03m_fixture(follow_stream=True, column_flow=flow)
                expected_uri = r03m.URI + '?glyphs=stream&flow=' + flow
                self.assertEqual(scene['recipe']['uri'], expected_uri)
                self.assertEqual(r03m.recipe_for_uri(expected_uri), scene['recipe'])
                selected = {**request, 'room03mRecipe': copy.deepcopy(scene['recipe'])}
                r03m.validate_requested_scene(scene, selected)
                validate_scene_identity(scene, r03m.ROOM)
                validate_native_scene({'scene': copy.deepcopy(scene),
                                       'roomState': 'procedural-requested'},
                                      {'scene': copy.deepcopy(scene)}, r03m.ROOM)
                identities.add(scene['adoption']['procedural2a']['recipeSha256'])
                wrong_hash = copy.deepcopy(scene)
                wrong_hash['adoption']['procedural2a']['recipeSha256'] = r03m.fixed_recipe_digest(
                    follow_stream=True)
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_hash)
                with self.assertRaises(ValueError):
                    r03m.validate_requested_scene(scene, {**request,
                        'room03mRecipe': r03m.recipe_for_cadence(follow_stream=True)})
                other = 'seeded' if flow == 'alternating' else 'alternating'
                with self.assertRaises(ValueError):
                    r03m.validate_requested_scene(scene, {**request,
                        'room03mRecipe': r03m.recipe_for_cadence(
                            follow_stream=True, column_flow=other)})
        self.assertEqual(len(identities), 10)

        for suffix in ('?flow=alternating', '?flow=seeded&glyphs=stream',
                       '?glyphs=stream&flow=uniform', '?glyphs=stream&flow=Seeded',
                       '?glyphs=stream&flow=', '?glyphs=stream&flow=seeded ',
                       '?glyphs=stream&flow=alternating&flow=seeded',
                       '?glyphs=stream&flow=seeded&x=1',
                       '?cadence=1&glyphs=stream&flow=seeded',
                       '?cadence=2&glyphs=stream&flow=alternating'):
            with self.subTest(suffix=suffix):
                bad = room03m_fixture()
                bad['recipe']['uri'] = r03m.URI + suffix
                bad['adoption']['requestedProceduralUri'] = bad['recipe']['uri']
                with self.assertRaises(ValueError):
                    r03m.validate_scene(bad)
                with self.assertRaises(ValueError):
                    r03m.validate_request({**request, 'room03mRecipe': bad['recipe']})
        for options in ({'column_flow': 'alternating'},
                        {'cadence': 2, 'follow_stream': True, 'column_flow': 'seeded'},
                        *({'follow_stream': True, 'column_flow': invalid}
                          for invalid in (None, True, 1, '', [], {}))):
            with self.subTest(options=options):
                with self.assertRaises(ValueError):
                    r03m.recipe_for_cadence(**options)
                with self.assertRaises(ValueError):
                    r03m.fixed_recipe_digest(**options)

    def test_room03x_and_room03x2_static_isolation(self):
        s_x = room03x_fixture()
        s_x2 = room03x2_fixture()
        r03x.validate_scene(s_x)
        r03x2.validate_scene(s_x2)

        with self.assertRaises(ValueError):
            r03x.validate_scene(s_x2)
        with self.assertRaises(ValueError):
            r03x2.validate_scene(s_x)

        done_x = {
            'scene': copy.deepcopy(s_x),
            'profileWindows': 1,
            'steps': 1200,
            'sourceStepHz': 72,
            'room03xCapture': {
                'schema': 'mdojoxr.room03x.capture.v1',
                'outputSha256': s_x['adoption']['procedural2a']['outputSha256'],
            },
        }
        r03x.validate_capture(done_x)

        done_x2 = {
            'scene': copy.deepcopy(s_x2),
            'profileWindows': 1,
            'steps': 1200,
            'sourceStepHz': 72,
            'room03x2Capture': {
                'schema': 'mdojoxr.room03x2.capture.v1',
                'outputSha256': s_x2['adoption']['procedural2a']['outputSha256'],
            },
        }
        r03x2.validate_capture(done_x2)

        mixed = copy.deepcopy(done_x2)
        mixed['room03xCapture'] = copy.deepcopy(done_x['room03xCapture'])
        with self.assertRaises(ValueError):
            r03x2.validate_capture(mixed)


    def test_room03m_follow_stream_uri_and_identity_binding(self):
        request = {
            'schema': 'mdojoxr.questAutomationRequest.v4', 'room': r03m.ROOM,
            'graphicsDetail': 'high', 'eyeResolution': 'panel',
            'eyeScale': 'native', 'sceneScale': 'native',
            'room01sRenderRecipe': 'direct4',
        }
        identities = {r03m.fixed_recipe_digest(n) for n in (1, 2, 3, 4)}
        for cadence in (1, 2, 3, 4):
            with self.subTest(cadence=cadence):
                expected_uri = (r03m.URI + ('?' if cadence == 1 else f'?cadence={cadence}&') +
                                'glyphs=stream')
                scene = room03m_fixture(cadence, follow_stream=True)
                self.assertEqual(scene['recipe']['uri'], expected_uri)
                selected = {**request, 'room03mRecipe': copy.deepcopy(scene['recipe'])}
                r03m.validate_requested_scene(scene, selected)
                validate_scene_identity(scene, r03m.ROOM)
                profile = {'scene': copy.deepcopy(scene), 'roomState': 'procedural-requested'}
                validate_native_scene(profile, {'scene': copy.deepcopy(scene)}, r03m.ROOM)
                identities.add(scene['adoption']['procedural2a']['recipeSha256'])

                wrong_hash = copy.deepcopy(scene)
                wrong_hash['adoption']['procedural2a']['recipeSha256'] = r03m.fixed_recipe_digest(cadence)
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_hash)
                wrong_adoption = copy.deepcopy(scene)
                wrong_adoption['adoption']['requestedProceduralUri'] = r03m.CADENCE_URIS[cadence]
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_adoption)
                with self.assertRaises(ValueError):
                    r03m.validate_requested_scene(scene, {**request,
                        'room03mRecipe': r03m.recipe_for_cadence(cadence)})
                other = 2 if cadence == 1 else 1
                with self.assertRaises(ValueError):
                    r03m.validate_requested_scene(scene, {**request,
                        'room03mRecipe': r03m.recipe_for_cadence(other, follow_stream=True)})
                wrong_recipe = copy.deepcopy(scene)
                wrong_recipe['recipe']['glyphs'] = 'stream'
                with self.assertRaises(ValueError):
                    r03m.validate_scene(wrong_recipe)
        self.assertEqual(len(identities), 8, 'every cadence/motion pair needs its own authored identity')

        for suffix in ('?glyphs=fixed', '?glyphs=Stream', '?glyphs=', '?glyphs=stream ',
                       '?glyphs=stream&glyphs=stream', '?glyphs=stream&cadence=2',
                       '?cadence=1&glyphs=stream', '?cadence=02&glyphs=stream',
                       '?cadence=5&glyphs=stream', '?cadence=2&glyphs=stream&x=1'):
            with self.subTest(suffix=suffix):
                bad = room03m_fixture(follow_stream=True)
                bad['recipe']['uri'] = r03m.URI + suffix
                bad['adoption']['requestedProceduralUri'] = bad['recipe']['uri']
                with self.assertRaises(ValueError):
                    r03m.validate_scene(bad)
                with self.assertRaises(ValueError):
                    r03m.validate_request({**request, 'room03mRecipe': bad['recipe']})
        for invalid in (0, 1, None, 'stream', [], {}):
            with self.subTest(invalid=invalid):
                with self.assertRaises(ValueError):
                    r03m.recipe_for_cadence(follow_stream=invalid)
                with self.assertRaises(ValueError):
                    r03m.fixed_recipe_digest(follow_stream=invalid)


if __name__ == '__main__':
    unittest.main()
