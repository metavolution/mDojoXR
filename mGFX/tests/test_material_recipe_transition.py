"""Exercise the real CPU recipe transition and selected defect controls."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"
FIXTURE = ROOT / "mGFX/tests/test_material_recipe_transition.cpp"
CONTROLS = {
    "no-quantization": (
        "    const double quantized = quantizeValidatedMaterialProgress(progress, steps);",
        "    (void)steps;\n    const double quantized = progress;",
        "same-bin recipes differ"),
    "unguarded-quantization": (
        "    const double quantized = quantizeValidatedMaterialProgress(progress, steps);",
        "    const double quantized = std::floor(progress * steps) / steps;",
        "six-step interpolation below boundary differs"),
    "uncorrected-helper": (
        "    return quantized > progress ? (level - 1.0) / steps : quantized;",
        "    return quantized;",
        "six-step interpolation below boundary differs"),
    "omit-petrify": (
        "    result.petrify = static_cast<float>(std::lerp(from.petrify, to.petrify, quantized));\n",
        "", "midpoint channel differs"),
    "wrong-keypoint": (
        "        if (progress == stops[i].progress) return stops[i].recipe;",
        "        if (progress == stops[i].progress) return stops[i - 1].recipe;",
        "middle stop differs"),
    "skip-middle-identity": (
        "        if (stop.recipe.generatorVersion != identity.generatorVersion ||\n"
        "            stop.recipe.family != identity.family || stop.recipe.seed != identity.seed)",
        "        if (i != 1 && (stop.recipe.generatorVersion != identity.generatorVersion ||\n"
        "            stop.recipe.family != identity.family || stop.recipe.seed != identity.seed))",
        "unused stop seed mismatch accepted"),
    "skip-prepared-validation": (
        "    validateStopSteps(stepsPerSegment);\n    validateStops(stops);\n"
        "    std::copy(stops.begin(), stops.end(), m_stops.begin());",
        "    validateStopSteps(stepsPerSegment);\n"
        "    std::copy(stops.begin(), stops.end(), m_stops.begin());",
        "prepared accepted invalid unused recipe"),
    "omit-prepared-copy": (
        "    std::copy(stops.begin(), stops.end(), m_stops.begin());",
        "    // Deliberately omit the snapshot for the sensitivity control.",
        "prepared start differs"),
    "distance-not-normalized": (
        "    const double progress = std::min(traveledMeters / metersToEnd, std::nextafter(1.0, 0.0));",
        "    const double progress = std::min(traveledMeters, std::nextafter(1.0, 0.0));",
        "distance authored stops differ"),
    "distance-accepts-infinity": (
        "    if (!std::isfinite(traveledMeters) || traveledMeters < 0.0 ||\n"
        "        !std::isfinite(metersToEnd) || metersToEnd <= 0.0)",
        "    if (traveledMeters < 0.0 ||\n"
        "        !std::isfinite(metersToEnd) || metersToEnd <= 0.0)",
        "invalid travel distance accepted"),
}


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=120)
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
    parser.add_argument("--control", action="append", choices=CONTROLS, default=[])
    args = parser.parse_args()

    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include")]
    output = ROOT / "build-slice-checks/material-recipe-transition"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="transition-", dir=output) as temporary:
        work = Path(temporary)
        os.environ["TMPDIR"] = str(work)
        fixture = work / "fixture.o"
        run(compiler + flags + ["-c", str(FIXTURE), "-o", str(fixture)], "compile fixture")

        def execute(name, source, expected=None):
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(source), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(fixture), str(obj), "-o", str(binary)], "link " + name)
            run([str(binary)], name, expected)

        execute("production", SOURCE)
        contents = SOURCE.read_text()
        for control in dict.fromkeys(args.control):
            old, replacement, expected = CONTROLS[control]
            if contents.count(old) != 1:
                raise AssertionError("mutation boundary changed: " + control)
            mutated = work / (control + ".cpp")
            mutated.write_text(contents.replace(old, replacement, 1))
            execute(control, mutated, expected)


if __name__ == "__main__":
    main()
