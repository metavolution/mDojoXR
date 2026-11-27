"""Compile the production generator and exercise targeted CPU ownership failures."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/procedural/SpaceshipDojoRoom.cpp"
DECODER = ROOT / "mGFX/src/scene/TextureDecode.cpp"
FIXTURE = ROOT / "mGFX/tests/test_dojo_generation_ownership.cpp"


def replace_one(text, old, new):
    if text.count(old) != 1:
        raise AssertionError(f"instrumentation boundary changed: {old}")
    return text.replace(old, new, 1)


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label}: intended failure absent ({result.returncode})\n{output}")
        print(f"{label}: detected {expected}", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label}: failed ({result.returncode})\n{output}")
    else:
        print(f"{label}: passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    paths = [Path(p).resolve() for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() and p.is_relative_to(ROOT) for p in paths):
        raise SystemExit("project-local GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    if any(not p.is_relative_to(ROOT) for p in paths):
        raise SystemExit("GLM include paths must be project-local")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-Wno-class-memaccess",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-fno-elide-constructors",
             "-ffunction-sections", "-fdata-sections", "-pthread", "-I" + str(ROOT / "mGFX/include")]
    for path in paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    source = SOURCE.read_text()
    # Extract the actual tiny release routing helper and its existing dependencies;
    # the image store itself remains the real production singleton.
    decoder = DECODER.read_text()
    prefix = 'constexpr std::string_view kEmbeddedPrefix = "embedded://";'
    starts = 'bool startsWith(std::string_view s, std::string_view prefix) noexcept {\n    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;\n}'
    release = 'void releaseEmbeddedSourceIfAny(std::string_view uri) {\n    if (!startsWith(uri, kEmbeddedPrefix)) return;\n    EmbeddedImageStore::instance().release(uri);\n}'
    for piece in (prefix, starts, release):
        if decoder.count(piece) != 1:
            raise AssertionError("decoder release extraction changed")
    work_root = ROOT / "build-slice-checks"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dojo-ownership-", dir=work_root) as temp:
        work = Path(temp)
        fixture_cpp, fixture_obj = work / "fixture.cpp", work / "fixture.o"
        variant_cpp, obj, binary = work / "generator.cpp", work / "generator.o", work / "check"
        fixture_cpp.write_text(FIXTURE.read_text() + '\nnamespace mgfx::scene {\nnamespace {\n' + prefix + '\n' + starts + '\n}\n' + release + '\n}\n')
        run(compiler + flags + ["-c", str(fixture_cpp), "-o", str(fixture_obj)], "compile fixture")

        def build(content, label):
            variant_cpp.write_text(content)
            run(compiler + flags + ["-c", str(variant_cpp), "-o", str(obj)], "compile " + label)
            run(compiler + flags + [str(obj), str(fixture_obj), "-Wl,--gc-sections", "-o", str(binary)], "link " + label)

        build(source, "production")
        run([str(binary)], "production success and disabled controls")
        instrumented = '#include <string_view>\nvoid dojoOwnershipFault(std::string_view);\n' + source
        push = '    scene.textures.push_back(std::move(src));'
        instrumented = replace_one(instrumented, push, '    dojoOwnershipFault("registration");\n' + push)
        instrumented = replace_one(instrumented, '    buildRoomMaterials(state);', '    buildRoomMaterials(state);\n    dojoOwnershipFault("base");')
        extended = '    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);\n    applyExtensionProgram(state, recipe.extensions);'
        instrumented = replace_one(instrumented, extended, '    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);\n    dojoOwnershipFault("extended");\n    applyExtensionProgram(state, recipe.extensions);')
        instrumented = replace_one(instrumented, '    buildRoomMaterials(merged);', '    buildRoomMaterials(merged);\n    dojoOwnershipFault("complex");')
        build(instrumented, "instrumented")
        for fault in ("registration", "base", "extended", "complex"):
            run([str(binary), fault], fault + " failure and retry")

        # Mutation puts the actual throwing slot-insertion boundary after store;
        # the same injected bad_alloc then tests the former lost-URI failure.
        changed = replace_one(instrumented, '    dojoOwnershipFault("registration");\n' + push + '\n', '')
        changed = replace_one(changed, '        scene.textures.back().uri = scene::EmbeddedImageStore::instance().store(', '        src.uri = scene::EmbeddedImageStore::instance().store(')
        changed = replace_one(changed, '    return idx;\n}', '    dojoOwnershipFault("registration");\n' + push + '\n    return idx;\n}')
        controls = {"registration": changed}
        for name, marker in (
            ("base", '    ProceduralRoomState state{};\n    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);'),
            ("extended", '    ProceduralRoomState state = generateBaseDojoRoom(recipe.baseRoom);\n    scene::EmbeddedSceneSourcesGuard sourceGuard(state.scene);'),
            ("complex", '    ProceduralTempleComplexState complex{};\n    scene::EmbeddedSceneSourcesGuard sourceGuard(complex.mergedState.scene);'),
        ):
            controls[name] = replace_one(instrumented, marker, marker + '\n    sourceGuard.dismiss();')
        for fault, variant in controls.items():
            build(variant, fault + " mutation")
            run([str(binary), fault], fault + " mutation", fault + " cleanup")


if __name__ == "__main__":
    main()
