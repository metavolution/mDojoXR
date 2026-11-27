#!/usr/bin/env python3
"""Exercise the actual CPU replay-publication planner and targeted mutants."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/demo/streaming_showcase"
HEADER = SOURCE / "ReplayPublication.h"
FIXTURE = ROOT / "mGFX/tests/test_streaming_replay_publication.cpp"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("mutation boundary changed: " + old)
    return source.replace(old, new, 1)


def run(command, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                            text=True, timeout=90, check=False)
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode:
            raise AssertionError(f"command failed ({result.returncode}):\n{output}")
    elif result.returncode == 0 or "FAIL: " + expected not in output:
        raise AssertionError(f"control missed named runtime failure ({result.returncode}):\n{output}")
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="streaming-publication-", dir=work_root) as temporary:
        work = Path(temporary)
        poison = work / "poison"
        for header in ("glm/glm.hpp", "vulkan/vulkan.h", "vulkan/vulkan_core.h"):
            path = poison / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "replay publication must not include SDK headers"\n')
        env = dict(os.environ, TMPDIR=str(work))
        overlay = work / "overlay"
        overlay.mkdir()
        binary = work / "fixture"
        dependencies = work / "fixture.d"

        def execute(label, text=None, expected=None):
            mutated = overlay / HEADER.name
            if text is None:
                mutated.unlink(missing_ok=True)
                include = SOURCE
            else:
                mutated.write_text(text)
                include = overlay
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + str(poison), "-I" + str(include), "-I" + str(SOURCE),
                "-I" + str(ROOT / "mGFX/include"), "-MD", "-MF", str(dependencies),
                str(FIXTURE), "-o", str(binary)]
            run(command, env)
            deptext = dependencies.read_text().replace("\\\n", " ")
            paths = [Path(dep).resolve() for dep in shlex.split(deptext.split(":", 1)[1])]
            if (mutated.resolve() if text is not None else HEADER.resolve()) not in paths:
                raise AssertionError(label + " did not compile its selected publication header")
            for path in paths:
                if {part.lower() for part in path.parts} & {"glm", "vulkan"}:
                    raise AssertionError(f"unexpected SDK dependency: {path}")
            output = run([str(binary)], env, expected)
            print(output.strip() if expected is None else label + ": expected runtime failure observed", flush=True)

        execute("production")
        if args.control:
            source = HEADER.read_text()
            for name, old, new, message in (
                ("conflicting modes", "if (windowCapacity != 0 && nearestCapacity != 0)",
                 "if (false && windowCapacity != 0 && nearestCapacity != 0)", "conflicting modes accepted"),
                ("nearest aggregate admission", "tryAdmitReplayCost({}, candidate, limits)",
                 "tryAdmitReplayCost(used, candidate, limits)",
                 "nearest candidate did not fit alone or changed existing total"),
                ("nearest publication total", "return ReplayPublicationPlan{used, 0};",
                 "return ReplayPublicationPlan{*admitted, 0};",
                 "nearest candidate did not fit alone or changed existing total"),
                ("rolling drop publication", "return ReplayPublicationPlan{window->total, window->dropCount};",
                 "return ReplayPublicationPlan{window->total, 0};", "window did not drop minimal oldest prefix"),
                ("append aggregate", "tryAdmitReplayCost(used, candidate, limits)",
                 "tryAdmitReplayCost({}, candidate, limits)", "append aggregate incorrect"),
            ):
                execute(name, replace_once(source, old, new), message)


if __name__ == "__main__":
    main()
