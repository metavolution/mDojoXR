"""Synthetic evidence schema tests, deliberately not native rendering evidence."""
import copy
from pathlib import Path
import sys
import struct
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import quest_room03a as room
from quest_scene_identity import validate_scene_identity
from quest_render_recipe import validate_recipe_request


def fixture():
    hashes = {key: '1'*64 for key in room.HASH_FIELDS}
    cpu = dict(uniqueTriangles=100, expandedTriangles=200, instances=10, textureBytes=4096,
               transientBytes=8192, work=1000, nodes=0, edges=0, materials=2,
               dynamicInstances=4, requestedFeatures=3, admittedFeatures=3, saturated=False)
    return dict(room='room03a', recipe=copy.deepcopy(room.RECIPE), adoption=dict(
        effectiveRoom='room03a', requestedProceduralUri=room.URI, roomAdopted=True,
        petalsAdopted=False, petalsDrawEligible=False, blossomsAdopted=False, blossomsDrawEligible=False,
        procedural2a=dict(schema='mdojoxr.room03a.generation.v1', **hashes,
                          textureSha256=['2'*64], cpu=cpu, native=dict(staticBatches=2,
                          dynamicBatches=1, replayItems=4, replayItemLimit=128,
                          scope='environment-pre-cull-main-pass-per-eye-including-floor'))))


def animation_fixture(windows=1):
    steps = windows * 1080 + 120
    step = steps - 80
    return dict(scene=fixture(), steps=steps, sourceStepHz=72, profileWindows=windows,
        room03aAnimationCapture=dict(schema='mdojoxr.room03a.animationCapture.v1',
            clock='source-elapsed-render-f32-v1', completedStep=step,
            presentationTimeSeconds=struct.unpack('<f', struct.pack('<f', (step-1)/72.0))[0],
            animationSha256='1'*64))


class Identity(unittest.TestCase):
    def test_complete_schema(self):
        validate_scene_identity(fixture(), 'room03a')
        validate_recipe_request('room03a', 'direct4')

    def test_missing_every_required_fact(self):
        for path in [(), ('recipe',), ('adoption',), ('adoption', 'procedural2a'),
                     ('adoption', 'procedural2a', 'cpu'), ('adoption', 'procedural2a', 'native')]:
            source = fixture()
            target = source
            for key in path:
                target = target[key]
            for key in tuple(target):
                with self.subTest(path=path, key=key):
                    broken = copy.deepcopy(source)
                    dest = broken
                    for segment in path:
                        dest = dest[segment]
                    del dest[key]
                    with self.assertRaises(ValueError):
                        validate_scene_identity(broken, 'room03a')

    def test_substitution_and_budget(self):
        for mutate in (
            lambda s: s['adoption'].update(effectiveRoom='procedural-shell'),
            lambda s: s['adoption']['procedural2a'].update(outputSha256='bad'),
            lambda s: s['adoption']['procedural2a']['cpu'].update(instances=True),
            lambda s: s['adoption']['procedural2a']['cpu'].update(textureBytes=9*1024*1024),
            lambda s: s['adoption']['procedural2a']['native'].update(replayItems=129),
            lambda s: s['recipe'].update(uri=room.PREFIX+'unknown-v1'),
        ):
            value = fixture();mutate(value)
            with self.assertRaises(ValueError):
                validate_scene_identity(value, 'room03a')

    def test_animation_capture(self):
        for windows in (1, 2, 5):
            room.validate_animation_capture(animation_fixture(windows))
        source = animation_fixture()
        for key in source['room03aAnimationCapture']:
            broken = copy.deepcopy(source)
            del broken['room03aAnimationCapture'][key]
            with self.subTest(missing=key), self.assertRaises(ValueError):
                room.validate_animation_capture(broken)
        for key, value in [('completedStep', True), ('completedStep', 1121),
                           ('presentationTimeSeconds', True), ('presentationTimeSeconds', float('nan')),
                           ('presentationTimeSeconds', float('inf')), ('presentationTimeSeconds', -1),
                           ('presentationTimeSeconds', 1119/72.0),
                           ('animationSha256', '2'*64), ('clock', 'wall-time')]:
            broken = copy.deepcopy(source);broken['room03aAnimationCapture'][key] = value
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                room.validate_animation_capture(broken)
        for key, value in [('steps', 1201), ('steps', True), ('sourceStepHz', 90),
                           ('profileWindows', True), ('profileWindows', 0), ('profileWindows', 3), ('profileWindows', 40),
                           ('room03aAnimationCapture', None)]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                room.validate_animation_capture({**source, key:value})

    def test_native_request(self):
        request = dict(schema='mdojoxr.questAutomationRequest.v4', room=room.ROOM,
                       room03aRecipe=room.RECIPE, graphicsDetail='high', eyeResolution='panel',
                       eyeScale='native', sceneScale='native', room01sRenderRecipe='direct4')
        room.validate_requested_scene(fixture(), request)
        for key, value in [('graphicsDetail','low'), ('eyeScale','0.5'), ('room01sRenderRecipe','direct2')]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                room.validate_request({**request, key:value})


if __name__ == '__main__':
    unittest.main()
