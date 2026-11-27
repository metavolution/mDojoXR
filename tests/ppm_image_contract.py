#!/usr/bin/env python3
"""Canonical P6 bytes plus preserved screenshot/health reader contracts."""
from dataclasses import FrozenInstanceError
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import check_preview_capture_health as health
import check_screenshot_smoke as smoke
import ppm_image


class PpmImageContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/ppm-image-contract'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / 'capture.ppm'
        self.pixels = bytes(range(27))

    def same_pixels(self, raw):
        self.path.write_bytes(raw)
        canonical = ppm_image.decode_ppm(raw)
        screenshot = smoke.read_ppm(self.path)
        width, height, pixels = health.read_ppm(self.path)
        self.assertEqual(canonical, screenshot)
        self.assertEqual((width, height, pixels), (canonical.width, canonical.height, canonical.pixels))
        return canonical

    def rejects_everywhere(self, raw):
        self.path.write_bytes(raw)
        for operation in (lambda: ppm_image.decode_ppm(raw), lambda: smoke.decode_ppm(raw),
                          lambda: smoke.read_ppm(self.path), lambda: health.read_ppm(self.path)):
            with self.assertRaises(ValueError):
                operation()

    def test_valid_comment_rich_header_cannot_exhaust_python_stack(self):
        raw = b'P6\n' + b'# capture metadata\r\n' * 2000 + b'3 3\n255\n' + self.pixels
        self.assertEqual(self.same_pixels(raw).pixels, self.pixels)

    def test_header_uses_ascii_whitespace_consistently(self):
        for separator in b' \t\r\n\v\f':
            with self.subTest(separator=separator):
                gap = bytes([separator])
                raw = gap.join((b'P6', b'3', b'3', b'255')) + gap + self.pixels
                self.assertEqual(self.same_pixels(raw).pixels, self.pixels)

    def test_raster_whitespace_and_comment_bytes_are_preserved(self):
        for separator in b' \t\r\n\v\f':
            for first in (9, 10, 13, 32, 35, 133, 160):
                with self.subTest(separator=separator, first=first):
                    pixels = bytes([first]) + self.pixels[1:]
                    raw = b'P6\n3 3\n255' + bytes([separator]) + pixels
                    self.assertEqual(self.same_pixels(raw).pixels, pixels)

    def test_non_ascii_header_separators_fail_in_every_consumer(self):
        for separator in (28, 29, 30, 31, 133, 160):
            for raw in (b'P6' + bytes([separator]) + b'3 3\n255\n' + self.pixels,
                        b'P6\n3' + bytes([separator]) + b'3\n255\n' + self.pixels,
                        b'P6\n3 3\n255' + bytes([separator]) + self.pixels):
                with self.subTest(separator=separator, header=raw[:16]):
                    self.rejects_everywhere(raw)

    def test_malformed_headers_and_body_lengths_remain_rejected(self):
        for raw in (b'', b'P3\n3 3\n255\n' + self.pixels,
                    b'P6\n', b'P6\n# unfinished comment',
                    b'P6\n' + b'# metadata\n' * 2000,
                    b'P6\n0 3\n255\n', b'P6\n-3 3\n255\n',
                    b'P6\nwrong 3\n255\n' + self.pixels,
                    b'P6\n3 3\n65535\n' + self.pixels,
                    b'P6\n3 3\n255\n' + self.pixels[:-1],
                    b'P6\n3 3\n255\n' + self.pixels + b'\0',
                    b'P6\n3 3\n255\n\n' + self.pixels):
            with self.subTest(header=raw[:24], length=len(raw)):
                self.rejects_everywhere(raw)

    def test_health_neighbourhood_policy_stays_outside_generic_decode(self):
        for width, height in ((1, 1), (2, 1), (2, 2), (2, 3), (3, 2)):
            raw = f'P6\n{width} {height}\n255\n'.encode() + bytes(width * height * 3)
            self.path.write_bytes(raw)
            image = smoke.read_ppm(self.path)
            self.assertEqual((image.width, image.height), (width, height))
            with self.assertRaises(ValueError):
                health.read_ppm(self.path)
        self.same_pixels(b'P6\n3 3\n255\n' + self.pixels)

    def test_existing_screenshot_public_image_api_is_preserved(self):
        raw = b'P6\n3 3\n255\n' + self.pixels
        image = smoke.decode_ppm(raw)
        self.assertIsInstance(image, smoke.PpmImage)
        self.assertEqual(image, smoke.PpmImage(3, 3, self.pixels))
        with self.assertRaises(FrozenInstanceError):
            image.width = 9

    def test_each_path_reader_observes_one_byte_snapshot(self):
        raw = b'P6\n3 3\n255\n' + self.pixels
        for read in (smoke.read_ppm, health.read_ppm):
            with patch.object(Path, 'read_bytes', return_value=raw) as snapshot:
                read(self.path)
                snapshot.assert_called_once_with()

    def test_missing_file_remains_a_filesystem_error(self):
        for read in (ppm_image.read_ppm, smoke.read_ppm, health.read_ppm):
            with self.assertRaises(FileNotFoundError):
                read(self.path)


if __name__ == '__main__':
    unittest.main()
