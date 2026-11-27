#!/usr/bin/env python3
"""Compile and run the CPU-only sprinkler control interaction test."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glm-include", type=Path,
                        default=ROOT / "mGFX/build/_deps/glm-src",
                        help="directory containing glm/glm.hpp")
    args = parser.parse_args()
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sprinkler-controls-", dir=work) as temp:
        binary = Path(temp) / "test"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++23", "-I", str(ROOT / "3dEpiSculpTMorph"),
            "-I", str(ROOT / "mGFX/include"), "-I", str(args.glm_include),
            str(ROOT / "mGFX/tests/test_sprinkler_controls.cpp"), "-o", str(binary),
        ]
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
