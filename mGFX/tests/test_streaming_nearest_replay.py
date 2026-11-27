#!/usr/bin/env python3
"""Compile the CPU-only nearest replay contract and its negative control."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/demo/streaming_showcase"
HEADER = SOURCE / "NearestReplay.h"
FIXTURE = ROOT / "mGFX/tests/test_streaming_nearest_replay.cpp"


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
    parser.add_argument("--control", action="store_true", help="run policy mutation controls")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="streaming-nearest-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        poison = work / "poison"
        for header in ("glm/glm.hpp", "vulkan/vulkan.h"):
            path = poison / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "nearest replay must not include SDK headers"\n')
        binary, dependencies = work / "fixture", work / "fixture.d"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_and_run(include, expected=None, instrumented=False):
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined"]
            if instrumented:
                command.append("-DMGFX_TEST_NEAREST_REPLAY_SCAN_COUNT")
            command += [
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
            header = HEADER.read_text()
            old = "if (!total) continue;"
            if header.count(old) != 1:
                raise AssertionError("skip-unaffordable mutation boundary changed")
            overlay = work / "overlay"
            overlay.mkdir()
            (overlay / "NearestReplay.h").write_text(header.replace(old, "if (!total) break;", 1))
            compile_and_run(overlay, "oversized near chunks skipped for farther fits")
            print("stop-on-unaffordable mutation: expected runtime failure observed")
            old = "const double scale = (100.0 - hysteresisPercent) / 100.0;"
            if header.count(old) != 1:
                raise AssertionError("hysteresis mutation boundary changed")
            (overlay / "NearestReplay.h").write_text(header.replace(old, "const double scale = 1.0;", 1))
            compile_and_run(overlay, "active wins equal weighted priority")
            print("ignored-hysteresis mutation: expected runtime failure observed")
            old = "if (!candidate.resident || candidate.distanceSquared > maxDistanceSquared) continue;"
            if header.count(old) != 1:
                raise AssertionError("radius mutation boundary changed")
            (overlay / "NearestReplay.h").write_text(header.replace(old, "if (!candidate.resident) continue;", 1))
            compile_and_run(overlay, "radius inclusive boundary excludes outside active")
            print("ignored-radius mutation: expected runtime failure observed")

            def instrument(source):
                namespace = "namespace streaming_showcase {\n"
                visit = "            const auto& candidate = candidates[i];"
                if source.count(namespace) != 1 or source.count(visit) != 1:
                    raise AssertionError("scan instrumentation boundary changed")
                return source.replace(namespace, namespace +
                    "inline std::size_t nearestReplayTestScanCount = 0;\n", 1).replace(
                    visit, "            ++nearestReplayTestScanCount;\n" + visit, 1)

            (overlay / "NearestReplay.h").write_text(instrument(header))
            print(compile_and_run(overlay, instrumented=True).strip())

            # Recreate the previous ranked scan to verify that the visit bound
            # detects its repeated passes over unaffordable candidates.
            start = "    while (plan.selectedCount < maxChunks) {\n"
            end = "    return plan;\n"
            if header.count(start) != 1 or header.count(end) != 1:
                raise AssertionError("ranked-scan mutation boundary changed")
            legacy_loop = '''    while (plan.selectedCount < maxChunks) {
        std::size_t nearest = candidates.size();
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const auto& candidate = candidates[i];
            if (!candidate.resident || candidate.distanceSquared > maxDistanceSquared) continue;
            if (havePrevious && !before(previousIndex, i)) continue;
            if (nearest == candidates.size() || before(i, nearest)) nearest = i;
        }
        if (nearest == candidates.size()) break;
        previousIndex = nearest;
        havePrevious = true;
        const auto total = tryAdmitReplayCost(plan.total, candidates[nearest].cost, limits);
        if (!total) continue;
        selectedIndices[plan.selectedCount++] = nearest;
        plan.total = *total;
    }
'''
            prefix, remainder = header.split(start, 1)
            _, suffix = remainder.split(end, 1)
            (overlay / "NearestReplay.h").write_text(instrument(prefix + legacy_loop + end + suffix))
            compile_and_run(overlay, "unaffordable candidates scanned once", instrumented=True)
            print("ranked-scan mutation: expected visit-bound failure observed")


if __name__ == "__main__":
    main()
