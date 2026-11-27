"""Execute actual horizon admission over real water values; native draws are controlled."""
from pathlib import Path
import argparse
import os
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def extracted():
    source = (SCULPT / "island01/IslandOceanHorizon.cpp").read_text()
    header = (SCULPT / "island01/IslandOceanHorizon.h").read_text()
    surface = (SCULPT / "water/WaterSurfaceRenderer.h").read_text()
    declaration = block(header, "class IslandOceanHorizon {") + ";\n"
    if declaration.count("private:") != 1:
        raise AssertionError("horizon fixture access boundary changed")
    # Expose fixture setup only in the generated test copy, never the public API.
    declaration = declaration.replace("private:", "public:", 1)
    observation = block(surface, "struct WaterPresentationObservation {") + ";\n"
    bodies = "\n".join(block(source, marker) for marker in (
        "bool sameHistory(", "bool sameTide(", "bool sameSample(", "bool sameDomain(",
        "bool IslandOceanHorizon::draw("))
    return observation, declaration, bodies


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / ".work/horizon-observation/checks")
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve(); output.relative_to(ROOT); output.mkdir(parents=True, exist_ok=True)
    observation, declaration, bodies = extracted()
    (output / "horizon_observation.inc").write_text(observation)
    (output / "horizon_declaration.inc").write_text(declaration)
    compiler = shlex.split(os.environ.get("CXX", "c++"))

    def variant(name, source, reason=None):
        (output / "horizon_bodies.inc").write_text(source)
        binary = output / ("negative-control" if reason else "contract")
        run(compiler + ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
            "-I", str(SCULPT), "-I", str(output),
            str(ROOT / "mGFX/tests/test_island_horizon_observation.cpp"), "-o", str(binary)])
        result = run([str(binary)], expected_success=reason is None)
        if reason and (result.returncode != 1 or reason not in result.stderr):
            raise AssertionError(name + " failed outside its intended assertion: " + result.stderr)
        print(name + ": " + ("expected rejection: " + reason if reason else result.stdout.strip()), flush=True)

    def replace_once(old, new):
        if bodies.count(old) != 1:
            raise AssertionError("horizon mutation boundary changed: " + old)
        return bodies.replace(old, new, 1)

    try:
        variant("contract", bodies)
        if args.negative_controls:
            for name, old, new, reason in (
                ("ignore-current-sample", "if(!sameSample(current,source))return false;", "",
                 "foreign current sample reached horizon"),
                ("ignore-current-tide", " && sameTide(a.tide,b.tide)", "",
                 "contradictory current tide reached horizon"),
                ("ignore-previous-history", "!sameHistory(previous,current)", "false",
                 "foreign predecessor reached horizon"),
                ("ignore-future-step", "previous.acceptedSteps>current.acceptedSteps ||", "",
                 "future predecessor steps reached horizon"),
                ("ignore-display-time", "std::abs(observation->presentationTimeSeconds-*displayed)>1e-6*std::max(1.0,std::abs(*displayed))", "false",
                 "contradictory displayed time reached horizon"),
                ("ignore-float-range", " || std::abs(offset)>std::numeric_limits<float>::max()", "",
                 "unrepresentable tide reached horizon"),
                ("ignore-domain", " || !sameDomain(domain_,ocean.domain) || !observation", " || !observation",
                 "different retained domain reached horizon"),
            ):
                variant(name, replace_once(old, new), reason)
    finally:
        (output / "horizon_bodies.inc").write_text(bodies)


if __name__ == "__main__":
    main()
