"""Fixed view admission rejects relabeling, drift and mismatched captured inputs."""
from copy import deepcopy
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from quest_diagnostic_view import case_identity, camera_route, validate_evidence, validate_request
from quest_render_recipe import validate_native_recipe
from quest_room02s2 import RECIPE
from material_texture_assignments_contract import recipe_snapshot


class DiagnosticViewContract(unittest.TestCase):
    def fixture(self, case='rear'):
        request = dict(schema='mdojoxr.questAutomationRequest.v4', room='room02s2',
            room02sRecipe=deepcopy(RECIPE), profileWindows=1, graphicsDetail='high',
            eyeResolution='panel', eyeScale='native', sceneScale='native',
            room01sRenderRecipe='direct4', diagnosticView=case_identity(case))
        profile = recipe_snapshot('fixed-view-fixture', 'direct4')['profile']
        view = profile['identity']['syntheticView']
        # Simulate actual C++ float serialization, rather than exact Python pi.
        yaw = {'front': 0., 'rear': 3.141592653589793, 'left': 1.5707963267948966,
               'right': -1.5707963267948966}[case]
        yaw = struct.unpack('f', struct.pack('f', yaw))[0]
        view['generator'].update(fovRadians=[-.9, .9, .9, -.9], headHeightM=1.7,
            yawBoundariesSeconds=[1., 7., 11., 14.], yawRadians=[0.] + [yaw] * 4)
        for eye in view['eyes']:
            eye['fovRadians'] = view['generator']['fovRadians'].copy()
        identity = profile['identity']
        done = dict(diagnosticView=case_identity(case), room01sRenderRecipe='direct4',
            captureRenderInputs=dict(schema='captured-render-inputs-v1', eye=0,
                renderer=identity['renderer'], views=2, sceneExtent=deepcopy(identity['sceneExtent']),
                outputExtent=dict(width=identity['width'], height=identity['height']),
                **{key: deepcopy(identity[key]) for key in
                   ('renderRecipe', 'imageFormation', 'syntheticView')}))
        scene = dict(room='room02s2', recipe=deepcopy(RECIPE), adoption=dict(
            effectiveRoom='room02s2', roomAdopted=True, petalsAdopted=False,
            petalsDrawEligible=False, blossomsAdopted=False, blossomsDrawEligible=False,
            requestedProceduralUri=RECIPE['uri'], proceduralRoom=dict(
                roomVertices=100, roomTriangles=50, decorationsAdopted=True)))
        profile['metadata']['scene'] = scene
        done['scene'] = deepcopy(scene)
        return profile, done, request

    def test_all_views_native_and_capture_admitted_as_distinct_routes(self):
        routes = set()
        for case in ('front', 'rear', 'left', 'right'):
            profile, done, request = self.fixture(case)
            validate_native_recipe(profile, done, request)
            routes.add(camera_route(request))
        self.assertEqual(len(routes), 4)
        self.assertNotIn(camera_route({}), routes)

    def test_relabeling_both_request_and_completion_cannot_change_rendered_view(self):
        profile, done, request = self.fixture()
        done['diagnosticView'] = request['diagnosticView'] = case_identity('front')
        with self.assertRaisesRegex(ValueError, 'retired yawRadians'):
            validate_native_recipe(profile, done, request)

    def test_each_generator_dimension_is_bound(self):
        for field, value in [('yawRadians', [0.] * 5), ('headHeightM', 1.6),
                             ('eyeOffsetsM', [-.03, .03]), ('yawBoundariesSeconds', [1., 2., 3., 4.]),
                             ('revision', True), ('yawRadians', [float('nan')] * 5)]:
            profile, done, request = self.fixture()
            profile['identity']['syntheticView']['generator'][field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                validate_evidence(profile, done, request)

    def test_capture_required_and_cannot_be_borrowed_from_another_view(self):
        for mutation in ('missing', 'yaw', 'extent', 'renderer'):
            profile, done, request = self.fixture()
            captured = done['captureRenderInputs']
            if mutation == 'missing': del done['captureRenderInputs']
            if mutation == 'yaw': captured['syntheticView']['generator']['yawRadians'] = [0.] * 5
            if mutation == 'extent': captured['outputExtent']['width'] = 32
            if mutation == 'renderer': captured['renderer'] += 1
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                validate_evidence(profile, done, request)

    def test_scope_and_case_identity_fail_closed(self):
        for key, value in [('room', 'room02s1'), ('profileWindows', 40), ('profileWindows', True),
                           ('schema', 'mdojoxr.questAutomationRequest.v3'),
                           ('diagnosticView', None), ('diagnosticView', case_identity('left') | {'extra': 1}),
                           ('diagnosticView', {'schema': 'mdojoxr.questDiagnosticView.v1', 'case': 'unknown'})]:
            _, _, request = self.fixture()
            request[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError): validate_request(request)

    def test_initial_camera_must_acquire_neutral_room_anchor(self):
        profile, done, request = self.fixture('rear')
        view = profile['identity']['syntheticView']
        view['generator']['yawRadians'][0] = view['generator']['yawRadians'][1]
        done['captureRenderInputs']['syntheticView'] = deepcopy(view)
        with self.assertRaisesRegex(ValueError, 'retired yawRadians'):
            validate_evidence(profile, done, request)

    def test_native_completion_must_agree(self):
        profile, done, request = self.fixture()
        done['diagnosticView'] = case_identity('left')
        with self.assertRaises(ValueError): validate_evidence(profile, done, request)
        del done['diagnosticView']
        with self.assertRaises(ValueError): validate_evidence(profile, done, request)

    def test_room03a_spatial_views_bind_pitch_height_translation_and_capture(self):
        from quest_diagnostic_view import SPATIAL
        from room03a_identity_contract import fixture as room03a_scene, animation_fixture
        from quest_room03a import RECIPE as room03a_recipe
        for case, (yaw, pitch, height, offset) in SPATIAL.items():
            profile, done, request = self.fixture('front')
            request.update(room='room03a', room03aRecipe=deepcopy(room03a_recipe), diagnosticView=case_identity(case))
            del request['room02sRecipe']
            profile['metadata']['scene'] = room03a_scene()
            done.update(animation_fixture())
            done.update(diagnosticView=case_identity(case))
            generator = profile['identity']['syntheticView']['generator']
            generator.update(revision=2, pitchRadians=pitch, headHeightM=height,
                             headOffsetM=offset, yawRadians=[0.] + [yaw]*4)
            done['captureRenderInputs']['syntheticView'] = deepcopy(profile['identity']['syntheticView'])
            validate_native_recipe(profile, done, request)
            self.assertIn('room03a-'+case, camera_route(request))
            for key, value in [('pitchRadians', pitch+.1), ('headOffsetM', [0, 0] if offset != [0, 0] else [1, 0]),
                               ('headHeightM', height+.1), ('revision', 1)]:
                changed=deepcopy(profile);changed['identity']['syntheticView']['generator'][key]=value
                with self.subTest(case=case, key=key), self.assertRaises(ValueError):
                    validate_evidence(changed, done, request)
            wrong=deepcopy(request);wrong['room']='room02s2'
            with self.assertRaises(ValueError):validate_request(wrong)

    def test_legacy_remains_unlabeled_and_cannot_claim_new_view(self):
        profile, done, request = self.fixture()
        del request['diagnosticView']
        with self.assertRaises(ValueError): validate_evidence(profile, done, request)
        del done['diagnosticView']
        validate_evidence(profile, done, request)


if __name__ == '__main__':
    unittest.main()
