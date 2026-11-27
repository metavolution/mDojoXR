"""Room02s live identity admission; legacy benchmark schemas remain separate."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from quest_room02s1 import RECIPE, URI, validate_scene, validate_request


class Room02sIdentityContract(unittest.TestCase):
    def scene(self):
        return {'room': 'room02s1', 'recipe': deepcopy(RECIPE), 'adoption': {
            'effectiveRoom': 'room02s1', 'roomAdopted': True,
            'petalsAdopted': False, 'petalsDrawEligible': False,
            'blossomsAdopted': False, 'blossomsDrawEligible': False,
            'requestedProceduralUri': URI, 'proceduralRoom': {
                'roomVertices': 100, 'roomTriangles': 50, 'decorationsAdopted': True}}}

    def test_fixed_request(self):
        request = {'schema': 'mdojoxr.questAutomationRequest.v4', 'room': 'room02s1',
                   'room02sRecipe': deepcopy(RECIPE), 'graphicsDetail': 'high',
                   'eyeResolution': 'panel', 'eyeScale': 'native', 'sceneScale': 'native',
                   'room01sRenderRecipe': 'direct2'}
        validate_request(request)
        for field, value in [('graphicsDetail', 'low'), ('eyeResolution', 'recommended'),
                             ('room01sRenderRecipe', 'auto'), ('sceneScale', '0.75'),
                             ('schema', 'mdojoxr.questAutomationRequest.v7')]:
            altered = deepcopy(request)
            altered[field] = value
            with self.assertRaises(ValueError):
                validate_request(altered)

    def test_adopted(self):
        validate_scene(self.scene())

    def test_substitution(self):
        for field, value in [('revision', 2), ('revision', True), ('uri', URI + '&seed=7'),
                             ('floor', 'plain')]:
            with self.subTest(field=field, value=value):
                scene = self.scene()
                scene['recipe'][field] = value
                with self.assertRaises(ValueError):
                    validate_scene(scene)

    def test_fallback(self):
        for field, value in [('effectiveRoom', 'deck-fallback'), ('roomAdopted', False),
                             ('roomAdopted', 1), ('requestedProceduralUri', URI + '&mode=pbr')]:
            scene = self.scene()
            scene['adoption'][field] = value
            with self.assertRaises(ValueError):
                validate_scene(scene)

    def test_incomplete_geometry(self):
        for field, value in [('roomVertices', 0), ('roomTriangles', True),
                             ('roomTriangles', 2**32), ('decorationsAdopted', False)]:
            scene = self.scene()
            scene['adoption']['proceduralRoom'][field] = value
            with self.assertRaises(ValueError):
                validate_scene(scene)


if __name__ == '__main__':
    unittest.main()
