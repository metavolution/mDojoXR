"""Test replay budgets, public admission and rollback with the real DrawQueue TU."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
QUEUE = ROOT / "mGFX/src/DrawQueue.cpp"
FIXTURE = ROOT / "mGFX/tests/test_scene_replay_rollback.cpp"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} did not detect intended mutation:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["missing-rewind", "missing-preflight",
                                              "missing-skin-multiplicity", "missing-source-range-preflight",
                                              "missing-range-static-count", "missing-replay-instance-bytes"],
                        action="append", default=[])
    args = parser.parse_args()
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-Wno-class-memaccess", "-fsanitize=undefined", "-fno-sanitize=vptr",
             "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections",
             "-pthread", "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src")]
    for path in paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/scene-replay-rollback"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="scene-replay-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        fixture = work / "fixture.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")

        def execute(name, source, expected=None, fixture_object=fixture, includes=(), queue_object=None):
            obj, binary = work / (name + ".o"), work / name
            if queue_object is None:
                run(compiler + list(includes) + flags + ["-c", str(source), "-o", str(obj)],
                    "compile " + name)
            else:
                obj = queue_object
            run(compiler + flags + [str(obj), str(fixture_object), "-Wl,--gc-sections", "-o", str(binary)],
                "link " + name)
            run([str(binary)], name, expected)
            return obj

        production_queue = execute("production", QUEUE)
        if "missing-rewind" in args.control:
            source = QUEUE.read_text()
            start = source.index("    if (!cacheable) {")
            end = source.index("    // Eligible caches", start)
            branch = source[start:end]
            old = "            arena.byteOffset = oldOffset;"
            if branch.count(old) != 1:
                raise AssertionError("fallback rewind mutation boundary changed")
            branch = branch.replace(old, "            (void)oldOffset;", 1)
            mutant = work / "mutant.cpp"
            mutant.write_text(source[:start] + branch + source[end:])
            execute("missing-rewind", mutant, "fallback failure leaked instance bytes")
        if "missing-preflight" in args.control:
            header = ROOT / "mGFX/include/mgfx/scene/SceneDraw.h"
            source = header.read_text()
            preflight = (
                "        for (const auto& batch : batches) {\n"
                "            if (!hasBasicStaticBatchInputs(handle, batch)) return false;\n"
                "        }\n"
            )
            if source.count(preflight) != 1:
                raise AssertionError("static object preflight mutation boundary changed")
            overlay = work / "overlay/mgfx/scene/SceneDraw.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(source.replace(preflight, "", 1))
            includes = ["-I" + str(work / "overlay")]
            mutant_fixture = work / "missing-preflight-fixture.o"
            # Both TUs must see the same inline definitions; never mix an
            # unmodified SceneDraw instantiation with the temporary control.
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(mutant_fixture)],
                "compile missing-preflight fixture")
            execute("missing-preflight", QUEUE, "static object preflight submitted partial object",
                    fixture_object=mutant_fixture, includes=includes)
        if "missing-source-range-preflight" in args.control:
            header = ROOT / "mGFX/include/mgfx/scene/SceneDraw.h"
            source = header.read_text()
            old = (
                "    for (const auto& object : selected) {\n"
                "        if (!hasBasicSceneObjectInputs(handle, object)) return false;\n"
                "    }\n"
            )
            if source.count(old) != 1:
                raise AssertionError("source range preflight mutation boundary changed")
            overlay = work / "range-overlay/mgfx/scene/SceneDraw.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(source.replace(old, "", 1))
            includes = ["-I" + str(work / "range-overlay")]
            mutant_fixture = work / "missing-source-range-preflight-fixture.o"
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(mutant_fixture)],
                "compile missing-source-range-preflight fixture")
            execute("missing-source-range-preflight", QUEUE,
                    "source range preflight submitted partial selection",
                    fixture_object=mutant_fixture, includes=includes)
        if "missing-skin-multiplicity" in args.control:
            header = ROOT / "mGFX/include/mgfx/scene/SceneReplayItemCount.h"
            source = header.read_text()
            old = (
                "    const auto copies = object.hasSkinning && !object.instances.empty()\n"
                "        ? object.instances.size() : std::size_t{1};"
            )
            if source.count(old) != 1:
                raise AssertionError("replay skin multiplicity mutation boundary changed")
            overlay = work / "counter-overlay/mgfx/scene/SceneReplayItemCount.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(source.replace(old, "    const auto copies = std::size_t{1};", 1))
            includes = ["-I" + str(work / "counter-overlay")]
            mutant_fixture = work / "missing-skin-multiplicity-fixture.o"
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(mutant_fixture)],
                "compile missing-skin-multiplicity fixture")
            # DrawQueue does not include the counter header; reuse its already
            # compiled production object while exercising the mutated caller.
            execute("missing-skin-multiplicity", QUEUE,
                    "scene replay budget undercounted skinned instances",
                    fixture_object=mutant_fixture, queue_object=production_queue)
        if "missing-range-static-count" in args.control:
            header = ROOT / "mGFX/include/mgfx/scene/SceneReplayItemCount.h"
            source = header.read_text()
            old = "            detail::addSceneReplayItems(total, batchItems);"
            if source.count(old) != 1:
                raise AssertionError("range static count mutation boundary changed")
            overlay = work / "range-count-overlay/mgfx/scene/SceneReplayItemCount.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(source.replace(old, "            (void)batchItems;", 1))
            includes = ["-I" + str(work / "range-count-overlay")]
            mutant_fixture = work / "missing-range-static-count-fixture.o"
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(mutant_fixture)],
                "compile missing-range-static-count fixture")
            execute("missing-range-static-count", QUEUE, "source range replay budget mismatch",
                    fixture_object=mutant_fixture, queue_object=production_queue)
        if "missing-replay-instance-bytes" in args.control:
            header = ROOT / "mGFX/include/mgfx/scene/SceneReplayItemCount.h"
            source = header.read_text()
            old = "    const auto bytes = count * sizeof(InstanceData);"
            if source.count(old) != 1:
                raise AssertionError("replay instance byte mutation boundary changed")
            overlay = work / "cost-overlay/mgfx/scene/SceneReplayItemCount.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(source.replace(old, "    const auto bytes = std::size_t{0};", 1))
            includes = ["-I" + str(work / "cost-overlay")]
            mutant_fixture = work / "missing-replay-instance-bytes-fixture.o"
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(mutant_fixture)],
                "compile missing-replay-instance-bytes fixture")
            execute("missing-replay-instance-bytes", QUEUE, "scene replay instance byte cost mismatch",
                    fixture_object=mutant_fixture, queue_object=production_queue)


if __name__ == "__main__":
    main()
