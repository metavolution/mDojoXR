"""Run the production vertex-input mappings with a small device-free fixture."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/vk/Mesh.cpp"
FIXTURE = ROOT / "mGFX/tests/test_mesh_vertex_abi.cpp"
START = "VertexInputDescription vertexInputDescription() {"
END = "\nnamespace {\n\n// Shared by the owning constructor"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or result.stderr.strip() != expected:
            raise AssertionError(f"{label} did not detect the intended mutation:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="append", choices=["model-column", "joint-format"], default=[])
    args = parser.parse_args()
    glm_paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not glm_paths:
        glm_paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    for path in glm_paths:
        try:
            path.resolve().relative_to(ROOT.resolve())
        except ValueError as error:
            raise SystemExit("GLM headers must be within the workspace") from error
    if not any((path / "glm/glm.hpp").is_file() for path in glm_paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")

    source = SOURCE.read_text()
    if source.count(START) != 1 or source.count(END) != 1:
        raise AssertionError("vertex mapping extraction boundaries changed")
    mappings = source[source.index(START):source.index(END)]
    canonical_end = mappings.index("VertexInputDescription opaqueUnlitVertexInputDescription()")
    canonical, rest = mappings[:canonical_end], mappings[canonical_end:]
    mutations = {
        "model-column": (".offset   = modelOff + 16u", ".offset   = modelOff + 32u",
                         "FAIL: canonical location 6 offset differs"),
        "joint-format": (".format   = VK_FORMAT_R32G32B32A32_UINT,\n"
                         "                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, joints))",
                         ".format   = VK_FORMAT_R32G32B32A32_SFLOAT,\n"
                         "                        .offset   = static_cast<std::uint32_t>(offsetof(Vertex, joints))",
                         "FAIL: canonical location 11 format differs"),
    }
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS",
             "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-I" + str(ROOT / "mGFX/include")]
    for path in glm_paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/mesh-vertex-abi"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="vertex-abi-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)

        def execute(label, body, expected=None):
            mapping_file = work / (label + ".cpp")
            executable = work / (label + "-contract")
            # Only the contiguous production mapping definitions are extracted.
            mapping_file.write_text('#include "mgfx/vk/Mesh.h"\n#include <algorithm>\n'
                                    'namespace mgfx::vk {\n' + body + '\n}\n')
            run(compiler + flags + [str(FIXTURE), str(mapping_file), "-o", str(executable)],
                "compile " + label)
            run([str(executable)], label, expected)

        execute("production", mappings)
        for name in args.control:
            old, new, expected = mutations[name]
            if canonical.count(old) != 1:
                raise AssertionError(name + " mutation boundary changed")
            execute(name, canonical.replace(old, new, 1) + rest, expected)


if __name__ == "__main__":
    main()
