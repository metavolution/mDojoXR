"""Compile and run the real CPU material-recipe playback implementation."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    output = ROOT / "build-slice-checks/material-recipe-playback"
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "material-recipe-playback"
    command = shlex.split(args.compiler) + [
        "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
        "-I" + str(ROOT / "mGFX/include"),
        str(ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"),
        str(ROOT / "mGFX/tests/test_material_recipe_playback.cpp"), "-o", str(binary),
    ]
    subprocess.run(command, cwd=ROOT, check=True, timeout=90)
    subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=90)
    print("material recipe playback passed")


if __name__ == "__main__":
    main()
