"""Actual wetness preflight/retained lookup/selection; native sample effects are controlled."""
from pathlib import Path
import argparse
import os
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def between(source, start, end):
    if source.count(end) != 1:
        raise AssertionError("wetness extraction boundary changed: " + start + " / " + end)
    bounded = source[:source.index(end)]
    if bounded.count(start) != 1:
        raise AssertionError("wetness extraction start is not unique before endpoint: " + start)
    return bounded[bounded.index(start):]


def extracted():
    source = (SCULPT / "island01/IslandWetnessPresentation.cpp").read_text()
    header = (SCULPT / "island01/IslandWetnessPresentation.h").read_text()
    surface = (SCULPT / "water/WaterSurfaceRenderer.h").read_text()
    values = ("namespace epi_sculpt::water {\n" + block(surface, "struct WaterPresentationObservation {") + ";\n}\n"
              "namespace epi::island01 {\n" + block(header, "struct IslandWetnessSource {") + ";\n}\n")
    helpers = "\n".join(block(source, marker) for marker in (
        "bool sameDomain(", "bool sameLineage(", "bool samePublication(", "bool validObservation("))
    state = block(source, "struct IslandWetnessPresentation::State {").replace(
        "IslandWetnessPresentation::State", "State", 1) + ";\n"
    tracked = "\n".join(block(header, marker) + ";" for marker in ("struct TrackedImage {", "struct TrackedBuffer {"))
    prepare = block(source, "bool IslandWetnessPresentation::prepare(mgfx::Engine& engine,\n    std::span<const IslandWetnessSource> sources,")
    signature, body = prepare.split("{", 1)
    signature = signature.replace("IslandWetnessPresentation::", "Fixture::", 1)
    prefix = between(body, "\n    boundCount_=0;", "    using Sample=State::Sample;")
    selected = block(body, "    struct Selected {") + ";\n"
    lookup = block(body, "    const auto acceptedSample=[&](") + ";\n"
    obtain = block(body, "    const auto obtain=[&](")
    after_obtain = body[body.index(obtain) + len(obtain):]
    selection = between(after_obtain, "    try {", "    if(stagingBytes>")
    visible = between(body, "    std::array<std::size_t,2> visible{};", "    bool reuse=")
    return values, helpers, state, tracked, signature, prefix, selected, lookup, selection, visible


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / ".work/wetness-observation/checks")
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve(); output.relative_to(ROOT); output.mkdir(parents=True, exist_ok=True)
    values, helpers, state, tracked, signature, prefix, selected, lookup, selection, visible = extracted()
    (output / "wetness_values.inc").write_text(values)
    (output / "wetness_state.inc").write_text(state + tracked)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    baseline_method = None

    def variant(name, reason=None, helpers_source=helpers, prefix_source=prefix,
                lookup_source=lookup, selection_source=selection, visible_source=visible):
        nonlocal baseline_method
        method = (signature + "{\nresult={};\n" + prefix_source + "\n(void)generation;\n"
                  "using Sample=State::Sample;\n" + selected +
                  "std::array<Selected,2> selected{};\n"
                  "std::array<std::vector<std::shared_ptr<const Sample>>,2> newSamples;\n"
                  "bool missingHistory=false;\n" + lookup_source +
                  "const auto obtain=[&](std::size_t slot,const water::WaterPublication* p) {\n"
                  "auto sample=engine.materialize(slot,p);\n"
                  "if(sample)newSamples[slot].push_back(sample);\nreturn sample;\n};\n" +
                  selection_source + visible_source +
                  "result.missingHistory=missingHistory;result.visibleCount=count;\n"
                  "for(std::size_t i=0;i<sources.size();++i) {\n"
                  "result.observations[i]=selected[i].observation;\n"
                  "result.previous[i]=selected[i].previous;\n}\nreturn visibleAtlas;\n}\n")
        if reason is None:
            baseline_method = method
        (output / "wetness_helpers.inc").write_text(helpers_source)
        (output / "wetness_prepare.inc").write_text(method)
        binary = output / ("negative-control" if reason else "contract")
        run(compiler + ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
            "-I", str(SCULPT), "-I", str(output),
            str(ROOT / "mGFX/tests/test_island_wetness_observation.cpp"), "-o", str(binary)])
        result = run([str(binary)], expected_success=reason is None)
        if reason and (result.returncode != 1 or reason not in result.stderr):
            raise AssertionError(name + " failed outside intended assertion: " + result.stderr)
        print(name + ": " + ("expected rejection: " + reason if reason else result.stdout.strip()), flush=True)

    def replace_once(source, old, new):
        if source.count(old) != 1:
            raise AssertionError("wetness mutation boundary changed: " + old)
        return source.replace(old, new, 1)

    try:
        variant("contract")
        if args.negative_controls:
            variant("ignore-current-identity", "invalid visible receipt was admitted",
                helpers_source=replace_once(helpers, "if(!samePublication(observation.current,source))return false;", ""))
            comparison = "std::abs(*expected-observation.presentationTimeSeconds)<=1e-6*std::max(1.0,std::abs(*expected))"
            variant("ignore-direct-time", "invalid visible receipt was admitted",
                helpers_source=replace_once(helpers, comparison, "(observation.factor==1.0 || " + comparison + ")"))
            variant("ignore-future-steps", "invalid receipt advanced preparation",
                helpers_source=replace_once(helpers, "previous.acceptedSteps>current.acceptedSteps ||", ""))
            preflight = block(prefix, "    for(const auto& source:sources) {")
            variant("skip-visible-preflight", "invalid visible receipt was admitted",
                prefix_source=replace_once(prefix, preflight, ""))
            late = replace_once(prefix, preflight, "")
            variant("late-visible-preflight", "invalid receipt advanced preparation",
                prefix_source=replace_once(late, "    const auto generation=++generation_;", "    const auto generation=++generation_;\n" + preflight))
            variant("skip-accepted-binding", "invalid receipt did not restore accepted binding",
                prefix_source=replace_once(prefix, "if(state_->acceptedImage)bind(state_->acceptedImage);", ""))
            variant("suppress-hidden-ingest", "missing history suppressed hidden ingest",
                selection_source=replace_once(selection, "if(source.ingest)(void)obtain(i,source.ingest);", "(void)source.ingest;"))
            variant("ignore-missing-history", "missing predecessor published wetness readiness",
                selection_source=replace_once(selection, "if(!out.previous)missingHistory=true;", ""))
            if lookup.count(" && sameDomain(sample->domain,d)") != 2:
                raise AssertionError("retained/new-sample domain lookup boundary changed")
            variant("skip-retained-domain", "foreign predecessor storage qualified wetness",
                lookup_source=lookup.replace(" && sameDomain(sample->domain,d)", ""))
    finally:
        (output / "wetness_helpers.inc").write_text(helpers)
        if baseline_method is not None:
            (output / "wetness_prepare.inc").write_text(baseline_method)


if __name__ == "__main__":
    main()
