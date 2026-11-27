"""Run the production per-view fog resolver against publication identity cases."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    output = ROOT / "build-slice-checks/fog-composition"
    output.mkdir(parents=True, exist_ok=True)
    pipeline = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    resolver = block(pipeline, "[[nodiscard]] FogMode resolveViewFogMode(")
    (output / "fog_composition_methods.inc").write_text(resolver + "\n")
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        "-I" + str(output), "-I" + str(ROOT / "mGFX/include"),
        str(ROOT / "mGFX/tests/test_fog_composition.cpp"), "-o", str(output / "contract")]
    built = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
                           capture_output=True, text=True, timeout=30)
    if built.returncode:
        raise AssertionError("host compile failed:\n" + built.stdout + built.stderr)
    result = subprocess.run([str(output / "contract")], cwd=ROOT,
                            env=dict(os.environ, TMPDIR=str(output)),
                            capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise AssertionError("host check failed:\n" + result.stdout + result.stderr)
    print(result.stdout.strip())


if __name__ == "__main__":
    main()
