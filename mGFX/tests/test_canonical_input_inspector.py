"""Exercise the real renderer-free canonical-input CLI and production validator."""
from pathlib import Path
import json
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
OUTPUT = ROOT / ".work/canonical-input-check"
ORDINARY = "format=epic-capture-bundle-v1\nworld=capture.world\nvolmem=none\n"
VERSION = "canonical_feedback_capture_version=1\n"
REFERENCE = "canonical_feedback_mode=input.epimode\n"


class CanonicalInputInspector(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("g++")
        if compiler is None:
            raise AssertionError("g++ required; canonical-input CLI unqualified")
        generated = Path(os.environ.get("EPI2_TEST_GENERATED_INCLUDE",
            ROOT / "build/epi2-launcher/generated/epi2/include"))
        if not (generated / "epi/transform/generated_inner_math.hpp").is_file():
            raise AssertionError("existing generated math required; no codegen/full build")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        cls.temporary = tempfile.TemporaryDirectory(dir=OUTPUT)
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.scratch = Path(cls.temporary.name)
        cls.binary = cls.scratch / "mgfx_epi_canonical_input_check"
        cls.generator = cls.scratch / "mode_fixture"
        fixture = cls.scratch / "mode_fixture.cpp"
        fixture.write_text('''#include "epi/mode/visual_mode.hpp"
#include <fstream>
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    epi::VisualMode mode;
    mode.seed_type = argc > 2 ? 1 : 0;
    if (argc > 2) mode.seed_image_path = argv[2];
    std::ofstream out(argv[1], std::ios::binary);
    out << mode.serialize();
    return out ? 0 : 1;
}
''')
        flags = [compiler, "-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror",
                 "-Wno-unused-parameter", "-Wno-unknown-pragmas", "-fsanitize=undefined",
                 f"-I{generated}", f"-I{ROOT / 'include'}", f"-I{SCULPT}"]
        closures = (
            ([SCULPT / "SculptureCanonicalInputInspector.cpp",
              SCULPT / "SculptureCanonicalCaptureRestore.cpp"], cls.binary),
            ([fixture], cls.generator),
        )
        for sources, binary in closures:
            compiled = subprocess.run([*flags, *map(str, sources), "-o", str(binary)],
                cwd=ROOT, capture_output=True, text=True, timeout=45)
            if compiled.returncode:
                raise AssertionError(compiled.stdout + compiled.stderr)

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory(dir=self.scratch)
        self.addCleanup(self.folder.cleanup)
        self.root = Path(self.folder.name)
        self.manifest = self.root / "capture.manifest"
        self.mode = self.root / "input.epimode"
        self.manifest.write_text(ORDINARY + VERSION + REFERENCE)
        self.write_mode()

    def write_mode(self, image=None):
        args = [str(self.generator), str(self.mode)]
        if image is not None:
            args.append(str(image))
        generated = subprocess.run(args, cwd=ROOT, capture_output=True, timeout=5)
        self.assertEqual(generated.returncode, 0, generated.stderr)

    def invoke(self, args, cwd=ROOT):
        return subprocess.run([str(self.binary), *map(str, args)], cwd=cwd,
                              capture_output=True, text=True, timeout=5)

    def check_report(self, code, assessment, declaration=None, image=None):
        result = self.invoke(["--json", self.manifest])
        self.assertEqual(result.returncode, code, result.stderr + result.stdout)
        self.assertEqual(result.stderr, "")
        report = json.loads(result.stdout)
        self.assertEqual(report["schema"], "epic-canonical-input-check-v1")
        self.assertEqual(report["scope"], "canonical-input")
        self.assertEqual(report["admitted"], code == 0)
        self.assertEqual(report["assessment"], assessment)
        self.assertEqual(report["prepared"], assessment == "prepared")
        self.assertEqual(report["image_seed"]["decode_assessment"], image)
        if declaration:
            self.assertEqual(report["declaration_assessment"], declaration)
        self.assertTrue(all(value is False for value in report["verification"].values()))
        text = self.invoke([self.manifest])
        self.assertEqual(text.returncode, code, text.stderr)
        self.assertEqual(text.stderr, "")
        self.assertIn(f"Canonical input check: {assessment}\n", text.stdout)
        self.assertIn("World state, native upload and exact replay are not checked", text.stdout)
        if image:
            self.assertIn(f"Image decode: {image}\n", text.stdout)
        return report

    def write_images(self):
        rgba = b"\xff\0\0\xff"
        tga = bytearray(18)
        tga[2] = 2
        tga[12:16] = struct.pack("<HH", 1, 1)
        tga[16:18] = bytes([32, 0x28])
        (self.root / "seed.tga").write_bytes(tga + b"\0\0\xff\xff")
        def chunk(kind, payload):
            return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
        png += chunk(b"IDAT", zlib.compress(b"\0" + rgba)) + chunk(b"IEND", b"")
        (self.root / "seed.png").write_bytes(png)
        (self.root / "truncated.png").write_bytes(png[:41])
        (self.root / "empty.asset").write_bytes(b"")
        (self.root / "corrupt.asset").write_bytes(b"not image data\0")
        tga[12:16] = struct.pack("<HH", 16385, 1)
        (self.root / "wide.asset").write_bytes(tga)
        tga[12:16] = struct.pack("<HH", 4097, 4097)
        (self.root / "dense.asset").write_bytes(tga)
        with (self.root / "oversize.asset").open("wb") as out:
            out.truncate(64 * 1024 * 1024 + 1)

    def test_procedural_and_optional_absence_have_narrow_scope(self):
        before = {p.name: p.read_bytes() for p in self.root.iterdir()}
        report = self.check_report(0, "prepared", "declared_v1")
        self.assertIs(report["image_seed"]["required"], False)
        self.assertTrue(report["manifest_admitted"])
        # No world file exists: this explicitly certifies canonical input only.
        self.assertFalse((self.root / "capture.world").exists())
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.root.iterdir()})
        self.mode.unlink()
        self.manifest.write_text(ORDINARY)
        report = self.check_report(0, "not_recorded", "not_recorded")
        self.assertIsNone(report["image_seed"]["required"])

    def test_manifest_gate_precedes_any_canonical_acquisition(self):
        pipe = self.root / "pipe.epimode"
        os.mkfifo(pipe)
        reference = "canonical_feedback_mode=pipe.epimode\n"
        for manifest in (
            "world=capture.world\n", "format=future\n", ORDINARY + "format=future\n",
            ORDINARY + "world=duplicate.world\n", ORDINARY + "epimode=../not-a-sibling\n",
        ):
            with self.subTest(manifest=manifest):
                self.manifest.write_text(manifest + VERSION + reference)
                report = self.check_report(1, "manifest_rejected", "rejected_manifest")
                self.assertFalse(report["manifest_admitted"])
        # Even optional absence must not bypass the flagship manifest gate.
        self.manifest.write_text("format=future\n")
        self.check_report(1, "manifest_rejected", "not_recorded")

    def test_declaration_failures_match_production(self):
        cases = (
            (VERSION, "missing_mode"), (REFERENCE, "missing_version"),
            (VERSION + VERSION + REFERENCE, "duplicate_version"),
            (VERSION + REFERENCE + REFERENCE, "duplicate_mode"),
            ("canonical_feedback_capture_version=2\n" + REFERENCE, "unsupported_version"),
            (VERSION + "canonical_feedback_mode=../input.epimode\n", "invalid_mode_reference"),
            (VERSION + "canonical_feedback_mode=none\n", "invalid_mode_reference"),
        )
        for declaration, code in cases:
            with self.subTest(code=code):
                self.manifest.write_text(ORDINARY + declaration)
                self.check_report(1, code, code)

    def test_input_acquisition_and_strict_semantics(self):
        self.mode.unlink()
        self.check_report(1, "input_acquisition_failed", "declared_v1")
        for payload in (b"", b"# comments only\n", b'{"seed_type":0}', b"bad\0input"):
            with self.subTest(payload=payload):
                self.mode.write_bytes(payload)
                self.check_report(1, "invalid_input", "declared_v1")
        self.write_mode()
        valid = self.mode.read_bytes()
        for suffix in (b"\n[rendering]\nspeed=0\n", b"\n[runtime]\ntime_speed=-1\n"):
            self.mode.write_bytes(valid + suffix)
            self.check_report(1, "invalid_input", "declared_v1")
        self.mode.write_bytes(b"x" * (4 * 1024 * 1024 + 1))
        self.check_report(1, "input_acquisition_failed", "declared_v1")

    def test_manifest_acquisition_limits_and_bytes(self):
        self.manifest.unlink()
        self.check_report(1, "manifest_acquisition_failed", "unavailable")
        for payload in (b"x" * (64 * 1024 + 1), ORDINARY.encode() + b"\0"):
            self.manifest.write_bytes(payload)
            self.check_report(1, "manifest_acquisition_failed", "unavailable")

    def test_fifo_manifest_and_canonical_sidecar_reject_without_waiting(self):
        self.manifest.unlink()
        os.mkfifo(self.manifest)
        self.check_report(1, "manifest_acquisition_failed", "unavailable")
        self.manifest.unlink()
        self.manifest.write_text(ORDINARY + VERSION + REFERENCE)
        self.mode.unlink()
        os.mkfifo(self.mode)
        self.check_report(1, "input_acquisition_failed", "declared_v1")

    def test_image_decode_matrix_and_repair(self):
        self.write_images()
        for name in ("seed.png", "seed.tga"):
            self.write_mode(name)
            before = self.mode.read_bytes(), (self.root / name).read_bytes()
            report = self.check_report(0, "prepared", "declared_v1", "decoded")
            self.assertIs(report["image_seed"]["required"], True)
            self.assertEqual(before, (self.mode.read_bytes(), (self.root / name).read_bytes()))
        os.mkfifo(self.root / "seed.pipe")
        (self.root / "directory.asset").mkdir()
        for name, code in (
            ("", "invalid_request"), ("__missing_capture_image__.asset", "acquisition_failed"),
            ("empty.asset", "invalid_header"), ("corrupt.asset", "invalid_header"),
            ("truncated.png", "decode_failed"), ("wide.asset", "dimensions_rejected"),
            ("dense.asset", "dimensions_rejected"), ("oversize.asset", "acquisition_failed"),
            ("seed.pipe", "acquisition_failed"), ("directory.asset", "acquisition_failed"),
        ):
            with self.subTest(name=name):
                self.write_mode(name)
                report = self.check_report(1, "image_seed_unavailable", "declared_v1", code)
                self.assertIs(report["image_seed"]["required"], True)
        self.write_mode("corrupt.asset")
        (self.root / "corrupt.asset").write_bytes((self.root / "seed.png").read_bytes())
        self.check_report(0, "prepared", "declared_v1", "decoded")

    def test_relative_image_context_survives_relocation(self):
        self.write_images()
        self.write_mode("seed.png")
        self.check_report(0, "prepared", "declared_v1", "decoded")
        destination = self.root / "relocated"
        destination.mkdir()
        for path in (self.manifest, self.mode, self.root / "seed.png"):
            path.rename(destination / path.name)
        self.manifest = destination / "capture.manifest"
        self.check_report(0, "prepared", "declared_v1", "decoded")

    def test_usage_and_option_terminator(self):
        for args in ([], ["--json"], ["--unknown"], ["--json", "--json", self.manifest],
                     [self.manifest, self.manifest], ["--json", "--help"], [""]):
            with self.subTest(args=args):
                result = self.invoke(args)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")
                self.assertIn("Usage:", result.stderr)
        help_result = self.invoke(["--help"])
        self.assertEqual(help_result.returncode, 0)
        self.assertEqual(help_result.stderr, "")
        self.assertIn("Exit codes:", help_result.stdout)
        flagged_name = self.root / "-capture.manifest"
        self.manifest.rename(flagged_name)
        result = self.invoke(["--json", "--", flagged_name.name], cwd=self.root)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["assessment"], "prepared")


if __name__ == "__main__":
    unittest.main()
