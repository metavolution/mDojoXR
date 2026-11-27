"""Run the CPU placement instance fixture and focused source mutations."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PROC = ROOT / "mGFX/procedural2B"
SOURCE = PROC / "src/PlacementValidation.cpp"
FIXTURE = PROC / "tests/test_proc2B_placement_instances.cpp"
CONTROLS = {
    "first-instance-only": (
        "const std::size_t instanceCount = std::max<std::size_t>(1u, explicitCount);",
        "const std::size_t instanceCount = 1u;",
        "second rich instance must violate keepout",
    ),
    "legacy-precedence": (
        "object.instanceAttributes.empty()\n"
        "                    ? object.instanceTransforms[instance] : object.instanceAttributes[instance].model;",
        "(object.instanceAttributes.empty() || instance < object.instanceTransforms.size())\n"
        "                    ? object.instanceTransforms[instance] : object.instanceAttributes[instance].model;",
        "rich models must override shadowed legacy models",
    ),
    "legacy-count": (
        "const std::size_t instanceCount = std::max<std::size_t>(1u, explicitCount);",
        "const std::size_t instanceCount = std::max<std::size_t>(1u, "
        "object.instanceTransforms.empty() ? explicitCount : "
        "std::min(explicitCount, object.instanceTransforms.size()));",
        "short legacy stream must not hide second rich instance",
    ),
    "work-limit": (
        "if (result.workItems >= policy.maxWorkItems) return false;",
        "if (result.workItems >= policy.maxWorkItems) return true;",
        "work exhaustion after first rich instance must fail closed",
    ),
}


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed the intended runtime failure:\n{output}")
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
    glm = [Path(path) for path in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if path]
    if not glm:
        glm = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((path / "glm/glm.hpp").is_file() for path in glm):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(PROC / "include"), "-I" + str(ROOT / "mGFX/include")]
    for path in glm:
        flags += ["-isystem", str(path)]
    with tempfile.TemporaryDirectory(prefix=".placement-instances-", dir=ROOT) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_source(source, name):
            obj = work / (name + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)],
                "compile " + name, environment)
            return obj

        fixture = compile_source(FIXTURE, "fixture")

        def execute(name, implementation, expected=None):
            binary = work / (name + "-contract")
            run(compiler + flags + [str(fixture), str(implementation), "-o", str(binary)],
                "link " + name, environment)
            run([str(binary)], name, environment, expected)

        execute("production", compile_source(SOURCE, "production"))
        if args.control:
            original = SOURCE.read_text()
            for name, (old, new, expected) in CONTROLS.items():
                if original.count(old) != 1:
                    raise AssertionError("mutation boundary changed: " + name)
                path = work / (name + ".cpp")
                path.write_text(original.replace(old, new, 1))
                execute(name, compile_source(path, name), expected)


if __name__ == "__main__":
    main()
