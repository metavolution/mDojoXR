#!/usr/bin/env python3
"""Check the standalone streaming CLI parser and its dependency guard."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/demo/streaming_showcase"
FIXTURE = ROOT / "mGFX/tests/test_streaming_options.cpp"


def run(command, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=90, check=False)
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode:
            raise AssertionError(f"command failed ({result.returncode}):\n{output}")
    elif result.returncode == 0 or expected not in output:
        raise AssertionError(f"control missed runtime assertion ({result.returncode}):\n{output}")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="streaming-options-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        poison = work / "poison"
        for name in ("glm/glm.hpp", "vulkan/vulkan.h"):
            path = poison / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "streaming options must not include SDK headers"\n')
        binary, deps = work / "fixture", work / "fixture.d"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_and_run(include, expected=None):
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + str(poison), "-I" + str(include), "-I" + str(SOURCE),
                "-I" + str(ROOT / "mGFX/include"), "-MD", "-MF", str(deps),
                str(FIXTURE), "-o", str(binary)]
            run(command, environment)
            for dep in shlex.split(deps.read_text().replace("\\\n", " ").split(":", 1)[1]):
                if {part.lower() for part in Path(dep).parts} & {"glm", "vulkan"}:
                    raise AssertionError(f"unexpected SDK dependency: {dep}")
            return run([str(binary)], environment, expected)

        print(compile_and_run(SOURCE).strip())
        if args.control:
            text = (SOURCE / "StreamingOptions.h").read_text()
            guard = ('    if (options.releaseDormant && options.replayWindowCapacity == 0)\n'
                     '        return std::unexpected("--release-dormant requires --replay-window=N");\n')
            if text.count(guard) != 1:
                raise AssertionError("dependency guard mutation boundary changed")
            overlay = work / "overlay"
            overlay.mkdir()
            (overlay / "StreamingOptions.h").write_text(text.replace(guard, "", 1))
            compile_and_run(overlay, "release requires a window")
            print("removed dependency guard: expected runtime failure observed")
            nearest_guard = ('    if (options.nearestReplayCapacity != 0 && options.replayWindowCapacity != 0)\n'
                             '        return std::unexpected("--replay-nearest and --replay-window are mutually exclusive");\n')
            if text.count(nearest_guard) != 1:
                raise AssertionError("nearest exclusivity guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(nearest_guard, "", 1))
            compile_and_run(overlay, "nearest then window rejected")
            print("removed nearest exclusivity guard: expected runtime failure observed")
            hysteresis_guard = ('    if (seenHysteresis && options.nearestReplayCapacity == 0)\n'
                                '        return std::unexpected("--replay-hysteresis requires --replay-nearest=N");\n')
            if text.count(hysteresis_guard) != 1:
                raise AssertionError("hysteresis dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(hysteresis_guard, "", 1))
            compile_and_run(overlay, "zero hysteresis requires nearest")
            print("removed hysteresis dependency guard: expected runtime failure observed")
            radius_guard = ('    if (seenRadius && options.nearestReplayCapacity == 0)\n'
                            '        return std::unexpected("--replay-radius requires --replay-nearest=N");\n')
            if text.count(radius_guard) != 1:
                raise AssertionError("radius dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(radius_guard, "", 1))
            compile_and_run(overlay, "radius requires nearest")
            print("removed radius dependency guard: expected runtime failure observed")
            prepare_guard = ('    if (options.prepareNearest && options.nearestReplayCapacity == 0)\n'
                             '        return std::unexpected("--prepare-nearest requires --replay-nearest=N");\n')
            if text.count(prepare_guard) != 1:
                raise AssertionError("preparation dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(prepare_guard, "", 1))
            compile_and_run(overlay, "preparation requires nearest")
            print("removed preparation dependency guard: expected runtime failure observed")
            preparation_radius_guard = ('    if (seenPreparationRadius && !options.prepareNearest)\n'
                                        '        return std::unexpected("--prepare-radius requires --prepare-nearest");\n')
            if text.count(preparation_radius_guard) != 1:
                raise AssertionError("preparation radius dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(preparation_radius_guard, "", 1))
            compile_and_run(overlay, "preparation radius requires preparation")
            print("removed preparation radius dependency guard: expected runtime failure observed")
            lookahead_guard = ('    if (seenPreparationLookahead && !options.prepareNearest)\n'
                               '        return std::unexpected("--prepare-lookahead requires --prepare-nearest");\n')
            if text.count(lookahead_guard) != 1:
                raise AssertionError("preparation lookahead dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(lookahead_guard, "", 1))
            compile_and_run(overlay, "lookahead requires preparation even at zero")
            print("removed preparation lookahead dependency guard: expected runtime failure observed")
            bounds_guard = ('    if (options.replayBounds && options.nearestReplayCapacity == 0)\n'
                            '        return std::unexpected("--replay-bounds requires --replay-nearest=N");\n')
            if text.count(bounds_guard) != 1:
                raise AssertionError("bounds dependency guard mutation boundary changed")
            (overlay / "StreamingOptions.h").write_text(text.replace(bounds_guard, "", 1))
            compile_and_run(overlay, "bounds require nearest")
            print("removed bounds dependency guard: expected runtime failure observed")


if __name__ == "__main__":
    main()
