"""Test the actual CPU material wetness curve with strict warnings and UBSan."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"
FIXTURE = ROOT / "mGFX/tests/test_material_wetness_curve.cpp"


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
    parser.add_argument("--control", choices=["wrong-direction", "skip-crossing"], action="append", default=[])
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include")]
    output = ROOT / "build-slice-checks/material-wetness-curve"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="curve-", dir=output) as temp:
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
        controls = {
            "wrong-direction": ("const double halfLife = wetting ? band.wettingHalfLifeSeconds : band.dryingHalfLifeSeconds;",
                                "const double halfLife = wetting ? band.wettingHalfLifeSeconds : band.wettingHalfLifeSeconds;",
                                "dry multi-band response incorrect"),
            "skip-crossing": ("remainingSeconds -= crossingSeconds;", "(void)crossingSeconds; remainingSeconds = 0.0;",
                              "wet multi-band response incorrect"),
        }
        for name in args.control:
            old, new, expected = controls[name]
            if source.count(old) != 1:
                raise AssertionError(name + " control boundary changed")
            mutant = work / (name + ".cpp")
            mutant.write_text(source.replace(old, new, 1))
            execute(name, mutant, expected)


if __name__ == "__main__":
    main()
