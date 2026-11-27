"""Exercise the actual scene-payload admission headers with controlled probes."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
FIXTURE = ROOT / "mGFX/tests/test_scene_payload_admission.cpp"
CONTROLS = {
    "omit-prepared": (
        "ScenePayloadAdmission.h",
        "        if (texture.preparedPayload) charge(texture.preparedPayload->bytes().size(), 1);",
        "        (void)texture;",
        "prepared slots: one byte short accepted",
    ),
    "rich-precedence": (
        "SceneInstanceSelection.h",
        "    std::size_t count = scene::explicitInstanceCount(object);",
        "    std::size_t count = !object.instanceTransforms.empty()\n"
        "        ? object.instanceTransforms.size() : object.instanceAttributes.size();",
        "rich precedence: exact budget rejected",
    ),
}


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment,
                            capture_output=True, text=True, timeout=60)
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
    # Retain the old driver's optional positional working-directory argument.
    parser.add_argument("output", nargs="?", type=Path,
                        default=ROOT / "build-slice-checks/scene-payload-admission")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=CONTROLS, action="append", default=[],
                        help="run a selected negative control; repeat to select another")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((path / "glm/glm.hpp").is_file() for path in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-ffunction-sections", "-fdata-sections",
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"),
             "-I" + str(SOURCE / "scene_adopt")]
    for path in paths:
        flags += ["-isystem", str(path)]

    with tempfile.TemporaryDirectory(prefix="payload-", dir=output) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))
        objects = []
        # Native owners and complete asset loaders are unnecessary: only the
        # immutable payload factory and its mip implementation are linked.
        for source in (SOURCE / "scene/TexturePayload.cpp", SOURCE / "scene/TextureMipChain.cpp"):
            obj = work / (source.stem + ".o")
            run(compiler + flags + ["-c", str(source), "-o", str(obj)],
                "compile " + source.name, environment)
            objects.append(obj)

        def execute(name, overlay=None, expected=None):
            obj = work / (name + ".o")
            binary = work / (name + "-contract")
            includes = ["-I" + str(overlay)] if overlay is not None else []
            run(compiler + includes + flags + ["-c", str(FIXTURE), "-o", str(obj)],
                "compile " + name, environment)
            run(compiler + flags + [str(obj)] + [str(p) for p in objects] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + name, environment)
            run([str(binary)], name, environment, expected)

        execute("production")
        for control in dict.fromkeys(args.control):
            name, old, new, expected = CONTROLS[control]
            overlay = work / control / "scene_adopt"
            overlay.mkdir(parents=True)
            # Keep private relative includes intact and the production source
            # untouched. Only the selected fixture/header is recompiled.
            for header in ("ScenePayloadAdmission.h", "SceneInstanceSelection.h"):
                text = (SOURCE / "scene_adopt" / header).read_text()
                if header == name:
                    if text.count(old) != 1:
                        raise AssertionError("mutation boundary changed: " + control)
                    text = text.replace(old, new, 1)
                (overlay / header).write_text(text)
            scene = overlay.parent / "scene"
            scene.mkdir()
            (scene / "TexturePreparationWorkspace.h").write_text(
                (SOURCE / "scene/TexturePreparationWorkspace.h").read_text())
            execute(control, overlay, expected)


if __name__ == "__main__":
    main()
