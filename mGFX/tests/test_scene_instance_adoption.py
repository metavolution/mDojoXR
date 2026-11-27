"""Exercise real scene instance adoption, uploads and asset validation on the CPU."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
FIXTURE = ROOT / "mGFX/tests/test_scene_instance_adoption.cpp"
HEADER = ROOT / "mGFX/include/mgfx/scene/DynamicInstance.h"
SOURCES = {
    "zoner": SOURCE / "scene_adopt/StaticBatchZoner.cpp",
    "transaction": SOURCE / "scene_adopt/AdoptionTransaction.cpp",
    "taskgraph": SOURCE / "core/TaskGraph.cpp",
    "validation": SOURCE / "scene/AssetValidation.cpp",
    "payload": SOURCE / "scene/TexturePayload.cpp",
    "mips": SOURCE / "scene/TextureMipChain.cpp",
    "fixture": FIXTURE,
}


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} did not detect the intended mutation:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/scene-instance-adoption")
    parser.add_argument("--control", choices=["drop-rich", "merge-owners"], action="append", default=[])
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-class-memaccess",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections",
             "-fdata-sections", "-pthread", "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(SOURCE / "scene_adopt"), "-I" + str(SOURCE)]
    for path in paths:
        flags += ["-isystem", str(path)]
    with tempfile.TemporaryDirectory(prefix="instance-", dir=output) as temp:
        work = Path(temp)
        objects = {}
        for name, source in SOURCES.items():
            obj = work / (name + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            objects[name] = obj
        def execute(name, selected, expected=None):
            binary = work / (name + "-contract")
            run(compiler + flags + [str(p) for p in selected.values()] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)
        execute("production", objects)
        if "drop-rich" in args.control:
            old = "if (index < object.instanceAttributes.size()) instance = object.instanceAttributes[index];"
            contents = HEADER.read_text()
            if contents.count(old) != 1:
                raise AssertionError("drop-rich mutation boundary changed")
            overlay = work / "overlay/mgfx/scene/DynamicInstance.h"
            overlay.parent.mkdir(parents=True)
            overlay.write_text(contents.replace(old, "(void)index;", 1))
            selected = dict(objects)
            for name in ("zoner", "fixture"):
                obj = work / ("drop-rich-" + name + ".o")
                run(compiler + ["-I" + str(work / "overlay")] + flags +
                    ["-c", str(SOURCES[name]), "-o", str(obj)], "compile drop-rich " + name)
                selected[name] = obj
            execute("drop-rich", selected, "static rich record differs")
        if "merge-owners" in args.control:
            # Force all opted-in owners into one group while leaving ordinary
            # shared grouping intact. Compile the real zoner with this mutation.
            old = ("o.preserveIndividualReplay ? handle.objects.size()\n"
                   "                                                                : kSharedStaticOwner")
            contents = SOURCES["zoner"].read_text()
            if contents.count(old) != 1:
                raise AssertionError("merge-owners mutation boundary changed")
            mutated = work / "merge-owners.cpp"
            mutated.write_text(contents.replace(old,
                "o.preserveIndividualReplay ? std::size_t{1} : kSharedStaticOwner", 1))
            selected = dict(objects)
            selected["zoner"] = work / "merge-owners-zoner.o"
            run(compiler + flags + ["-c", str(mutated), "-o", str(selected["zoner"])],
                "compile merge-owners zoner")
            execute("merge-owners", selected, "individual owners share batch ranges")


if __name__ == "__main__":
    main()
