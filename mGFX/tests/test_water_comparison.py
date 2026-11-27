#!/usr/bin/env python3
"""Behavioral tests for frozen water comparison qualification."""

import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / 'mGFX/tools/check_water_comparison.py'
spec = importlib.util.spec_from_file_location('water_comparison', SCRIPT)
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)


def capture(samples=1):
    pipeline = {'shaders': {stage: {'byteCount': 4, 'sha256': 'a' * 64}
                            for stage in ('vertex', 'fragment')},
                'specialization': {'enabledEffects0To63': '0000000000000000',
                                   'enabledEffects64To67': 0, 'softwareSrgbEncode': True}}
    return {
        'schema': 'water-methods-capture-v1',
        'submissionSerial': 11,
        'imageWidth': 800, 'imageHeight': 600,
        'submissionPresentation': {'targetGeneration': 5, 'sceneExtent': [800, 600],
                                   'outputExtent': [800, 600], 'sceneSamples': samples,
                                   'translucentSamples': samples},
        'comparison': {
            'schema': 'water-methods-comparison-v2', 'submissionSerial': 11,
            'targetGeneration': 5, 'renderSequence': 18, 'paused': True,
            'renderMode': 'uniform', 'transport': 'host', 'particleMode': 'surface',
            'waterLook': 'physics', 'opticalDebug': 'off', 'exposure': 1.0,
            'output': {'targetGeneration': 5,
                       'displayCore': {'targetGeneration': 5, 'manualExposure': 1.0,
                                       'toneMapCurveId': 0, 'bloomStrength': 0.0,
                                       'vignetteStrength': 0.0, 'vignetteInner': 0.0,
                                       'vignetteOuter': 1.0, 'fxaaStrength': 0.0,
                                       'fxaaEdgeThreshold': 0.1, 'fxaaEdgeThresholdMin': 0.1,
                                       'fxaaSubpix': 0.0, 'autoExposureEnabled': False,
                                       'autoExposureMinLogLum': -8.0, 'autoExposureMaxLogLum': 8.0},
                       'nativeColorFormat': 37, 'shaderSrgbEncode': True,
                       'attachmentSrgbEncodeKnown': True, 'attachmentSrgbEncode': False,
                       'composedImageAa': False, 'final': pipeline, 'composition': None},
            'hostFingerprint': 'fnv1a64:123456789abcdef0',
            'deviceFingerprint': 'fnv1a64:3456789abcdef012',
            'shaderFingerprint': 'fnv1a64:23456789abcdef01',
            'camera': {'view': list(range(16)), 'projection': list(range(16))},
            'tanks': [{'index': i, 'sourceGeneration': 3, 'observedTime': 1.25,
                       'sceneTime': 1.5, 'contentFingerprint': f'fnv1a64:{i + 1:016x}'}
                      for i in range(6)],
            'capture': {'mode': 'half', 'extent': [400, 300], 'mipLevels': 3,
                        'depthEncoding': 'scalar' if samples == 1 else 'sample-interval'},
        },
    }


def set_path(value, path, replacement):
    for key in path[:-1]:
        value = value[key]
    value[path[-1]] = replacement


class WaterComparisonTests(unittest.TestCase):
    def setUp(self):
        self.left = capture(1)
        self.right = capture(4)
        self.right['submissionSerial'] = self.right['comparison']['submissionSerial'] = 91
        self.right['submissionPresentation']['targetGeneration'] = 17
        self.right['comparison']['targetGeneration'] = 17
        self.right['comparison']['output']['targetGeneration'] = 17
        self.right['comparison']['output']['displayCore']['targetGeneration'] = 17
        self.right['comparison']['renderSequence'] = 77
        for tank in self.right['comparison']['tanks']:
            tank['sourceGeneration'] = 99

    def test_matching_local_identifiers_can_differ(self):
        report = checker.check_pair(self.left, self.right)
        self.assertEqual(report['status'], 'matched')
        self.assertEqual(report['samples'], [1, 4])
        self.assertEqual(checker.check_pair(self.right, self.left)['samples'], [4, 1])

    def test_one_field_negative_controls(self):
        changes = [
            (['schema'], 'unknown'),
            (['submissionSerial'], 12),
            (['submissionPresentation', 'targetGeneration'], 6),
            (['submissionPresentation', 'sceneExtent'], [799, 600]),
            (['submissionPresentation', 'outputExtent'], [799, 600]),
            (['submissionPresentation', 'sceneSamples'], 4),
            (['submissionPresentation', 'translucentSamples'], 4),
            (['submissionPresentation', 'translucentSamples'], True),
            (['comparison'], None),
            (['comparison', 'schema'], 'unknown'),
            (['comparison', 'submissionSerial'], 0),
            (['comparison', 'targetGeneration'], 9),
            (['comparison', 'renderSequence'], False),
            (['comparison', 'paused'], 1),
            (['comparison', 'renderMode'], 'opaque-msaa'),
            (['comparison', 'transport'], 'external'),
            (['comparison', 'particleMode'], 'particles'),
            (['comparison', 'waterLook'], 'surface'),
            (['comparison', 'opticalDebug'], 'on'),
            (['comparison', 'exposure'], float('nan')),
            (['comparison', 'exposure'], float('inf')),
            (['comparison', 'exposure'], 10 ** 1000),
            (['comparison', 'exposure'], 0),
            (['comparison', 'exposure'], 2),
            (['comparison', 'output', 'targetGeneration'], 6),
            (['comparison', 'output', 'displayCore', 'targetGeneration'], 6),
            (['comparison', 'output', 'displayCore', 'manualExposure'], 2),
            (['comparison', 'output', 'displayCore', 'autoExposureEnabled'], True),
            (['comparison', 'output', 'displayCore', 'fxaaStrength'], float('nan')),
            (['comparison', 'output', 'displayCore', 'toneMapCurveId'], True),
            (['comparison', 'output', 'nativeColorFormat'], 0),
            (['comparison', 'output', 'attachmentSrgbEncodeKnown'], False),
            (['comparison', 'output', 'attachmentSrgbEncode'], True),
            (['comparison', 'output', 'final', 'shaders', 'vertex', 'byteCount'], 3),
            (['comparison', 'output', 'final', 'shaders', 'fragment', 'sha256'], 'A' * 64),
            (['comparison', 'output', 'final', 'specialization', 'enabledEffects0To63'], '0' * 15),
            (['comparison', 'output', 'final', 'specialization', 'enabledEffects64To67'], True),
            (['comparison', 'output', 'final', 'specialization', 'enabledEffects64To67'], 16),
            (['comparison', 'output', 'final', 'specialization', 'softwareSrgbEncode'], False),
            (['comparison', 'output', 'composition'], {}),
            (['comparison', 'output', 'composedImageAa'], True),
            (['comparison', 'hostFingerprint'], 'fnv1a64:0000000000000000'),
            (['comparison', 'hostFingerprint'], 'fnv1a64:123456789ABCDEF0'),
            (['comparison', 'deviceFingerprint'], 'fnv1a64:0000000000000000'),
            (['comparison', 'deviceFingerprint'], 'fnv1a64:1111111111111111'),
            (['comparison', 'shaderFingerprint'], 'fnv1a64:1111111111111111'),
            (['comparison', 'camera', 'view'], [0] * 15),
            (['comparison', 'camera', 'view', 0], float('-inf')),
            (['comparison', 'camera', 'projection', 0], 42),
            (['comparison', 'tanks', 1, 'index'], 0),
            (['comparison', 'tanks', 0, 'sourceGeneration'], True),
            (['comparison', 'tanks', 0, 'observedTime'], -1),
            (['comparison', 'tanks', 0, 'sceneTime'], 1.6),
            (['comparison', 'tanks', 0, 'contentFingerprint'], 'fnv1a64:0000000000000002'),
            (['comparison', 'capture', 'mode'], 'full-reference'),
            (['comparison', 'capture', 'extent'], [401, 300]),
            (['comparison', 'capture', 'mipLevels'], 4),
            (['comparison', 'capture', 'depthEncoding'], 'sample-interval'),
        ]
        for path, value in changes:
            with self.subTest(path=path, value=value):
                changed = copy.deepcopy(self.left)
                set_path(changed, path, value)
                with self.assertRaises(ValueError):
                    checker.check_pair(changed, self.right)

    def test_missing_fields_and_bad_shapes(self):
        paths = [(['comparison'], 'renderMode'), (['comparison'], 'tanks'),
                 (['comparison'], 'deviceFingerprint'),
                 (['comparison', 'capture'], 'extent'),
                 (['submissionPresentation'], 'translucentSamples')]
        for parent, key in paths:
            with self.subTest(key=key):
                changed = copy.deepcopy(self.left)
                obj = changed
                for part in parent:
                    obj = obj[part]
                del obj[key]
                with self.assertRaises(ValueError):
                    checker.check_pair(changed, self.right)
        for tanks in ([], [None] * 6, self.left['comparison']['tanks'][:5]):
            changed = copy.deepcopy(self.left)
            changed['comparison']['tanks'] = tanks
            with self.assertRaises(ValueError):
                checker.check_pair(changed, self.right)

    def test_capture_layout_policy_on_both_sides(self):
        for key, invalid in (('extent', [399, 300]), ('mipLevels', 2)):
            with self.subTest(invalid=key):
                left, right = copy.deepcopy(self.left), copy.deepcopy(self.right)
                for document in (left, right):
                    document['comparison']['capture'][key] = invalid
                with self.assertRaises(ValueError):
                    checker.check_pair(left, right)

        cases = [('half', [5, 3], [2, 1], 2),
                 ('half', [1, 1], [1, 1], 1),
                 ('full-reference', [3, 1], [3, 1], 2),
                 ('full-reference', [1, 1], [1, 1], 1),
                 ('full-reference', [5, 7], [5, 7], 3)]
        for mode, scene, extent, mips in cases:
            with self.subTest(mode=mode, scene=scene):
                left, right = copy.deepcopy(self.left), copy.deepcopy(self.right)
                for document in (left, right):
                    document['submissionPresentation']['sceneExtent'] = scene
                    document['comparison']['capture'].update(
                        mode=mode, extent=extent, mipLevels=mips)
                self.assertEqual(checker.check_pair(left, right)['status'], 'matched')

    def test_output_encoding_policy_on_both_sides(self):
        for native, attachment, shader in ((999, False, True), (43, False, True),
                                           (37, True, False), (43, True, True),
                                           (37, False, False)):
            with self.subTest(native=native, attachment=attachment, shader=shader):
                left, right = copy.deepcopy(self.left), copy.deepcopy(self.right)
                for document in (left, right):
                    output = document['comparison']['output']
                    output.update(nativeColorFormat=native, attachmentSrgbEncode=attachment,
                                  shaderSrgbEncode=shader)
                    output['final']['specialization']['softwareSrgbEncode'] = shader
                with self.assertRaises(ValueError):
                    checker.check_pair(left, right)
        left, right = copy.deepcopy(self.left), copy.deepcopy(self.right)
        for document in (left, right):
            output = document['comparison']['output']
            output['composedImageAa'] = True
            output['composition'] = copy.deepcopy(output['final'])
            output['composition']['specialization']['softwareSrgbEncode'] = False
        self.assertEqual(checker.check_pair(left, right)['status'], 'matched')
        for document in (left, right):
            document['comparison']['output']['composition']['specialization']['softwareSrgbEncode'] = True
        with self.assertRaises(ValueError):
            checker.check_pair(left, right)

    def test_historical_captures_rejected(self):
        for suffix in ('native', 'msaa4'):
            with (ROOT / f'screenshots/water-mode-translucent-1-{suffix}.json').open() as stream:
                old = json.load(stream)
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                checker.check_pair(old, self.right)

    def test_cli_rois_and_rejections(self):
        scratch = ROOT / 'build-slice-checks/water-comparison'
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as directory:
            paths = [Path(directory) / 'left.json', Path(directory) / 'right.json']
            for path, value in zip(paths, (self.left, self.right)):
                path.write_text(json.dumps(value), encoding='utf-8')
            base = [sys.executable, '-B', str(SCRIPT), *(str(p) for p in paths)]
            def run(*args):
                return subprocess.run(base + list(args), capture_output=True, text=True, check=False)
            ok = run('--roi', 'shallow:0,0,100,100', '--roi', 'particles:700,500,100,100')
            self.assertEqual(ok.returncode, 0, ok.stderr)
            self.assertEqual(json.loads(ok.stdout)['status'], 'matched')
            for options in [(), ('--roi', 'shallow:0,0,1,1'),
                            ('--roi', 'shallow:0,0,1,1', '--roi', 'particles:800,0,1,1'),
                            ('--roi', 'shallow:0,0,0,1', '--roi', 'particles:0,0,1,1'),
                            ('--roi', 'shallow:-1,0,1,1', '--roi', 'particles:0,0,1,1'),
                            ('--roi', 'shallow:0,0,1,1', '--roi', 'shallow:0,0,1,1',
                             '--roi', 'particles:0,0,1,1')]:
                with self.subTest(options=options):
                    result = run(*options)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('rejected:', result.stderr)
                    self.assertNotIn('Traceback', result.stderr)
            paths[0].write_text('{"schema": "a", "schema": "b"}', encoding='utf-8')
            result = run('--roi', 'shallow:0,0,1,1', '--roi', 'particles:0,0,1,1')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('duplicate JSON field', result.stderr)
            self.assertNotIn('Traceback', result.stderr)


if __name__ == '__main__':
    unittest.main()
