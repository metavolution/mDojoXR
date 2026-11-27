"""Compile and exercise the actual Engine literal transaction with host owners."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    output = ROOT / "build-slice-checks/mesh-literal-transaction"
    output.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "mGFX/src/Engine.cpp").read_text()
    (output / "mesh_literal_engine_method.inc").write_text(
        block(source, "MeshLiteralReloadResult Engine::reloadMeshShaderLiterals()") + "\n")
    cmd = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        "-I" + str(output), "-I" + str(ROOT / "mGFX/include"),
        str(ROOT / "mGFX/tests/test_mesh_literal_transaction.cpp"),
        "-o", str(output / "contract")]
    built = subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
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
