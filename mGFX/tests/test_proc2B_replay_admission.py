"""Run the CPU replay admission fixture and focused source mutations."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
PROC = ROOT / "mGFX/procedural2B"
FIXTURE = PROC / "tests/test_proc2B_replay_admission.cpp"
PARTITION = PROC / "src/ReplayPartition.cpp"
CORE = PROC / "include/mgfx/procedural2B/core"
COUNT = "std::max<std::size_t>(1u, scene::explicitInstanceCount(object))"
LEGACY = "std::max<std::size_t>(1u, object.instanceTransforms.size())"
CONTROLS = {
    "generation-count": (CORE / "GenerationPolicy.h", COUNT, LEGACY,
                         "rich generation must count all records and expanded triangles"),
    "upload-count": (CORE / "ReplayUploadBudget.h", COUNT, LEGACY,
                     "rich upload above cap must reject"),
    "partition-count": (PARTITION, COUNT, LEGACY,
                        "rich partition population must reject before byte accounting"),
}
for field, label, expected in (
    ("instanceAttributes", "attributes", "partition must charge shadowed transforms"),
    ("instanceTransforms", "transforms", "partition must charge shadowed transforms"),
    ("instanceTints", "tints", "partition must charge shadowed tints"),
    ("instancePbrOverrides", "overrides", "partition must charge shadowed PBR overrides"),
):
    field_type = "scene::InstanceData" if field == "instanceAttributes" else (
        "math::mat4" if field == "instanceTransforms" else "math::vec4")
    line = (f'                add(copiedInstanceBytes, multiply(object.{field}.size(), '
            f'sizeof({field_type}), "partition {label}"), "partition instance bytes");')
    CONTROLS["copy-" + label] = (PARTITION, line, "", expected)

# A maximum instead of a sum still charges each array in isolation, but misses
# the combined-envelope boundary.
COPY_LINES = [CONTROLS["copy-" + label][1] for label in
              ("attributes", "transforms", "tints", "overrides")]


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed the intended runtime failure:\n{output}")
        print(f"{label}: expected runtime failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true", help="run all focused negative controls")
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
             "-ffunction-sections", "-fdata-sections", "-I" + str(PROC / "include"),
             "-I" + str(ROOT / "mGFX/include")]
    for path in glm:
        flags += ["-isystem", str(path)]
    with tempfile.TemporaryDirectory(prefix=".replay-admission-", dir=ROOT) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_source(source, name, overlay=None):
            obj = work / (name + ".o")
            includes = ["-I" + str(overlay)] if overlay else []
            run(compiler + includes + flags + ["-c", str(source), "-o", str(obj)],
                "compile " + name, environment)
            return obj

        common = [compile_source(source, source.stem) for source in (
            SOURCE / "scene/AssetValidation.cpp", SOURCE / "scene/TexturePayload.cpp",
            SOURCE / "scene/TextureMipChain.cpp")]
        partition = compile_source(PARTITION, "partition")
        fixture = compile_source(FIXTURE, "fixture")

        def execute(name, fixture_obj, partition_obj, expected=None):
            binary = work / (name + "-contract")
            run(compiler + flags + [str(fixture_obj), str(partition_obj)] +
                [str(obj) for obj in common] + ["-Wl,--gc-sections", "-o", str(binary)],
                "link " + name, environment)
            run([str(binary)], name, environment, expected)

        execute("production", fixture, partition)
        if args.control:
            controls = dict(CONTROLS)
            old = "\n".join(COPY_LINES)
            new = "\n".join(line.replace("add(copiedInstanceBytes, multiply(",
                                         "copiedInstanceBytes = std::max(copiedInstanceBytes, multiply(")
                            .replace('), "partition instance bytes");', ")); ")
                            for line in COPY_LINES)
            controls["copy-sum"] = (PARTITION, old, new,
                                    "partition must sum all retained rich and legacy bytes")
            for name, (source, old, new, expected) in controls.items():
                text = source.read_text()
                if text.count(old) != 1:
                    raise AssertionError("mutation boundary changed: " + name)
                mutated = text.replace(old, new, 1)
                if source == PARTITION:
                    path = work / (name + ".cpp")
                    path.write_text(mutated)
                    altered = compile_source(path, name)
                    execute(name, fixture, altered, expected)
                else:
                    overlay = work / name
                    path = overlay / "mgfx/procedural2B/core" / source.name
                    path.parent.mkdir(parents=True)
                    path.write_text(mutated)
                    altered = compile_source(FIXTURE, name, overlay)
                    execute(name, altered, partition, expected)


if __name__ == "__main__":
    main()
