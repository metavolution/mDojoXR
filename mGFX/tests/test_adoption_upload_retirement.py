"""Exercise actual adoption settlement with device-free transfer/source sinks."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/scene_adopt/AdoptionTransaction.cpp"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed the intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true",
                        help="verify the settlement and unwind lifetime oracles")
    args = parser.parse_args()
    output = ROOT / "build-slice-checks/adoption-upload-retirement"
    output.mkdir(parents=True, exist_ok=True)
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-Wno-class-memaccess", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-ffunction-sections", "-fdata-sections", "-pthread",
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src/scene_adopt")]
    for path in paths:
        flags += ["-isystem", str(path)]
    with tempfile.TemporaryDirectory(prefix="retirement-", dir=output) as temporary:
        work = Path(temporary)
        os.environ["TMPDIR"] = str(work)
        objects = []
        for name, source in (("fixture", ROOT / "mGFX/tests/test_adoption_upload_retirement.cpp"),
                             ("tasks", ROOT / "mGFX/src/core/TaskGraph.cpp"),
                             ("transaction", SOURCE)):
            obj = work / (name + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            objects.append(obj)

        def execute(name, selected, expected=None):
            binary = work / name
            run(compiler + flags + [str(obj) for obj in selected] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)

        execute("production", objects)
        if args.control:
            text = SOURCE.read_text()
            old = "    uploadGuard.retireAfterWorkers();"
            if text.count(old) != 1:
                raise AssertionError("retirement control boundary changed")
            mutated = work / "missing-retirement.cpp"
            # Keep the actual guard destructor intact; only bypass explicit
            # retirement before returning/reporting the worker error.
            mutated.write_text(text.replace(old, "    (void)uploadGuard;", 1))
            obj = work / "missing-retirement.o"
            run(compiler + flags + ["-c", str(mutated), "-o", str(obj)], "compile control")
            execute("missing-retirement", objects[:2] + [obj],
                    "normal settlement did not release sources and retire once")
            old = "        m_tasks->waitAll();"
            if text.count(old) != 1:
                raise AssertionError("unwind wait control boundary changed")
            mutated = work / "missing-unwind-wait.cpp"
            mutated.write_text(text.replace(old, "        // Missing worker wait.", 1))
            obj = work / "missing-unwind-wait.o"
            run(compiler + flags + ["-c", str(mutated), "-o", str(obj)], "compile unwind control")
            execute("missing-unwind-wait", objects[:2] + [obj],
                    "admission unwind violated source/transfer/candidate lifetime")


if __name__ == "__main__":
    main()
