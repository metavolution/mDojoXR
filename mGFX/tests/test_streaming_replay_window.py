#!/usr/bin/env python3
"""Compile the CPU-only replay window contract and optional negative control."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/demo/streaming_showcase"
HEADER = SOURCE / "ReplayWindow.h"
FIXTURE = ROOT / "mGFX/tests/test_streaming_replay_window.cpp"


def execute(command, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                            text=True, timeout=90, check=False)
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode:
            raise AssertionError(f"command failed ({result.returncode}):\n{output}")
    elif result.returncode == 0 or expected not in output:
        raise AssertionError(f"negative control missed expected failure ({result.returncode}):\n{output}")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true", help="run the removed-count-constraint control")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="streaming-window-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        poison = work / "poison"
        for header in ("glm/glm.hpp", "vulkan/vulkan.h"):
            path = poison / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "replay window must not include SDK headers"\n')
        binary, dependencies = work / "fixture", work / "fixture.d"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_and_run(include, expected=None):
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + str(poison), "-I" + str(include), "-I" + str(SOURCE),
                "-I" + str(ROOT / "mGFX/include"), "-MD", "-MF", str(dependencies),
                str(FIXTURE), "-o", str(binary)]
            execute(command, environment)
            deptext = dependencies.read_text().replace("\\\n", " ")
            for dep in shlex.split(deptext.split(":", 1)[1]):
                if {part.lower() for part in Path(dep).parts} & {"glm", "vulkan"}:
                    raise AssertionError(f"unexpected SDK dependency: {dep}")
            return execute([str(binary)], environment, expected)

        print(compile_and_run(SOURCE).strip())
        if args.control:
            text = HEADER.read_text()
            old = "if (activeOldestFirst.size() - dropCount < maxActiveChunks && total)"
            if text.count(old) != 1:
                raise AssertionError("count-constraint mutation boundary changed")
            overlay = work / "overlay"
            overlay.mkdir()
            (overlay / "ReplayWindow.h").write_text(text.replace(old, "if (total)", 1))
            compile_and_run(overlay, "count constraint drops oldest")
            print("count-constraint omission: expected runtime failure observed")


if __name__ == "__main__":
    main()
