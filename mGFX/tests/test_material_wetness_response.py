"""Test the actual CPU material wetness response with strict warnings and UBSan."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"
FIXTURE = ROOT / "mGFX/tests/test_material_wetness_response.cpp"


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or result.stderr.strip() != expected:
            raise AssertionError(f"{label} did not detect the intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", choices=["unguarded-quantization"], action="append", default=[])
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include")]
    output = ROOT / "build-slice-checks/material-wetness-response"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="response-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        source = SOURCE.read_text()
        signature = "std::string validateMaterialRecipe(const SurfaceMaterialRecipe& r) {"
        if source.count(signature) != 1:
            raise RuntimeError("validation instrumentation boundary changed")
        source = ("namespace mgfx::nature { unsigned testWetnessValidationCount = 0; }\n" +
                  source.replace(signature, signature + "\n    ++testWetnessValidationCount;", 1))
        fixture = work / "fixture.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")

        def execute(name, recipe_source, expected=None):
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(recipe_source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(fixture), "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)

        baseline = work / "production.cpp"
        baseline.write_text(source)
        execute("production", baseline)
        if "unguarded-quantization" in args.control:
            signature = "SurfaceMaterialRecipe PreparedMaterialWetness::sample(double wetness) const {"
            end_signature = "MaterialGeneratePush materialGeneratePush("
            if source.count(signature) != 1 or source.count(end_signature) != 1:
                raise AssertionError("wetness sample control boundary changed")
            start = source.index(signature)
            end = source.index(end_signature, start)
            body = source[start:end]
            old = "quantizeValidatedMaterialProgress(wetness, m_profile.steps)"
            if body.count(old) != 1:
                raise AssertionError("wetness quantization control boundary changed")
            mutant = work / "unguarded-quantization.cpp"
            mutant.write_text(source[:start] + body.replace(
                old, "std::floor(wetness * m_profile.steps) / m_profile.steps", 1) + source[end:])
            execute("unguarded-quantization", mutant, "wetness six-step below boundary incorrect")


if __name__ == "__main__":
    main()
