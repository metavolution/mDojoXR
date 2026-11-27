"""Compile and execute the production GLSL mist sampler with counted fetches.

Example: python3 mGFX/tests/test_mist_sampling.py --glm-include build/mgfx-core-system/_deps/glm-src
The helper is valid C++ with the fixture's GLM and texture-function shims, so
it is included directly without translating or copying shader source.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glm-include", type=Path,
                        help="GLM source/include root if not on the compiler search path")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mist-sampling-", dir=work) as tmp:
        executable = Path(tmp) / "fixture"
        command = [args.cxx, "-std=c++20"]
        if args.glm_include:
            command += ["-I", str(args.glm_include)]
        command += [str(ROOT / "mGFX/tests/test_mist_sampling.cpp"), "-o", str(executable)]
        subprocess.run(command, cwd=ROOT, check=True)
        subprocess.run([str(executable)], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
