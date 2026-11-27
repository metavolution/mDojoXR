"""Compile the CPU scorer fixture and optionally run focused source mutations."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PROC = ROOT / "mGFX/procedural2B"
SOURCE = PROC / "src/worlds/WorldAestheticScorer.cpp"
FIXTURE = PROC / "tests/test_proc2B_spatial_scoring.cpp"
GLM = ROOT / "build/mgfx-core-system/_deps/glm-src"
CONTROLS = {
    "legacy-precedence": (
        "!obj.instanceAttributes.empty()\n"
        "                        ? obj.instanceAttributes[i].model : obj.instanceTransforms[i]",
        "obj.instanceTransforms.empty()\n"
        "                        ? obj.instanceAttributes[i].model : obj.instanceTransforms[i]",
        "authority", "rich models override equal-length legacy models"),
    "first-instance-only": (
        "i < instanceCount; ++i", "i < std::min<std::size_t>(instanceCount, 1u); ++i",
        "quadrant", "all rich instances populate four quadrants"),
    "reverse-composition": (
        "(obj.transform * model)[3]", "(model * obj.transform)[3]",
        "composition", "sampled origins use group times model"),
    "ignore-invalid-clearance": (
        "if (!std::isfinite(clearance)) return false;",
        "if (!std::isfinite(clearance)) return true;",
        "invalid-field", "nonfinite sampled clearance is invalid"),
}


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        failures = [line for line in output.splitlines() if line.startswith("FAIL: ")]
        if result.returncode != 1 or failures != ["FAIL: " + expected]:
            raise AssertionError(f"{label} missed its isolated runtime assertion:\n{output}")
        print(f"{label}: expected runtime failure observed ({expected})", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true", help="run focused negative controls")
    args = parser.parse_args()
    if not (GLM / "glm/glm.hpp").is_file():
        raise SystemExit("checkout-local GLM headers unavailable")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(PROC / "include"), "-I" + str(ROOT / "mGFX/include"),
             "-isystem", str(GLM)]
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="spatial-scoring-", dir=work_root) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_source(source, name):
            obj = work / (name + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)],
                "compile " + name, environment)
            return obj

        fixture = compile_source(FIXTURE, "fixture")

        def execute(name, implementation, scenario="all", expected=None):
            binary = work / (name + "-contract")
            run(compiler + flags + [str(fixture), str(implementation), "-o", str(binary)],
                "link " + name, environment)
            run([str(binary), scenario], name, environment, expected)

        execute("production", compile_source(SOURCE, "production"))
        if args.control:
            original = SOURCE.read_text()
            for name, (old, new, scenario, expected) in CONTROLS.items():
                if original.count(old) != 1:
                    raise AssertionError("mutation boundary changed: " + name)
                path = work / (name + ".cpp")
                path.write_text(original.replace(old, new, 1))
                execute(name, compile_source(path, name), scenario, expected)


if __name__ == "__main__":
    main()
