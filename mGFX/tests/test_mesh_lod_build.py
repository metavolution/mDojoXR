"""Qualify real MeshLodGroup admission with device-free native-construction sinks."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/MeshLodGroup.cpp"
FIXTURE = ROOT / "mGFX/tests/test_mesh_lod_build.cpp"
SIMPLIFIER = ROOT / "mGFX/src/scene/MeshSimplify.cpp"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or result.stderr.strip() != expected:
            raise AssertionError(f"{label}: expected assertion {expected!r}, got "
                                 f"exit {result.returncode}, output {output!r}")
        print(f"{label}: expected assertion observed: {expected}", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=("cap", "position", "scratch", "unknown-errors", "unknown-transitions", "validation"), action="append", default=[])
    args = parser.parse_args()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("workspace GLM headers unavailable")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize=vptr", "-fno-sanitize-recover=undefined",
             "-ffunction-sections", "-fdata-sections", "-pthread",
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-isystem", str(glm)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/mesh-lod-build"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mesh-lod-build-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        fixture = work / "fixture.o"
        simplifier = work / "simplifier.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")
        run(compiler + flags + ["-c", str(SIMPLIFIER), "-o", str(simplifier)], "compile simplifier")

        def execute(name, source, mode="all", expected=None):
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(simplifier), str(fixture),
                                    "-Wl,--gc-sections", "-o", str(binary)], "link " + name)
            run([str(binary), mode], name, expected)

        execute("production", SOURCE)
        original = SOURCE.read_text()
        cap = '''    if (!std::isfinite(options.maxRelativeError) || options.maxRelativeError < 0.0f)
        throw std::invalid_argument("MeshLodGroup::build: invalid maxRelativeError");
'''
        position = '''    // The source must be valid even for a base-only chain, before allocation or upload.
    for (const auto& vertex : vertices)
        if (!std::isfinite(vertex.position.x) || !std::isfinite(vertex.position.y) ||
            !std::isfinite(vertex.position.z))
            throw std::invalid_argument("MeshLodGroup::build: non-finite vertex position");
'''
        creation = '''                      static_cast<std::uint32_t>(indices.size() / 3), 0.0f});
'''
        for control in args.control:
            if control in ("unknown-errors", "unknown-transitions", "validation"):
                if control == "unknown-errors":
                    current = '''    for (std::size_t i = 1; i < m_levels.size(); ++i)
        if (!m_levels[i].relativeError) return {};
    std::vector<float> errors;
    for (std::size_t i = 1; i < m_levels.size(); ++i) errors.push_back(*m_levels[i].relativeError);
'''
                    replacement = '''    std::vector<float> errors;
    for (std::size_t i = 1; i < m_levels.size(); ++i) errors.push_back(m_levels[i].relativeError.value_or(0.0f));
'''
                    expected = "missing coarse error produced errors"
                elif control == "unknown-transitions":
                    current = '''        if (!m_levels[i].relativeError) return {};
        errors[count++] = *m_levels[i].relativeError;
'''
                    replacement = '''        errors[count++] = m_levels[i].relativeError.value_or(0.0f);
'''
                    expected = "missing coarse error produced transitions"
                else:
                    current = '''        if (level.relativeError &&
            (!std::isfinite(*level.relativeError) || *level.relativeError < 0.0f))
            throw std::invalid_argument("MeshLodGroup: invalid level error");
'''
                    replacement = ""
                    expected = "invalid present error accepted"
                if original.count(current) != 1:
                    raise AssertionError(f"{control} mutation boundary changed")
                mutant = work / (control + ".cpp")
                mutant.write_text(original.replace(current, replacement, 1))
                execute(control, mutant, control, expected)
                continue
            if control == "scratch":
                current = '''    std::array<float, kMaxLevels - 1> errors{};
    std::size_t count = 0;
    for (std::size_t i = 1; i < m_levels.size(); ++i) {
        if (!m_levels[i].relativeError) return {};
        errors[count++] = *m_levels[i].relativeError;
    }
    return scene::screenHeightsForPixelError(std::span<const float>(errors.data(), count),
                                            pixelError, viewportHeightPixels, minHeight, maxHeight);
'''
                old = '''    const auto errors = coarseLevelErrors();
    return scene::screenHeightsForPixelError(errors, pixelError, viewportHeightPixels, minHeight, maxHeight);
'''
                if original.count(current) != 1:
                    raise AssertionError("scratch mutation boundary changed")
                mutant = work / "scratch.cpp"
                mutant.write_text(original.replace(current, old, 1))
                execute(control, mutant, control, "transition wrapper made unexpected allocations")
                continue
            guard = cap if control == "cap" else position
            if original.count(guard) != 1 or original.count(creation) != 1:
                raise AssertionError(f"{control} mutation boundary changed")
            mutant = work / (control + ".cpp")
            mutant.write_text(original.replace(guard, "", 1).replace(creation, creation + guard, 1))
            execute(control, mutant, control, f"{control} reached mesh creation")


if __name__ == "__main__":
    main()
