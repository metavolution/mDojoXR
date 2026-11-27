#!/usr/bin/env python3
"""Bitstream verifier contracts. Mock decoder outputs are labeled fixture evidence.

Optional real BC7 adapter checks: MDOJO_BC7_DECODER=/path/to/adapter python3 ...
Actual four-chain qualification is a separate CLI run with pinned real decoders.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

import native_metal_delivery_contract as fixtures
ROOT = fixtures.ROOT
sys.path.insert(0, str(ROOT / "tools"))
import check_native_metal_bitstream as bitstream
from check_native_metal_delivery import integrate
from export_style_native_sources import sha256_hex
from export_style_native_sources import png_rgba


class BitstreamContract(unittest.TestCase):
    def setUp(self):
        # Reuse the previous slice's bounded, explicitly sentinel catalog fixture.
        self.fixture = fixtures.DeliveryContract("runTest")
        self.fixture.setUp()
        f = self.fixture
        integrate(f.manifest, f.pilot, f.output)
        self.config = f.base / "decoders.json"
        self.config.write_text(json.dumps(f.receipt["toolchain"]))
        self.output = f.base / "decode"

    def tearDown(self):
        self.fixture.tearDown()

    def fake_decode(self, codec, tool, width, height, blocks, work, stem):
        color = bytes([128, 128, 255, 255]) if "normal" in stem else bytes([20, 60, 255, 255])
        return color * (width * height)

    def run_audit(self, decoder=None):
        f = self.fixture
        with patch.object(bitstream, "load_toolchain", return_value=f.receipt["toolchain"]), \
             patch.object(bitstream, "decode", side_effect=decoder or self.fake_decode):
            return bitstream.audit(f.output / "manifest.json", f.pilot, self.config, self.output)

    def assert_no_publication(self):
        self.assertFalse(self.output.exists())
        self.assertFalse(list(self.fixture.base.glob(".metal-decode-*")))

    def test_all_forty_mips_and_input_preservation(self):
        before = {p: sha256_hex(p.read_bytes()) for p in self.fixture.base.rglob("*") if p.is_file()}
        result = self.run_audit()
        self.assertEqual(result["status"], "fresh-decode-verified")
        self.assertEqual(sum(len(t["mips"]) for t in result["textures"]), 40)
        for p, digest in before.items(): self.assertEqual(sha256_hex(p.read_bytes()), digest)
        self.assertTrue((self.output / "decode-receipt.json").is_file())
        with self.assertRaisesRegex(ValueError, "destination exists"): self.run_audit()

    def test_mismatched_decode_and_decoder_failure_do_not_publish(self):
        def wrong(*args):
            data = bytearray(self.fake_decode(*args)); data[0] ^= 1; return bytes(data)
        with self.assertRaisesRegex(ValueError, "fresh decode differs"): self.run_audit(wrong)
        self.assert_no_publication()
        def failed(*args): raise subprocess.CalledProcessError(1, "fixture-failing-decoder")
        with self.assertRaises(subprocess.CalledProcessError): self.run_audit(failed)
        self.assert_no_publication()

    def test_bound_catalog_or_receipt_tampering_rejected(self):
        path = self.fixture.output / "manifest.json"
        saved = path.read_bytes(); path.write_bytes(saved + b" ")
        with self.assertRaisesRegex(ValueError, "unbound imported"): self.run_audit()
        self.assert_no_publication(); path.write_bytes(saved)
        path = self.fixture.pilot / "encoding-receipt.json"
        path.write_bytes(path.read_bytes() + b" ")
        with self.assertRaisesRegex(ValueError, "encoding receipt changed"): self.run_audit()
        self.assert_no_publication()

    def test_v2_full_channel_import_and_missing_contract_rejection(self):
        f = self.fixture
        f.receipt["schema"] = "mdojoxr.native-metal-encoding.v2"
        f.save_receipt()
        catalog = f.base / "v2-catalog"
        with self.assertRaisesRegex(ValueError, "full-channel"):
            integrate(f.manifest, f.pilot, catalog)
        self.assertFalse(catalog.exists())
        f.receipt["decodedPixelContract"] = "full-rgba8"
        for record in f.receipt["textures"]:
            if record["codec"] != "bc7": continue
            for level in range(10):
                dim = max(1,512 >> level)
                path = f.pilot / "work" / f"{record['textureId']}.bc7.mip{level:02d}_alpha.png"
                path.write_bytes(png_rgba(dim,dim,bytes([255])*dim*dim*4))
        f.save_receipt()
        integrate(f.manifest, f.pilot, catalog)
        f.output = catalog
        result = self.run_audit()
        self.assertEqual(result["status"], "fresh-decode-verified")


class AdapterContract(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("MDOJO_BC7_DECODER"), "optional isolated BC7 adapter not supplied")
    def test_real_adapter_crop_size_invalid_blocks_and_bad_dimensions(self):
        import tempfile
        binary = Path(os.environ["MDOJO_BC7_DECODER"]).resolve()
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as temporary:
            base = Path(temporary); source = base / "blocks"; output = base / "rgba"
            # Valid mode-6 zero endpoints, two blocks; cropped to a 5x3 image.
            source.write_bytes((b"\x40" + bytes(15)) * 2)
            command = [str(binary), "5", "3", str(source), str(output)]
            self.assertEqual(subprocess.run(command).returncode, 0)
            self.assertEqual(output.read_bytes(), bytes(5 * 3 * 4))
            output.unlink(); source.write_bytes(bytes(32))
            self.assertNotEqual(subprocess.run(command).returncode, 0)
            self.assertFalse(output.exists())
            source.write_bytes(bytes(31))
            self.assertNotEqual(subprocess.run(command).returncode, 0)
            command[1] = "4097"
            self.assertNotEqual(subprocess.run(command).returncode, 0)


if __name__ == "__main__": unittest.main()
