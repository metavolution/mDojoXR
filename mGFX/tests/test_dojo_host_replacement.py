"""Exercise the production dojo host and CPU texture preparation without a device."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
HOST = SOURCE / "procedural/SpaceshipDojoRoomHost.cpp"
FIXTURE = ROOT / "mGFX/tests/test_dojo_host_replacement.cpp"
SOURCES = {
    "fixture": FIXTURE,
    "validation": SOURCE / "scene/AssetValidation.cpp",
    "decode": SOURCE / "scene/TextureDecode.cpp",
    "payload": SOURCE / "scene/TexturePayload.cpp",
    "mips": SOURCE / "scene/TextureMipChain.cpp",
    "classifier": SOURCE / "scene_adopt/MaterialClassifier.cpp",
    "stb": ROOT / "mGFX/tests/texture_decode_stb.cpp",
}

# Each mutation must compile and link before its named runtime assertion fails.
CONTROLS = {
    "early-state": (
        "    auto handle = engine.adopt(state.scene);",
        "    m_state = state;\n    auto handle = engine.adopt(state.scene);",
        "room state changed", 2),
    "omit-preparation": (
        "    prepareRetainedSceneTextures(state.scene, engine);",
        "    if (state.scene.textures.empty()) prepareRetainedSceneTextures(state.scene, engine);",
        "retained texture payload missing", 1),
    "early-release": (
        "    auto admission = scene_adopt::admitScenePayload(\n",
        "    sourcesGuard.release();\n    auto admission = scene_adopt::admitScenePayload(\n",
        "retained texture decoded bytes lost", 1),
    "omit-cleanup": (
        "    scene::EmbeddedSceneSourcesGuard sourcesGuard(source);",
        "    scene::Scene unusedSource;\n    scene::EmbeddedSceneSourcesGuard sourcesGuard(unusedSource);",
        "rejected candidate leaked registrations", 1),
}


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
    parser.add_argument("--control", choices=CONTROLS, action="append", default=[])
    args = parser.parse_args()
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    paths = [p.resolve() for p in paths]
    for path in paths:
        path.relative_to(ROOT)
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    stb_paths = [ROOT / "build/mgfx-core-system/_deps/tinygltf-src",
                 ROOT / "mGFX/build/_deps/tinygltf-src",
                 ROOT / "build/mgfx-core-system/_deps/stb-src"]
    stb_path = next((p for p in stb_paths if (p / "stb_image.h").is_file()), None)
    if stb_path is None:
        raise SystemExit("Existing project-local stb_image.h unavailable; no dependencies were fetched")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-class-memaccess",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections",
             "-fdata-sections", "-pthread", "-I" + str(ROOT / "mGFX/tests/dojo_host_fixture"),
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"), "-I" + str(ROOT / "mGFX/include"),
             "-I" + str(SOURCE / "procedural"), "-I" + str(SOURCE / "scene_adopt"),
             "-I" + str(SOURCE), "-I" + str(SOURCE / "scene")]
    for path in paths:
        flags += ["-isystem", str(path)]
    flags += ["-isystem", str(stb_path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/dojo-host-replacement"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dojo-host-", dir=output) as temp:
        work = Path(temp)
        objects = []
        for name, source in SOURCES.items():
            obj = work / (name + ".o")
            extra = ["-Wno-unused-function", "-Wno-ignored-attributes"] if name == "decode" else []
            run(compiler + flags + extra + ["-c", str(source), "-o", str(obj)], "compile " + name)
            objects.append(obj)

        def execute(name, source, expected=None):
            # Reuse the same temporary paths and all independently compiled dependencies.
            obj, binary = work / "host.o", work / "contract"
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj)] + [str(p) for p in objects] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)

        execute("production", HOST)
        contents = HOST.read_text()
        for control in dict.fromkeys(args.control):
            old, replacement, expected, count = CONTROLS[control]
            if contents.count(old) != count:
                raise AssertionError("mutation boundary changed: " + control)
            mutated = work / "mutated.cpp"
            mutation = contents.replace(old, replacement, 1)
            if control == "omit-cleanup":
                normal_cleanup = "    sourcesGuard.release();"
                if mutation.count(normal_cleanup) != 1:
                    raise AssertionError("normal cleanup boundary changed")
                mutation = mutation.replace(normal_cleanup,
                    "    for (const auto& texture : source.textures) "
                    "scene::releaseEmbeddedSourceIfAny(texture.uri);", 1)
            mutated.write_text(mutation)
            execute(control, mutated, expected)


if __name__ == "__main__":
    main()
