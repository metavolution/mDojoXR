"""Test typed rigid submission using the production DrawQueue translation unit."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
QUEUE = ROOT / "mGFX/src/DrawQueue.cpp"
FIXTURE = ROOT / "mGFX/tests/test_typed_rigid_draw.cpp"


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
    parser.add_argument("--control", choices=["drop-identity", "external-admission",
                        "indirect-admission", "external-bounds", "indirect-bounds"],
                        action="append", default=[])
    args = parser.parse_args()
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-class-memaccess",
             "-fsanitize=undefined", "-fno-sanitize=vptr", "-fno-sanitize-recover=undefined", "-ffunction-sections",
             "-fdata-sections", "-pthread", "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src")]
    for path in paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/typed-rigid-draw"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="typed-rigid-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        fixture = work / "fixture.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")
        def execute(name, source, expected=None):
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(fixture), "-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)
        execute("production", QUEUE)
        if "drop-identity" in args.control:
            source = QUEUE.read_text()
            old = "item.temporalObject = options.temporalObject;"
            if source.count(old) != 1:
                raise AssertionError("identity mutation boundary changed")
            mutant = work / "mutant.cpp"
            mutant.write_text(source.replace(old, "item.temporalObject = {};", 1))
            execute("drop-identity", mutant, "direct draw lost identity")
        mutations = {
            "external-admission": ("admitItems(topology == ExternalInstanceTopology::WholeMesh ? 1 : chunks.size(),\n               1, caller);",
                                   "(void)caller;", "external capacity refusal was not atomic"),
            "indirect-admission": ('admitItems(1, 1, "DrawQueue::drawExternalIndexedIndirect");',
                                   "", "indirect capacity refusal was not atomic"),
            "external-bounds": ("setInstanceBounds(base, nullptr);", "base.bounds = base.mesh->bounds();",
                                "external unknown bounds became trusted"),
            "indirect-bounds": ("setInstanceBounds(base, nullptr);", "base.bounds = base.mesh->bounds();",
                                "indirect unknown bounds became trusted"),
        }
        for name, (old, new, expected) in mutations.items():
            if name not in args.control:
                continue
            source = QUEUE.read_text()
            # The two identical bounds calls belong to the external and indirect
            # publishers respectively; select by its containing function.
            anchor = "void DrawQueue::publishIndexedIndirect(" if name.startswith("indirect-") else "void DrawQueue::publishExternalInstances("
            start = source.index(anchor)
            pos = source.find(old, start)
            if pos < 0 or pos >= source.index("\n}\n", start):
                raise AssertionError(f"{name} mutation boundary changed")
            mutant = work / (name + ".cpp")
            mutant.write_text(source[:pos] + new + source[pos + len(old):])
            execute(name, mutant, expected)


if __name__ == "__main__":
    main()
