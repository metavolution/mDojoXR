"""Exercise the demo's actual frame callback with controlled host endpoints."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/demo/mesh_lod/main.cpp"
FIXTURE = ROOT / "mGFX/tests/test_mesh_lod_demo.cpp"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or result.stderr.strip() != expected:
            raise AssertionError(f"{label}: expected {expected!r}, got exit {result.returncode}, "
                                 f"stdout {result.stdout!r}, stderr {result.stderr!r}")
        print(f"{label}: expected assertion observed: {expected}", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{result.stdout}{result.stderr}")
    elif result.stdout.strip():
        print(result.stdout.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=("fixed-height", "preselect", "reselect", "late-registration"),
                        action="append", default=[])
    args = parser.parse_args()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("workspace GLM headers unavailable")
    source = SOURCE.read_text()
    cache_start, cache_end = "    std::vector<float> transitions;\n", "    constexpr int kGrid = 9;"
    callback_start = "            engine.runFrame(camera, [&](Drawable& draw) {\n"
    callback_end = "            });\n"
    for marker in (cache_start, cache_end, callback_start, callback_end):
        if source.count(marker) != 1:
            raise AssertionError(f"demo extraction boundary changed: {marker!r}")
    cache = source[source.index(cache_start):source.index(cache_end)]
    body = source[source.index(callback_start) + len(callback_start):source.index(callback_end)]
    output = ROOT / "build-slice-checks/mesh-lod-demo"
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS",
             "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include"), "-isystem", str(glm)]
    with tempfile.TemporaryDirectory(prefix="demo-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        (work / "cache.inc").write_text(cache)

        def execute(label, callback, expected=None):
            (work / "callback.inc").write_text("auto render = [&](Drawable& draw) {\n" + callback + "};\n")
            binary = work / label
            run(compiler + flags + ["-I" + str(work), str(FIXTURE), "-o", str(binary)], "compile " + label)
            run([str(binary)], label, expected)

        execute("production", body)
        for control in args.control:
            if control == "late-registration":
                registration = ("                // Arm settlement before any proposal, including partial recording failures.\n"
                                "                if (!noLod && !acceptance.commitOnSubmit(engine.frameLoop()))\n"
                                "                    throw std::runtime_error(\"LOD commit capacity exhausted\");\n")
                ground = ("                if (!draw.tryDrawMesh(plane, ground, math::mat4(1.0f)))\n"
                          "                    throw std::runtime_error(\"ground admission failed\");\n")
                if body.count(registration) != 1 or body.count(ground) != 1:
                    raise AssertionError(control + " mutation boundary changed")
                mutated = body.replace(registration, "", 1).replace(ground, ground + registration, 1)
                execute(control, mutated, "untinted commit rejection admitted geometry")
                continue
            if control == "fixed-height":
                old = "knot.screenHeightTransitions(pixelError, float(sceneHeight))"
                new = "knot.screenHeightTransitions(pixelError, 1080.0f)"
                expected = "720 scene-height calibration failed"
            elif control == "reselect":
                old = ("level = drawMeshLodLevel(draw, knot, acceptance, slot, candidate, knotMaterial, model,\n"
                       "                                                     levelTint[candidate]);")
                new = ("level = drawMeshLod(draw, knot, acceptance, slot, policy, knotMaterial, model,\n"
                       "                                                levelTint[candidate]);")
                expected = "tinted selection count differs"
            else:
                old = "level = drawMeshLod(draw, knot, acceptance, slot, policy, knotMaterial, model);"
                new = ("const auto extra = selectMeshLodLevel(knot, acceptance, slot, policy, model, draw.frameViews());\n"
                       "                            (void)extra;\n"
                       "                            level = drawMeshLod(draw, knot, acceptance, slot, policy, knotMaterial, model);")
                expected = "untinted selection count differs"
            if body.count(old) != 1:
                raise AssertionError(control + " mutation boundary changed")
            execute(control, body.replace(old, new, 1), expected)


if __name__ == "__main__":
    main()
