#!/usr/bin/env python3
"""Synthetic image tests for metadata-gated water comparisons."""

import copy
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

from PIL import Image

from test_water_comparison import ROOT, SCRIPT, capture, checker


def identity(data):
    h = 14695981039346656037
    for byte in struct.pack('<Q', len(data)) + data:
        h = ((h ^ byte) * 1099511628211) & 0xffffffffffffffff
    return f'fnv1a64:{h:016x}'


class WaterComparisonImagesTests(unittest.TestCase):
    def setUp(self):
        scratch = ROOT / 'build-slice-checks/water-comparison-images'
        scratch.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=scratch)
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.paths = [self.directory / 'left.json', self.directory / 'right.json']
        self.docs = [capture(1), capture(4)]
        self.rois = {'shallow': [1, 1, 3, 2], 'particles': [0, 0, 1, 1]}
        for doc in self.docs:
            doc['imageWidth'], doc['imageHeight'] = 4, 3
            doc['submissionPresentation']['sceneExtent'] = [4, 3]
            doc['submissionPresentation']['outputExtent'] = [4, 3]
            doc['comparison']['capture'].update(extent=[2, 1], mipLevels=2)
        for index in range(2):
            self.write_image(index)

    def write_image(self, index, mode='RGBA', size=(4, 3), pixel=None):
        path = self.directory / f'image{index}.png'
        with Image.new(mode, size, (10, 20, 30, 40) if mode == 'RGBA' else (10, 20, 30)) as image:
            if pixel:
                image.putpixel(pixel[0], pixel[1])
            image.save(path)
        self.bind(index, path.read_bytes())

    def bind(self, index, data):
        path = self.directory / f'image{index}.png'
        path.write_bytes(data)
        self.docs[index]['capturedImage'] = {'file': path.name, 'format': 'png-rgba8',
            'width': 4, 'height': 3, 'fileBytes': len(data),
            'fingerprintAlgorithm': 'fnv1a64-size-prefixed-v1', 'contentFingerprint': identity(data)}

    def compare(self):
        return checker.compare_images(*self.docs, *self.paths, self.rois)

    def test_exact_identity_and_single_rgb_and_alpha_difference(self):
        result = self.compare()
        self.assertEqual(result['metrics']['shallow'], {'pixelCount': 6,
            'rgbMeanAbsoluteError8': 0.0, 'rgbMaxAbsoluteError8': 0,
            'changedRgbPixels': 0, 'alphaMeanAbsoluteError8': 0.0,
            'alphaMismatchPixels': 0, 'changedRgbBoundingBox': None})
        self.write_image(1, pixel=((2, 1), (13, 14, 30, 48)))
        result = self.compare()['metrics']
        self.assertEqual(result['shallow']['rgbMeanAbsoluteError8'], 0.5)
        self.assertEqual(result['shallow']['rgbMaxAbsoluteError8'], 6)
        self.assertEqual(result['shallow']['changedRgbPixels'], 1)
        self.assertEqual(result['shallow']['changedRgbBoundingBox'], [2, 1, 3, 2])
        self.assertEqual(result['shallow']['alphaMeanAbsoluteError8'], 8 / 6)
        self.assertEqual(result['shallow']['alphaMismatchPixels'], 1)
        self.assertEqual(result['particles']['changedRgbPixels'], 0)
        self.write_image(1, pixel=((2, 1), (10, 20, 30, 48)))
        only_alpha = self.compare()['metrics']['shallow']
        self.assertEqual(only_alpha['changedRgbPixels'], 0)
        self.assertIsNone(only_alpha['changedRgbBoundingBox'])
        self.assertEqual(only_alpha['alphaMismatchPixels'], 1)

    def test_metadata_gate_precedes_open(self):
        self.docs[0]['comparison']['paused'] = False
        with mock.patch.object(checker.os, 'open', side_effect=AssertionError('opened image')):
            with self.assertRaises(ValueError):
                self.compare()

    def test_image_metadata_and_paths_rejected(self):
        original = copy.deepcopy(self.docs[0]['capturedImage'])
        invalid = [('file', '../image0.png'), ('file', '/tmp/image0.png'),
                   ('file', 'sub/image0.png'), ('file', 'sub\\image0.png'),
                   ('file', 'image0.jpg'), ('file', 'missing.png'), ('format', 'png-rgb8'),
                   ('width', 5), ('height', True), ('fileBytes', 0),
                   ('fileBytes', checker._MAX_FILE_BYTES + 1), ('fileBytes', original['fileBytes'] + 1),
                   ('fingerprintAlgorithm', 'other'), ('contentFingerprint', 'fnv1a64:' + 'A' * 16),
                   ('contentFingerprint', 'fnv1a64:' + '0' * 16)]
        for key, value in invalid:
            with self.subTest(key=key, value=value):
                self.docs[0]['capturedImage'] = dict(original, **{key: value})
                with self.assertRaises((ValueError, OSError)):
                    self.compare()
        self.docs[0]['capturedImage'] = original
        link = self.directory / 'link.png'
        link.symlink_to(self.directory / 'image0.png')
        self.docs[0]['capturedImage']['file'] = link.name
        with self.assertRaises((ValueError, OSError)):
            self.compare()

    def test_invalid_png_and_mismatched_images(self):
        self.write_image(0, mode='RGB')
        with self.assertRaises(ValueError):
            self.compare()
        self.write_image(0, size=(3, 3))
        with self.assertRaises(ValueError):
            self.compare()
        self.write_image(0)
        data = (self.directory / 'image0.png').read_bytes()
        for invalid in (b'not a png', data[:-5], data[:29] + bytes([data[29] ^ 1]) + data[30:]):
            with self.subTest(length=len(invalid)):
                self.bind(0, invalid)
                with self.assertRaises(ValueError):
                    self.compare()
        self.write_image(0)
        with (self.directory / 'image0.png').open('ab') as stream:
            stream.write(b'changed')
        with self.assertRaises(ValueError):
            self.compare()

    def test_pixel_and_roi_limits(self):
        for doc in self.docs:
            doc['imageWidth'], doc['imageHeight'] = 8000, 4001
            doc['submissionPresentation']['outputExtent'] = [8000, 4001]
            doc['capturedImage']['width'], doc['capturedImage']['height'] = 8000, 4001
        with self.assertRaises(ValueError):
            self.compare()
        for doc in self.docs:
            doc['imageWidth'], doc['imageHeight'] = 4, 3
            doc['submissionPresentation']['outputExtent'] = [4, 3]
            doc['capturedImage']['width'], doc['capturedImage']['height'] = 4, 3
        for roi in ({'shallow': [0, 0, 1, 1]}, {'shallow': [0, 0, 5, 1], 'particles': [0, 0, 1, 1]},
                    {'shallow': [0, 0, 1, 1], 'particles': [0, 0, True, 1]}):
            with self.subTest(roi=roi), self.assertRaises(ValueError):
                checker.compare_images(*self.docs, *self.paths, roi)

    def test_cli_image_mode_and_metadata_default(self):
        for path, doc in zip(self.paths, self.docs):
            path.write_text(json.dumps(doc), encoding='utf-8')
        base = [sys.executable, '-B', str(SCRIPT), *(str(path) for path in self.paths),
                '--roi', 'shallow:1,1,3,2', '--roi', 'particles:0,0,1,1']
        result = subprocess.run(base + ['--images'], capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)['metrics']['shallow']['pixelCount'], 6)
        (self.directory / 'image0.png').unlink()
        result = subprocess.run(base, capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('metrics', json.loads(result.stdout))
        result = subprocess.run(base + ['--images'], capture_output=True, text=True, check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('rejected:', result.stderr)
        self.assertNotIn('Traceback', result.stderr)


if __name__ == '__main__':
    unittest.main()
