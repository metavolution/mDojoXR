"""Compile the production host-only batch admission helper without Engine/Vulkan."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "build-slice-checks/frame-payload-lease-admission"


class FramePayloadLeaseAdmissionContract(unittest.TestCase):
    def test_production_admission(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler, "g++ unavailable; payload admission unqualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as folder:
            binary = Path(folder) / "frame-payload-lease-admission"
            compiled = subprocess.run([
                compiler, "-std=c++23", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Werror",
                f"-I{ROOT / 'mGFX/src'}",
                str(ROOT / "mGFX/tests/test_frame_payload_lease_admission.cpp"),
                "-o", str(binary),
            ], cwd=folder, capture_output=True, text=True, timeout=30)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            checked = subprocess.run([str(binary)], cwd=folder, capture_output=True,
                                     text=True, timeout=5)
            self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
            print(checked.stdout.strip())


if __name__ == "__main__":
    unittest.main()
