"""Test the actual CPU material-distance-wear recipe implementation."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"
FIXTURE = ROOT / "mGFX/tests/test_material_distance_wear.cpp"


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
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["continuous-wear", "unguarded-quantization", "lost-base-corrosion", "missing-prepared-copy", "missing-profile-copy", "revalidate-prepared"],
                        action="append", default=[])
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    flags = ["-DMGFX_TEST_WEAR_VALIDATION_COUNTER", "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include")]
    output = ROOT / "build-slice-checks/material-distance-wear"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="wear-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        fixture = work / "fixture.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")

        def execute(name, recipe_source, expected=None):
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(recipe_source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(fixture), "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)

        source = SOURCE.read_text()
        signature = "std::string validateMaterialRecipe(const SurfaceMaterialRecipe& r) {"
        if source.count(signature) != 1:
            raise AssertionError("wear validation instrumentation boundary changed")
        source = ("namespace mgfx::nature { unsigned testWearValidationCount = 0; }\n" +
                  source.replace(signature, signature + "\n    ++testWearValidationCount;", 1))
        baseline = work / "production.cpp"
        baseline.write_text(source)
        execute("production", baseline)
        start = source.index("SurfaceMaterialRecipe sampleValidatedWear(")
        end = source.index("MaterialGeneratePush materialGeneratePush(", start)
        body = source[start:end]
        quantization = "quantizeValidatedMaterialProgress(fraction, profile.steps)"
        if "continuous-wear" in args.control:
            if body.count(quantization) != 1 or source.count(quantization) != 1:
                raise AssertionError("wear quantization control boundary changed")
            mutant = work / "continuous.cpp"
            mutant.write_text(source[:start] + body.replace(quantization, "fraction", 1) + source[end:])
            execute("continuous-wear", mutant, "wear did not quantize downward to the same recipe")
        if "unguarded-quantization" in args.control:
            if body.count(quantization) != 1 or source.count(quantization) != 1:
                raise AssertionError("wear quantization control boundary changed")
            mutant = work / "unguarded-quantization.cpp"
            mutant.write_text(source[:start] + body.replace(
                quantization, "std::floor(fraction * profile.steps) / profile.steps", 1) + source[end:])
            execute("unguarded-quantization", mutant,
                    "stateless wear rounded above the six-step boundary")
        if "lost-base-corrosion" in args.control:
            old = "std::lerp(base.corrosion, 1.0f, static_cast<float>(quantized))"
            if body.count(old) != 1:
                raise AssertionError("wear interpolation control boundary changed")
            mutant = work / "lost-base.cpp"
            mutant.write_text(source[:start] + body.replace(old, "std::lerp(0.0f, 1.0f, static_cast<float>(quantized))", 1) + source[end:])
            execute("lost-base-corrosion", mutant, "wear lost authored corrosion during interpolation")

        if "missing-prepared-copy" in args.control:
            old = ": m_base(base), m_profile(profile) {"
            if source.count(old) != 1:
                raise AssertionError("prepared snapshot control boundary changed")
            mutant = work / "missing-prepared-copy.cpp"
            mutant.write_text(source.replace(old, ": m_base(), m_profile(profile) {", 1))
            execute("missing-prepared-copy", mutant, "prepared wear lost owned base or profile snapshot")
        if "missing-profile-copy" in args.control:
            old = ": m_base(base), m_profile(profile) {"
            if source.count(old) != 1:
                raise AssertionError("prepared profile control boundary changed")
            mutant = work / "missing-profile-copy.cpp"
            mutant.write_text(source.replace(old, ": m_base(base), m_profile() {", 1))
            execute("missing-profile-copy", mutant, "prepared wear lost owned base or profile snapshot")
        if "revalidate-prepared" in args.control:
            old = "SurfaceMaterialRecipe PreparedMaterialWear::sampleDistance(double traveledMeters) const {"
            if source.count(old) != 1:
                raise AssertionError("prepared sample control boundary changed")
            mutant = work / "revalidate-prepared.cpp"
            mutant.write_text(source.replace(old, old + "\n    (void)validateMaterialRecipe(m_base);", 1))
            execute("revalidate-prepared", mutant, "prepared wear revalidated base while sampling")


if __name__ == "__main__":
    main()
