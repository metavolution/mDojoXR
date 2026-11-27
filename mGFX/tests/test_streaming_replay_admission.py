#!/usr/bin/env python3
"""Compile the CPU-only admission contract and optional focused controls."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "mGFX/demo/streaming_showcase/ReplayAdmission.h"
FIXTURE = ROOT / "mGFX/tests/test_streaming_replay_admission.cpp"
CONTROLS = {
    "item-guard": (
        "    if (used.queueItems > limits.queueItems ||\n"
        "        candidate.queueItems > limits.queueItems - used.queueItems)\n"
        "        return std::unexpected(ReplayAdmissionFailure::QueueItems);\n",
        "queue guard must reject over limit",
    ),
    "byte-guard": (
        "    if (used.dynamicInstanceBytes > limits.dynamicInstanceBytes ||\n"
        "        candidate.dynamicInstanceBytes > limits.dynamicInstanceBytes - used.dynamicInstanceBytes)\n"
        "        return std::unexpected(ReplayAdmissionFailure::DynamicInstanceBytes);\n",
        "byte guard must reject over limit",
    ),
}


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed intended runtime failure ({result.returncode}):\n{output}")
        print(f"{label}: expected runtime failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true", help="run both guard-removal controls")
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG",
             "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-I" + str(ROOT / "mGFX/include")]
    with tempfile.TemporaryDirectory(prefix=".streaming-replay-admission-", dir=ROOT) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))
        poison = work / "poison"
        for header in ("glm/glm.hpp", "vulkan/vulkan.h"):
            path = poison / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "admission contract must not include SDK headers"\n')

        def compile_and_run(name, include, expected=None):
            binary = work / (name + "-contract")
            dependencies = work / (name + ".d")
            run(compiler + ["-I" + str(poison), "-I" + str(include)] + flags +
                ["-MD", "-MF", str(dependencies), str(FIXTURE), "-o", str(binary)],
                "compile and link " + name, environment)
            dependency_text = dependencies.read_text().replace("\\\n", " ")
            for dependency in shlex.split(dependency_text.split(":", 1)[1]):
                if {part.lower() for part in Path(dependency).parts} & {"glm", "vulkan"}:
                    raise AssertionError(f"{name} depends on SDK header: {dependency}")
            run([str(binary)], name, environment, expected)

        compile_and_run("production", HEADER.parent)
        if args.control:
            source = HEADER.read_text()
            for name, (old, expected) in CONTROLS.items():
                if source.count(old) != 1:
                    raise AssertionError("mutation boundary changed: " + name)
                overlay = work / name
                overlay.mkdir()
                (overlay / HEADER.name).write_text(source.replace(old, "", 1))
                compile_and_run(name, overlay, expected)


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print("FAIL: " + str(exc), file=sys.stderr)
        sys.exit(1)
