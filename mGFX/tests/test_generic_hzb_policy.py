#!/usr/bin/env python3
"""Compile and run the frame classifier policy fixture without a GPU or engine build."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX"
GLM = SOURCE / "build/_deps/glm-src"


def main():
    if not (GLM / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM headers are unavailable")
    with tempfile.TemporaryDirectory(prefix="generic-hzb-policy-") as tmp:
        binary = Path(tmp) / "fixture"
        cmd = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++23", "-O0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
            "-ffunction-sections", "-fdata-sections", "-fsanitize=undefined",
            "-fno-sanitize-recover=undefined", "-I" + str(SOURCE / "include"),
            "-I" + str(SOURCE / "src"), "-isystem", str(GLM),
            str(SOURCE / "tests/test_generic_hzb_policy.cpp"),
            str(SOURCE / "src/DrawQueue.cpp"), "-Wl,--gc-sections", "-o", str(binary),
        ]
        subprocess.run(cmd, cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=10)


if __name__ == "__main__":
    main()
