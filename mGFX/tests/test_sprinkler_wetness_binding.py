"""Run actual observer methods against CPU sinks; no Vulkan execution."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
FIXTURE = ROOT / "mGFX/tests/test_sprinkler_wetness_binding.cpp"
GLM = ROOT / "mGFX/build/_deps/glm-src"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("mutation boundary changed: " + old)
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    if not (GLM / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM headers are unavailable")
    source = (SCULPT / "ExperimentSprinklerObserver.cpp").read_text()
    methods = "\n\n".join(block(source, marker) for marker in (
        "void ExperimentSprinklerObserver::ensureMeshes(",
        "bool ExperimentSprinklerObserver::rebuildHostResources(",
        "bool ExperimentSprinklerObserver::bindGroundWetnessMaterial(",
        "void ExperimentSprinklerObserver::draw(",
    )) + "\n"
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sprinkler-wetness-binding-", dir=work_root) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))
        include = work / "sprinkler_observer_methods.inc"
        binary = work / "contract"

        def execute(name, code, expected=None):
            include.write_text(code)
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + str(work), "-I" + str(SCULPT), "-isystem", str(GLM),
                str(FIXTURE), str(SCULPT / "ExperimentResourceManifest.cpp"), "-o", str(binary)]
            build = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True, text=True, timeout=60)
            if build.returncode:
                raise AssertionError(name + " compile failed:\n" + build.stdout + build.stderr)
            result = subprocess.run([str(binary)], cwd=ROOT, env=environment, capture_output=True, text=True, timeout=10)
            output = result.stdout + result.stderr
            if expected is None:
                if result.returncode:
                    raise AssertionError(name + " failed:\n" + output)
                print(output.strip(), flush=True)
            elif result.returncode == 0 or "FAIL: " + expected not in output:
                raise AssertionError(name + " missed named runtime failure:\n" + output)
            else:
                print(name + ": expected runtime failure observed", flush=True)

        execute("production", methods)
        if args.control:
            execute("shared material", replace_once(methods, "createUniqueMaterial(mTerr)", "createMaterial(mTerr)"),
                    "terrain material is not unique per observer")
            execute("wrong binding", replace_once(methods, "binding.binding = mgfx::pbr::kHeightBinding;",
                    "binding.binding = mgfx::pbr::kMraoBinding;"), "world binding contract failed")
            execute("wrong height meaning", replace_once(methods,
                    "binding.heightMeaning = mgfx::HeightMapMeaning::WorldWetness;",
                    "binding.heightMeaning = mgfx::HeightMapMeaning::Parallax;"), "world binding contract failed")
            execute("early mapping", replace_once(methods,
                    "    try {\n        // Validated edits commit without allocation.",
                    "    boundWetness_ = sample;\n    try {\n        // Validated edits commit without allocation."),
                    "precommit refusal changed prior image or mapping")
            execute("skinning enabled", replace_once(methods,
                    "mgfx::pbr::RenderMode::Full, 0U, true, false,",
                    "mgfx::pbr::RenderMode::Full, 0U, true, true,"), "terrain draw flags or material changed")


if __name__ == "__main__":
    main()
