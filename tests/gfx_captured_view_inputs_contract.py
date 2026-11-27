"""CPU-only checks for captured packed view inputs and stereo integration."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from gfx_captured_view_inputs import SCHEMA, SCOPE, validate_captured_view_inputs
from gfx_capture_render_inputs import validate_capture_render_inputs
from material_texture_assignments_contract import recipe_snapshot


def captured_view_fixture(view_count=1):
    return {'schema': SCHEMA, 'scope': SCOPE, 'viewCount': view_count,
            'resourceViewSlot': 0, 'capturedEyeIndex': 0, 'rendererSeconds': 1.25,
            'packedViewProjection': [float(i) / 4 for i in range(16)],
            'eyePosition': [1.0, 2.0, -3.0], 'keyDirection': [0.2, 0.9, -0.3],
            'keyRadiance': [3.0, 2.0, 1.0], 'packedFill': [0, 16777216.0],
            'backgroundAtmosphere': [float(i) / 8 for i in range(16)],
            'meshAtmosphere': [float(i) / 16 for i in range(16)]}


class CapturedViewInputsContract(unittest.TestCase):
    def test_valid_identity_is_independent_and_records_changed_values(self):
        source = captured_view_fixture()
        accepted = validate_captured_view_inputs(source, view_count=1)
        self.assertEqual(accepted, source)
        source['keyRadiance'][0] += 0.25
        self.assertNotEqual(accepted, source)
        changed = validate_captured_view_inputs(source, view_count=1)
        self.assertNotEqual(accepted, changed)
        for field in ('keyDirection', 'packedFill', 'backgroundAtmosphere', 'meshAtmosphere'):
            variant = captured_view_fixture()
            variant[field][0] += 1
            self.assertNotEqual(accepted, validate_captured_view_inputs(variant, view_count=1))
        stereo = captured_view_fixture(2)
        stereo['resourceViewSlot'] = 1
        self.assertEqual(validate_captured_view_inputs(stereo, view_count=2), stereo)

    def test_bad_envelope_and_foreign_view_fail_closed(self):
        for field, value in [('schema', 'wrong'), ('scope', 'wrong'), ('viewCount', True),
                             ('viewCount', 2), ('viewCount', 0), ('resourceViewSlot', True),
                             ('resourceViewSlot', -1), ('resourceViewSlot', 2),
                             ('capturedEyeIndex', True), ('capturedEyeIndex', 1),
                             ('rendererSeconds', True), ('rendererSeconds', -1),
                             ('rendererSeconds', float('nan')), ('rendererSeconds', float('inf')),
                             ('rendererSeconds', 10**400)]:
            broken = captured_view_fixture()
            broken[field] = value
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                validate_captured_view_inputs(broken, view_count=1)
        for value in (None, [], {}, captured_view_fixture() | {'extra': 0}):
            with self.subTest(value=value), self.assertRaises(ValueError):
                validate_captured_view_inputs(value, view_count=1)
        for view_count in (True, 0, 3):
            with self.subTest(view_count=view_count), self.assertRaises(ValueError):
                validate_captured_view_inputs(captured_view_fixture(), view_count=view_count)
        missing = captured_view_fixture()
        del missing['eyePosition']
        with self.assertRaises(ValueError):
            validate_captured_view_inputs(missing, view_count=1)

    def test_arrays_and_packed_fill_are_strict(self):
        fields = ('packedViewProjection', 'eyePosition', 'keyDirection', 'keyRadiance',
                  'packedFill', 'backgroundAtmosphere', 'meshAtmosphere')
        for field in fields:
            for bad in (True, float('nan'), float('inf'), 3.5e38, -(10**400)):
                broken = captured_view_fixture()
                broken[field][0] = bad
                with self.subTest(field=field, bad=bad), self.assertRaises(ValueError):
                    validate_captured_view_inputs(broken, view_count=1)
            broken = captured_view_fixture()
            broken[field] = broken[field][:-1]
            with self.subTest(field=field, bad='length'), self.assertRaises(ValueError):
                validate_captured_view_inputs(broken, view_count=1)
            broken[field] = tuple(captured_view_fixture()[field])
            with self.subTest(field=field, bad='non-json-array'), self.assertRaises(ValueError):
                validate_captured_view_inputs(broken, view_count=1)
        for bad in (-1, 1.5, 16777217, float('inf')):
            broken = captured_view_fixture()
            broken['packedFill'][0] = bad
            with self.subTest(fill=bad), self.assertRaises(ValueError):
                validate_captured_view_inputs(broken, view_count=1)
        valid = captured_view_fixture()
        valid['rendererSeconds'] = -0.0
        valid['keyRadiance'][0] = 3.4028234663852886e38
        self.assertEqual(validate_captured_view_inputs(valid, view_count=1), valid)

    def test_stereo_envelope_retains_old_checks_and_optional_record(self):
        profile = recipe_snapshot('captured-view-fixture', 'direct4')['profile']
        identity = profile['identity']
        captured = dict(schema='captured-render-inputs-v1', eye=0,
                        renderer=identity['renderer'], views=2,
                        sceneExtent=deepcopy(identity['sceneExtent']),
                        outputExtent=dict(width=identity['width'], height=identity['height']),
                        **{key: deepcopy(identity[key]) for key in
                           ('renderRecipe', 'imageFormation', 'syntheticView')})
        done = {'captureRenderInputs': captured}
        self.assertEqual(validate_capture_render_inputs(profile, done, required=True), captured)
        captured['viewInputs'] = captured_view_fixture(2)
        self.assertEqual(validate_capture_render_inputs(profile, done, required=True), captured)
        captured['viewInputs']['viewCount'] = 1
        with self.assertRaises(ValueError):
            validate_capture_render_inputs(profile, done, required=True)
        captured['viewInputs'] = captured_view_fixture(2)
        captured['renderer'] += 1
        with self.assertRaises(ValueError):
            validate_capture_render_inputs(profile, done, required=True)


if __name__ == '__main__':
    unittest.main()
