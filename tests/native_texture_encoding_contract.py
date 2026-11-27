#!/usr/bin/env python3
"""Offline boundary contracts. Codec-failure doubles never produce fake blocks.

Real-codec integration is separate and requires explicitly supplied local tools.
Run with python3 tests/native_texture_encoding_contract.py from the repo root.
"""
from pathlib import Path
import json
import math
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from encode_style_native_textures import (encode_pilot, error_metrics, extract_blocks,
                                        load_toolchain, make_ktx2, read_png, read_bc7_decoded)
from export_style_native_sources import png_chunk, png_rgba, sha256_hex
from bake_style_materials import read_native_ktx2


class NativeEncodingContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-native-textures"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def write(self, name, data):
        path = self.root / name
        path.write_bytes(data)
        return path

    def test_png_exact_rgba_and_crc(self):
        pixels = bytes(range(24))
        path = self.write("carrier.png", png_rgba(3, 2, pixels))
        self.assertEqual(read_png(path), (3, 2, pixels))
        broken = bytearray(path.read_bytes()); broken[-1] ^= 1
        path.write_bytes(broken)
        with self.assertRaisesRegex(ValueError, "CRC"):
            read_png(path)

    def test_png_filters_and_rgb(self):
        import zlib
        # Independent encoder of PNG filters; exercise decoded RGB → RGBA.
        rows = [bytes([10+y, 30, 50, 13+y, 33, 55]) for y in range(5)]
        previous = bytes(6); filtered = bytearray()
        for kind, row in enumerate(rows):
            filtered.append(kind)
            for i, value in enumerate(row):
                left = row[i-3] if i >= 3 else 0
                up = previous[i]; corner = previous[i-3] if i >= 3 else 0
                predictions = [0, left, up, (left+up)//2]
                p = left+up-corner
                paeth = min((left, up, corner), key=lambda v: abs(p-v))
                prediction = predictions[kind] if kind < 4 else paeth
                filtered.append((value-prediction) & 255)
            previous = row
        data = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 5, 8, 2, 0, 0, 0)) +
                png_chunk(b"IDAT", zlib.compress(filtered)) + png_chunk(b"IEND", b""))
        expected = b"".join(row[i:i+3]+b"\xff" for row in rows for i in (0,3))
        self.assertEqual(read_png(self.write("rgb.png", data)), (2,5,expected))

    def test_ktx_complete_levels_alignment_and_format(self):
        # Container-only sentinel bytes, not an assertion of decodable BC7/ASTC.
        for codec, fmt in (("bc7", "bc7-unorm"), ("astc6x6", "astc-6x6-unorm")):
            levels = [bytes([i+1])*16 for i in range(3)]
            data = make_ktx2(codec, 4, levels)
            path = self.write(codec+".ktx2", data)
            f,w,h,flat,mips = read_native_ktx2(path, False)
            self.assertEqual((f,w,h,flat), (fmt,4,4,b"".join(levels)))
            offsets = [struct.unpack_from("<3Q",data,80+i*24)[0] for i in range(3)]
            self.assertEqual(offsets, sorted(offsets,reverse=True))
            self.assertTrue(all(x % 16 == 0 for x in offsets))
            self.assertEqual([(m['width'],m['height']) for m in mips], [(4,4),(2,2),(1,1)])
            with self.assertRaisesRegex(SystemExit,"color-space"):
                read_native_ktx2(path,True)
            with self.assertRaisesRegex(ValueError,"complete"):
                make_ktx2(codec,4,levels[:-1])
            with self.assertRaisesRegex(ValueError,"payload"):
                make_ktx2(codec,4,[b"",*levels[1:]])

    def test_wrong_codec_output_rejected(self):
        path = self.write("bad.astc",b"not a codec result")
        with self.assertRaises(ValueError):extract_blocks(path,"astc6x6",4,4)
        with self.assertRaises(ValueError):extract_blocks(path,"bc7",4,4)

    def test_bc7_separate_decoded_alpha_is_preserved(self):
        path = self.write("decoded.png", png_rgba(2, 1, bytes([10,20,30,255,40,50,60,255])))
        self.write("decoded_alpha.png", png_rgba(2, 1, bytes([7,7,7,255,9,9,9,255])))
        self.assertEqual(read_bc7_decoded(path), (2,1,bytes([10,20,30,7,40,50,60,9])))
        self.write("decoded_alpha.png", png_rgba(1,1,bytes([7,7,7,255])))
        with self.assertRaisesRegex(ValueError,"dimensions"):
            read_bc7_decoded(path)
        (self.root/"decoded_alpha.png").unlink()
        with self.assertRaises(OSError):read_bc7_decoded(path)

    def test_metrics_do_not_hide_corrupt_normals(self):
        a = bytes([128,128,255,255])*2
        m = error_metrics(a,a,"normal")
        self.assertEqual(m['channelMaxErrorBytes'],[0]*4)
        self.assertLess(m['normal']['maxDegrees'],1e-5)
        b = bytes([255,128,128,255])*2
        self.assertGreater(error_metrics(a,b,"normal")['normal']['meanDegrees'],89)
        self.assertTrue(math.isfinite(m['normal']['meanDegrees']))
        with self.assertRaises(ValueError):error_metrics(a,b[:-1],"normal")

    def failure_toolchain(self):
        # Failure harness: satisfies version probe, then exits without encoding.
        executable = self.write("encoder",b'#!/bin/sh\nif [ "$1" = "-version" ]; then echo "astcenc v5.4.0, failure-harness"; exit 0; fi\nexit 19\n')
        executable.chmod(0o755)
        entry = {'path':'encoder','sha256':sha256_hex(executable.read_bytes())}
        config = {'astc6x6':{**entry,'version':'5.4.0'},'bc7':{**entry,'version':'a'*40}}
        path = self.write("toolchain.json",json.dumps(config).encode())
        return path

    def test_binary_pin_required_before_invocation(self):
        path = self.failure_toolchain()
        config = json.loads(path.read_text());config['bc7']['sha256']='0'*64
        path.write_text(json.dumps(config))
        with self.assertRaisesRegex(ValueError,"digest mismatch"):load_toolchain(path)

    def test_existing_output_preserved(self):
        output = self.root/"accepted";output.mkdir()
        receipt = output/"encoding-receipt.json";receipt.write_text("previous complete receipt")
        with self.assertRaisesRegex(ValueError,"destination exists"):
            encode_pilot(ROOT/"assets/styles/cooked/manifest.json",output,self.root/"missing.json")
        self.assertEqual(receipt.read_text(),"previous complete receipt")

    def test_encoder_failure_never_publishes(self):
        import subprocess
        output = self.root/"candidate"
        with self.assertRaises(subprocess.CalledProcessError):
            encode_pilot(ROOT/"assets/styles/cooked/manifest.json",output,self.failure_toolchain(),256)
        self.assertFalse(output.exists())
        self.assertFalse(list(self.root.glob(".native-metal-*")))


if __name__ == "__main__":
    unittest.main()
