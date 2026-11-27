"""Run real texture adoption and material publication owners with host sinks."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src"
FIXTURE = ROOT / "mGFX/tests/test_texture_adoption_publication.cpp"

SOURCES = {
    "decode": SOURCE / "scene/TextureDecode.cpp",
    "stb": ROOT / "mGFX/tests/texture_decode_stb.cpp",
    "adoption": SOURCE / "scene_adopt/TextureAdoptionPlan.cpp",
    "transaction": SOURCE / "scene_adopt/AdoptionTransaction.cpp",
    "transfer_queue": SOURCE / "TransferAcquireQueue.cpp",
    "zoner": SOURCE / "scene_adopt/StaticBatchZoner.cpp",
    "classifier": SOURCE / "scene_adopt/MaterialClassifier.cpp",
    "tasks": SOURCE / "core/TaskGraph.cpp",
    "library": SOURCE / "MaterialLibrary.cpp",
    "pack": SOURCE / "pbr/MaterialPack.cpp",
    "payload": SOURCE / "scene/TexturePayload.cpp",
    "mips": SOURCE / "scene/TextureMipChain.cpp",
    "quality": SOURCE / "RenderQuality.cpp",
    "fixture": FIXTURE,
}

# Each control mutates one production boundary in a temporary translation unit.
# The fixture must reject it for the specified reason.
CONTROLS = {
    "reacquire-admitted-input": (
        "adoption", "                input = std::move(admittedInputs[i].input);\n",
        "                input = scene::ImageInput(ts.uri);\n",
        "captured source original pixels or extent differ"),
    "retain-task-input": (
        "adoption",
        "             input = std::move(input),\n"
        "             requestedNormalEncoding, texVec = handle.textures,\n"
        "             decodeFailures = state.decodeFailures,\n"
        "             textureContent = state.textureContent,\n"
        "             textureNormalEncodings = state.textureNormalEncodings]() mutable {\n",
        "             retainedInput = input, input = std::move(input),\n"
        "             requestedNormalEncoding, texVec = handle.textures,\n"
        "             decodeFailures = state.decodeFailures,\n"
        "             textureContent = state.textureContent,\n"
        "             textureNormalEncodings = state.textureNormalEncodings]() mutable {\n"
        "                (void)retainedInput;\n",
        "completed future retained captured source owner"),
    "alias-image": (
        "adoption", "        (*handle.textures)[i] = (*handle.textures)[owner];\n",
        "", "alias image propagation differs"),
    "base-mean": (
        "classifier", "        tex.normalEncoding = resolveNormalEncoding(md.normal);\n",
        "", "base/coat published flags differ"),
    "coat-mean": (
        "classifier", "        tex.clearcoatNormalEncoding = resolveNormalEncoding(md.clearcoatNormalTex);\n",
        "", "base/coat published flags differ"),
    "decoded-mean": (
        "adoption", "scene::TexturePayload::fromDecodedRgba8(decoded, ts, requestedNormalEncoding)",
        "scene::TexturePayload::fromDecodedRgba8(decoded, ts, scene::TextureNormalEncoding::Direction)",
        "decoded mean mip lost variance"),
    "changed-extent": (
        "adoption",
        "                    if (decoded.ok && (decoded.width != probe.width || decoded.height != probe.height))\n"
        "                        throw scene::TextureDecodeCapacityError(\"texture extent changed after admission probe\");\n",
        "", "changed decoded extent was admitted"),
    "snapshot-non-normal": (
        "classifier",
        "        if (reductions[i] == TextureMipReduction::NormalMean) {\n",
        "        if (reductions[i] == TextureMipReduction::NormalMean ||\n"
        "            reductions[i] == TextureMipReduction::Color) {\n",
        "snapshot normal encodings mismatch"),
    "premature-dismiss": (
        "transaction", "    transferAcquires.publish(\n",
        "    textureCachePublication.dismiss();\n    transferAcquires.publish(\n",
        "rejected commit retained candidate cache entries"),
    "omit-sweep": (
        "adoption",
        "    std::erase_if(sceneTextureCache, [](const auto& entry) { return entry.second.expired(); });\n",
        "", "unrelated expired cache entries survived sweep"),
    "cache-new-tracking": (
        "adoption", "        m_cache->erase(it);\n", "",
        "failed insertion remained in cache"),
    "cache-expired-tracking": (
        "adoption",
        "            m_insertedKeys.push_back(key);\n            it->second = image;\n",
        "            it->second = image;\n            m_insertedKeys.push_back(key);\n",
        "expired entry changed on failed publication"),
    "mesh-before-room": (
        "zoner", "        uploadJobs.waitForRoom();\n        const auto* verts =",
        "        const auto* verts =", "mesh allocation preceded texture upload completion"),
    "static-before-room": (
        "zoner", "        uploadJobs.waitForRoom();\n        handle.staticInstanceBuffer =",
        "        handle.staticInstanceBuffer =", "static allocation preceded mesh upload completion"),
}

ALLOCATION_CONTROLS = {"cache-new-tracking", "cache-expired-tracking"}


def run(command, description, *, expect_failure=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expect_failure is not None:
        if result.returncode == 0 or expect_failure not in output:
            raise AssertionError(f"{description} did not reject the intended defect:\n{output}")
        print(f"{description}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{description} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / "build-slice-checks/texture-adoption-publication")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="append", choices=CONTROLS, default=[],
                        help="run a selected negative control; repeat for multiple controls")
    parser.add_argument("--cpu-contract", action="store_true",
                        help="also run the existing normal-mean CPU contract")
    parser.add_argument("--cache-contract", action="store_true",
                        help="also run the isolated cache allocation-failure contract")
    args = parser.parse_args()

    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    glm_paths = [Path(path) for path in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if path]
    if not glm_paths:
        glm_paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((path / "glm/glm.hpp").is_file() for path in glm_paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE to the include directory")
    stb_paths = [ROOT / "build/mgfx-core-system/_deps/tinygltf-src",
                 ROOT / "mGFX/build/_deps/tinygltf-src",
                 ROOT / "build/mgfx-core-system/_deps/stb-src"]
    stb_path = next((path for path in stb_paths if (path / "stb_image.h").is_file()), None)
    if stb_path is None:
        raise SystemExit("Existing project-local stb_image.h unavailable; no dependencies were fetched")

    compiler = shlex.split(args.compiler)
    # Vulkan aggregate initialization and MaterialLibrary's key initialization
    # trigger these GCC warnings in otherwise valid production code.
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-Wno-class-memaccess", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections",
             "-pthread", "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(SOURCE / "scene_adopt"),
             "-I" + str(SOURCE), "-I" + str(SOURCE / "scene")]
    for path in glm_paths:
        flags += ["-isystem", str(path)]
    flags += ["-isystem", str(stb_path)]

    with tempfile.TemporaryDirectory(prefix="publication-", dir=output) as temporary:
        work = Path(temporary)
        # Compile each boundary independently and inspect its transitive
        # dependencies rather than relying on a previous include to supply types.
        engine_header = (ROOT / "mGFX/include/mgfx/Engine.h").resolve()
        for header in ("MaterialClassifier.h", "StaticBatchZoner.h", "TextureAdoptionPlan.h",
                       "AdoptionTransaction.h", "ScenePayloadAdmission.h",
                       "mgfx/SceneAdoptionCapacity.h"):
            name = Path(header).stem
            probe = work / (name + "-header.cpp")
            dependencies = work / (name + "-header.d")
            probe.write_text('#include "' + header + '"\n')
            run(compiler + flags + ["-MD", "-MF", str(dependencies), "-c", str(probe),
                                    "-o", str(work / (name + "-header.o"))],
                "compile header first: " + header)
            dependency_text = dependencies.read_text().replace("\\\n", " ")
            dependency_paths = shlex.split(dependency_text.partition(":")[2])
            if any(Path(path).resolve() == engine_header for path in dependency_paths):
                raise AssertionError(header + " depends on Engine.h")

        objects = {}
        for name, source in SOURCES.items():
            obj = work / (name + ".o")
            # Existing decoder helpers and glibc fclose type attributes trigger
            # GCC warnings. Limit their exemptions to this translation unit.
            extra = ["-Wno-unused-function", "-Wno-ignored-attributes"] if name == "decode" else []
            run(compiler + flags + extra + ["-c", str(source), "-o", str(obj)], "compile " + name)
            objects[name] = obj

        def execute(name, selected, expected=None):
            binary = work / (name + "-contract")
            run(compiler + flags + [str(obj) for obj in selected.values()] +
                ["-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary)], name, expect_failure=expected)

        execute("production", objects)
        cache_selected = None
        if args.cache_contract or ALLOCATION_CONTROLS.intersection(args.control):
            cache_fixture = work / "cache-contract.o"
            run(compiler + flags + ["-c", str(ROOT / "mGFX/tests/test_texture_cache_publication.cpp"),
                                    "-o", str(cache_fixture)], "compile cache contract")
            cache_selected = {"adoption": objects["adoption"], "fixture": cache_fixture}
            execute("cache", cache_selected)
        cpu_selected = None
        if args.cpu_contract or "snapshot-non-normal" in args.control:
            # Reuse the host sinks but supply the CPU contract's own entry point.
            support = work / "fixture-support.o"
            run(compiler + flags + ["-Dmain=unused_integration_main", "-c", str(FIXTURE),
                                    "-o", str(support)], "compile fixture support")
            cpu = work / "cpu-contract.o"
            run(compiler + flags + ["-c", str(ROOT / "mGFX/tests/test_texture_normal_mean_adoption.cpp"),
                                    "-o", str(cpu)], "compile CPU contract")
            cpu_selected = dict(objects)
            cpu_selected["fixture"] = support
            cpu_selected["cpu"] = cpu
            execute("cpu", cpu_selected)
        for control in dict.fromkeys(args.control):
            owner, old, replacement, expected = CONTROLS[control]
            text = SOURCES[owner].read_text()
            if text.count(old) != 1:
                raise AssertionError("mutation boundary changed: " + control)
            mutated = work / (control + ".cpp")
            mutated.write_text(text.replace(old, replacement, 1))
            obj = work / (control + ".o")
            run(compiler + flags + ["-c", str(mutated), "-o", str(obj)], "compile " + control)
            if control in ALLOCATION_CONTROLS:
                selected = dict(cache_selected)
            elif control == "snapshot-non-normal":
                selected = dict(cpu_selected)
            else:
                selected = dict(objects)
            selected[owner] = obj
            execute(control, selected, expected)


if __name__ == "__main__":
    main()
