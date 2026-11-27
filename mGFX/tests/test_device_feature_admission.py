"""Run device admission against Vulkan query stubs, without a physical GPU."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    scratch = ROOT / ".work" / "independent-blend-admission"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        binary = Path(tmp) / "contract"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++20", "-O0", "-ffunction-sections", "-fdata-sections",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I", str(ROOT / "mGFX/include"),
            str(ROOT / "mGFX/tests/test_device_feature_admission.cpp"),
            "-Wl,--gc-sections", "-lvulkan", "-o", str(binary),
        ]
        subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=tmp), check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=10)


if __name__ == "__main__":
    main()
