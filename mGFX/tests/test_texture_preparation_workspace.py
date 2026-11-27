"""Run the real adoption window and texture cooker with a host TaskGraph."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
FIXTURE = ROOT / "mGFX/tests/test_texture_preparation_workspace.cpp"
WINDOW = SOURCE / "scene_adopt/AdoptionJobWindow.h"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=120)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} did not expose the intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true",
                        help="also run independent admission and FIFO failure controls")
    args = parser.parse_args()
    glm = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not glm:
        glm = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((path / "glm/glm.hpp").is_file() for path in glm):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections",
             "-pthread", "-I" + str(ROOT / "mGFX/include"), "-I" + str(SOURCE),
             "-I" + str(SOURCE / "scene_adopt")]
    for path in glm:
        flags += ["-isystem", str(path)]
    sources = [SOURCE / "core/TaskGraph.cpp", SOURCE / "scene/TexturePayload.cpp",
               SOURCE / "scene/TextureMipChain.cpp"]
    with tempfile.TemporaryDirectory(prefix="workspace-check-", dir=ROOT) as temporary:
        work = Path(temporary)
        os.environ["TMPDIR"] = str(work)
        objects = []
        for source in sources:
            obj = work / (source.stem + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)],
                "compile " + source.name)
            objects.append(obj)

        def execute(label, include, expected=None):
            obj = work / (label + ".o")
            binary = work / label
            run(compiler + ["-I" + str(include)] + flags +
                ["-c", str(FIXTURE), "-o", str(obj)], "compile " + label)
            run(compiler + flags + [str(obj)] + [str(o) for o in objects] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + label)
            run([str(binary)], label, expected)

        execute("production", SOURCE / "scene_adopt")
        if args.control:
            original = WINDOW.read_text()
            controls = [
                ("missing-entry-check",
                 "\n        if (m_failure) std::rethrow_exception(m_failure);",
                 "",
                 "entry check did not rethrow original failure"),
                ("missing-retirement-check",
                 "\n            if (m_failure) std::rethrow_exception(m_failure);",
                 "",
                 "post-retirement check did not rethrow original failure"),
                ("lost-reclaimed-failure",
                 "            if (!m_failure)\n                m_failure = std::current_exception();",
                 "            m_failure = std::current_exception();",
                 "first reclaimed failure was not retained"),
            ]
            for label, old, new, expected in controls:
                if original.count(old) != 1:
                    raise AssertionError(f"{label}: negative-control mutation boundary changed")
                include = work / (label + "-include")
                include.mkdir()
                (include / WINDOW.name).write_text(original.replace(old, new, 1))
                execute(label, include, expected)


if __name__ == "__main__":
    main()
