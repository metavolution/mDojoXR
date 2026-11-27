"""Run only the actual SceneHandle header's device-free ownership fixture."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "mGFX/include/mgfx/scene/SceneHandle.h"
FIXTURE = ROOT / "mGFX/tests/test_scene_handle_ownership.cpp"


def run(command, label, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                            text=True, timeout=45)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode != 1 or expected not in output:
            raise AssertionError(f"{label} did not detect intended mutation:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["missing-assignment-release", "duplicate-destructor-release"],
                        action="append", default=[])
    args = parser.parse_args()
    glm_paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not glm_paths:
        glm_paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in glm_paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS",
             "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include")]
    for path in glm_paths:
        flags += ["-isystem", str(path)]
    output = ROOT / "build-slice-checks/scene-handle-ownership"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="scene-handle-", dir=output) as temp:
        work = Path(temp)
        env = dict(os.environ, TMPDIR=str(work))

        def execute(name, overlay=None, expected=None):
            binary = work / (name + "-contract")
            includes = ["-I" + str(overlay)] if overlay else []
            run(compiler + includes + flags + [str(FIXTURE), "-o", str(binary)],
                "compile " + name, env)
            run([str(binary)], name, env, expected)

        execute("production")
        source = HEADER.read_text()
        for control in dict.fromkeys(args.control):
            if control == "missing-assignment-release":
                start = source.index("    SceneHandle& operator=(SceneHandle&& other) noexcept {")
                old = (
                    "            if (m_matLib) {\n"
                    "                for (auto h : materials) {\n"
                    "                    m_matLib->releaseMaterial(h);\n"
                    "                }\n"
                    "            }\n"
                )
                prefix, body = source[:start], source[start:]
                if body.count(old) != 1:
                    raise AssertionError("assignment release mutation boundary changed")
                mutated = prefix + body.replace(old, "", 1)
                expected = "move assignment did not release destination materials"
            else:
                start = source.index("    ~SceneHandle() {")
                end = source.index("    SceneHandle(SceneHandle&& other) noexcept", start)
                body = source[start:end]
                old = "                m_matLib->releaseMaterial(h);"
                if body.count(old) != 1:
                    raise AssertionError("destructor release mutation boundary changed")
                mutated = source[:start] + body.replace(old, old + "\n" + old, 1) + source[end:]
                expected = "move construction final material releases differ"
            overlay = work / control
            header = overlay / "mgfx/scene/SceneHandle.h"
            header.parent.mkdir(parents=True)
            header.write_text(mutated)
            execute(control, overlay, expected)


if __name__ == "__main__":
    main()
