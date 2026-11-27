#!/usr/bin/env python3
"""Exercise the real legacy epiC math generator's filesystem publication.

Only the standalone generator translation unit is compiled. This does not
configure mGFX, compile shaders, or run the separate Vulkan generator mode.
"""

import argparse
import os
from pathlib import Path
import resource
import shlex
import signal
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
EPIC = ROOT / "epiC"
OUTPUTS = (
    Path("epi/transform/generated_inner_math.hpp"),
    Path("generated_inner_math.cl"),
    Path("generated_seed_math.cl"),
    Path("generated_color_math.cl"),
)
SUCCESS = "Generated runtime math from"


def run(command, environment, *, preexec_fn=None):
    return subprocess.run(command, cwd=ROOT, env=environment, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=120, check=False, preexec_fn=preexec_fn)


def contents(directory):
    return {path.relative_to(directory): path.read_bytes()
            for path in directory.rglob("*") if path.is_file()}


def assert_clean(directory, expected_files, extra_directories=()):
    actual_files = contents(directory)
    if actual_files != expected_files:
        raise AssertionError(f"unexpected output contents/files: {set(actual_files) ^ set(expected_files)}")
    expected_directories = {Path("epi"), Path("epi/transform"), *extra_directories}
    actual_directories = {path.relative_to(directory) for path in directory.rglob("*") if path.is_dir()}
    if actual_directories != expected_directories:
        raise AssertionError(f"unexpected staging directories: {actual_directories ^ expected_directories}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="epi-codegen-output-", dir=ROOT / ".work") as temporary:
        work = Path(temporary)
        executable = work / "codegen"
        output = work / "generated with spaces"
        environment = dict(os.environ, TMPDIR=str(work))
        compile_command = shlex.split(args.compiler) + [
            "-std=c++20", "-Wall", "-Wextra", "-Werror", "-O0", "-g0",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(EPIC / "src"), str(EPIC / "tools/codegen_runtime.cpp"),
            "-o", str(executable)]
        compiled = run(compile_command, environment)
        if compiled.returncode:
            raise AssertionError(f"generator compile failed:\n{compiled.stdout}{compiled.stderr}")

        def generate(*, preexec_fn=None):
            return run([str(executable), str(EPIC), str(output)], environment, preexec_fn=preexec_fn)

        def successful():
            result = generate()
            if result.returncode or SUCCESS not in result.stdout:
                raise AssertionError(f"generator failed:\n{result.stdout}{result.stderr}")

        def refused(result, path):
            if result.returncode == 0 or SUCCESS in result.stdout or str(path) not in result.stderr:
                raise AssertionError(f"expected refusal naming {path}, without success log; "
                                     f"exit {result.returncode}:\n{result.stdout}{result.stderr}")

        successful()
        expected = contents(output)
        if set(expected) != set(OUTPUTS) or any(not data for data in expected.values()):
            raise AssertionError("baseline did not create four nonempty generated artifacts")
        assert_clean(output, expected)
        successful()
        assert_clean(output, expected)

        # Existing finals are a previous valid generation. Blocking an early and
        # a later destination must leave distinct sentinel files unchanged.
        for blocked in (OUTPUTS[0], OUTPUTS[2]):
            previous = {path: ("old sentinel: " + path.as_posix()).encode() for path in OUTPUTS if path != blocked}
            for path, data in previous.items():
                (output / path).write_bytes(data)
            target = output / blocked
            target.unlink()
            target.mkdir()
            refused(generate(), target)
            if not target.is_dir():
                raise AssertionError("generator removed the obstructing directory")
            assert_clean(output, previous, (blocked,))
            target.rmdir()
            successful()
            assert_clean(output, expected)

        # The file-size limit is applied in the child only. Ignoring SIGXFSZ
        # lets the real stream detect and report the failed write/flush.
        def limit_child_output():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (1, 1))

        previous = {path: ("old sentinel: " + path.as_posix()).encode() for path in OUTPUTS}
        for path, data in previous.items():
            (output / path).write_bytes(data)
        failed_stage = output / OUTPUTS[0].parent / ("." + OUTPUTS[0].name + ".tmp")
        refused(generate(preexec_fn=limit_child_output), failed_stage)
        assert_clean(output, previous)
        successful()
        assert_clean(output, expected)

    print("epiC legacy generator: stable outputs, blocked destinations, write failure, "
          "cleanup and retries passed; Vulkan mode and shader compilation not tested.")


if __name__ == "__main__":
    main()
