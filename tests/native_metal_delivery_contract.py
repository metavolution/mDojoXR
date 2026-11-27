#!/usr/bin/env python3
"""Private import contracts; sentinel blocks are NOT genuine codec evidence."""
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_native_metal_delivery as delivery
from bake_style_materials import variant_record, texture_record
from encode_style_native_textures import CODECS, error_metrics, make_ktx2
from export_style_native_sources import png_rgba, sha256_hex


class DeliveryContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-metal-delivery"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.base = Path(self.temp.name)
        self.source = self.base / "source"; self.source.mkdir()
        self.pilot = self.base / "pilot"; self.pilot.mkdir()
        (self.pilot / "native").mkdir(); (self.pilot / "work").mkdir()
        self.output = self.base / "private"
        self.catalog = {"schema": "mdojoxr.cookedTextures.v3", "textures": []}
        self.receipt = {"schema": "mdojoxr.native-metal-encoding.v1",
                        "status": "encoded-decoded", "toolchain": {}, "textures": []}
        for codec in CODECS:
            tool = self.base / codec; tool.write_bytes(b"sentinel tool identity, not executable codec")
            self.receipt["toolchain"][codec] = {"path": str(tool), "sha256": sha256_hex(tool.read_bytes()),
                "version": "5.4.0" if codec == "astc6x6" else "a" * 40}
        for name, role, edge in (("brushed-metal-normal", "normal", 512),
                                 ("brushed-metal-mr", "scalar", 512), ("other-map", "scalar", 4)):
            pixels, mips, offset = [], [], 0
            color = bytes([128, 128, 255, 255]) if role == "normal" else bytes([20, 60, 255, 255])
            for level in range(edge.bit_length()):
                dim = max(1, edge >> level); src = color * (dim * dim)
                mips.append(dict(level=level, width=dim, height=dim, offset=offset, size=len(src)))
                offset += len(src); pixels.append(src)
            data = b"".join(pixels); filename = name + ".bin"
            (self.source / filename).write_bytes(data)
            variant = variant_record(filename, data, "rgba8-unorm", edge, edge, mips,
                encoder_id="fixture", encoder_version="1", encoder_settings="sentinel-source",
                source_rgba8_sha256=sha256_hex(data))
            self.catalog["textures"].append(texture_record(name, role, False, [variant], edge, sha256_hex(data)))
            if name == "other-map":
                continue
            for codec, (block, _, _, fmt) in CODECS.items():
                levels = [bytes([level+1]) * (((max(1, edge >> level)+block-1)//block)**2*16)
                          for level in range(10)]
                ktx = make_ktx2(codec, edge, levels)
                (self.pilot / "native" / f"{name}.{codec}.ktx2").write_bytes(ktx)
                encoder = {"id": "sentinel-fixture", "version": self.receipt["toolchain"][codec]["version"],
                           "settings": "container-only;NOT-real-encoding"}
                sidecar = {"textureId": name, "format": fmt, "sourceMasterSha256": sha256_hex(data),
                           "sourceRgba8Sha256": sha256_hex(data), "sourceMipsSha256": list(map(sha256_hex, pixels)),
                           "encoder": encoder}
                self.write_json(self.pilot / "native" / f"{name}.{codec}.source.json", sidecar)
                evidence = []
                for level, src in enumerate(pixels):
                    dim = max(1, edge >> level)
                    (self.pilot / "work" / f"{name}.{codec}.mip{level:02d}.png").write_bytes(png_rgba(dim, dim, src))
                    evidence.append({"level": level, "sourceSha256": sha256_hex(src),
                        "blocksSha256": sha256_hex(levels[level]), "decodedPixelsSha256": sha256_hex(src),
                        "errors": error_metrics(src, src, role)})
                self.receipt["textures"].append({"textureId": name, "codec": codec, "edge": edge,
                    "sourceMasterSha256": sha256_hex(data), "sourceRgba8Sha256": sha256_hex(data),
                    "ktx2Sha256": sha256_hex(ktx), "payloadSha256": sha256_hex(b"".join(levels)),
                    "payloadBytes": sum(map(len, levels)), "mips": evidence})
        self.manifest = self.source / "manifest.json"
        self.write_json(self.manifest, self.catalog)
        self.receipt["sourceManifestSha256"] = sha256_hex(self.manifest.read_bytes())
        self.save_receipt()
        self.before = {p: sha256_hex(p.read_bytes()) for p in self.base.rglob("*") if p.is_file()}

    def tearDown(self):
        self.temp.cleanup()

    def write_json(self, path, value):
        path.write_text(json.dumps(value))

    def save_receipt(self):
        self.write_json(self.pilot / "encoding-receipt.json", self.receipt)

    def run_import(self):
        return delivery.integrate(self.manifest, self.pilot, self.output)

    def rejected(self, reason):
        with self.assertRaisesRegex((ValueError, SystemExit), reason):
            self.run_import()
        self.assertFalse(self.output.exists())
        self.assertFalse(list(self.base.glob(".metal-import-*")))

    def test_private_catalog_preserves_all_fallbacks_and_inputs(self):
        result = self.run_import()
        self.assertEqual(result["nativeVariants"], 4)
        catalog = delivery.load(self.output / "manifest.json")
        self.assertEqual(len(catalog["textures"]), 3)
        self.assertEqual([len(t["variants"]) for t in catalog["textures"]], [3, 3, 1])
        for old, new in zip(self.catalog["textures"], catalog["textures"]):
            self.assertEqual(old["variants"], new["variants"][:1])
        for p, digest in self.before.items():
            self.assertEqual(sha256_hex(p.read_bytes()), digest)
        self.assertTrue((self.output / "integration-receipt.json").is_file())

    def test_accepted_destination_is_preserved(self):
        self.output.mkdir(); (self.output / "accepted").write_text("keep")
        with self.assertRaisesRegex(ValueError, "destination exists"):
            self.run_import()
        self.assertEqual((self.output / "accepted").read_text(), "keep")

    def test_ktx_tamper_rejected(self):
        path = self.pilot / "native/brushed-metal-normal.bc7.ktx2"
        data = bytearray(path.read_bytes()); data[-1] ^= 1; path.write_bytes(data)
        self.rejected("KTX2 receipt")

    def test_sidecar_tamper_rejected(self):
        path = self.pilot / "native/brushed-metal-normal.bc7.source.json"
        sidecar = delivery.load(path); sidecar["sourceMipsSha256"][0] = "0" * 64
        self.write_json(path, sidecar)
        self.rejected("sidecar/source")

    def test_source_payload_tamper_rejected(self):
        path = self.source / "brushed-metal-mr.bin"
        data = bytearray(path.read_bytes()); data[0] ^= 1; path.write_bytes(data)
        self.rejected("RGBA source")

    def test_missing_duplicate_and_wrong_edge_chains_rejected(self):
        original = copy.deepcopy(self.receipt)
        for change in ("missing", "duplicate", "edge"):
            self.receipt = copy.deepcopy(original)
            if change == "missing": self.receipt["textures"].pop()
            elif change == "duplicate": self.receipt["textures"][1] = self.receipt["textures"][0]
            else: self.receipt["textures"][0]["edge"] = 256
            self.save_receipt()
            self.rejected("four|identity/layout|map/codec/edge")

    def test_decoded_evidence_and_error_tampering_rejected(self):
        self.receipt["textures"][0]["mips"][0]["errors"]["channelRmseBytes"][0] = 10
        self.save_receipt(); self.rejected("decoded error receipt")

    def test_imported_payload_corruption_never_publishes(self):
        original = delivery.import_native_variants
        def corrupt(*args):
            variants = original(*args)
            path = args[0] / variants[0]["file"]
            data = bytearray(path.read_bytes()); data[0] ^= 1; path.write_bytes(data)
            return variants
        with patch.object(delivery, "import_native_variants", side_effect=corrupt):
            self.rejected("native payload")

    def test_imported_manifest_corruption_never_publishes(self):
        original = delivery.import_native_variants
        def corrupt(*args):
            variants = original(*args)
            variants[0]["encoder"]["version"] = "wrong"
            return variants
        with patch.object(delivery, "import_native_variants", side_effect=corrupt):
            self.rejected("provenance/layout")


if __name__ == "__main__":
    unittest.main()
