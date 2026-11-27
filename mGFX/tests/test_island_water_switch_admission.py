"""Execute verbatim Island lake admission/reset/publication branches headlessly."""
from pathlib import Path
import argparse
import os
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def block(source, marker):
    if source.count(marker) != 1:
        raise AssertionError(f"production boundary is not unique: {marker!r}")
    start = source.index(marker)
    brace = source.index("{", start + len(marker) - 1)
    # Ignore braces inside strings/comments when delimiting actual C++ blocks.
    tokens = re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]',
                         source[brace:], re.DOTALL)
    depth = 0
    for token in tokens:
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if depth == 0:
                return source[start:brace + token.end()]
    raise AssertionError(f"unclosed production block: {marker!r}")


def extracted(source):
    helpers = block(source, "bool adjustableLakeGrid(") + "\n" + block(source, "void applyLakeGrid(")
    factory = block(source, "    auto prepareWaterSwitch=[&](") + ";\n"
    reset = block(source, "        if(!comparing && !comparisonRequested && !presetPending && pressed(GLFW_KEY_BACKSPACE)) {")
    rollback = block(source, "    const auto rollbackRequestedWater=[&](") + ";\n"
    poll = block(source, "        for(unsigned i=0;i<4;++i)if(pendingSwitch[i] && !(pairSwitchPending && (i==0 || i==2)) && !comparing && !comparisonRequested) {")
    submitted = block(source, "        if(vk::frameOutcomeSubmitted(outcome)) {")
    lake = block(submitted, "            for(unsigned i:{1u,3u}) {")
    guard = submitted[:submitted.index("{") + 1]
    declaration = "        std::array<std::optional<island::IslandWaterSwitchIdentity>,4> switchDrawIdentity;"
    if source.count(declaration) != 1:
        raise AssertionError("frame identity declaration is not unique")
    recording = block(source, "                if(switchPrepared[i] && pendingSwitch[i] && !firstFamily")
    start = "                            auto& candidate=*pendingSwitch[i];auto& renderer=*switchRenderers[i];"
    end = "                            configureWaterInspection("
    if recording.count(start) != 1 or recording.count(end) != 1:
        raise AssertionError("candidate identity staging boundary changed")
    staging = start + recording.split(start, 1)[1].split(end, 1)[0]
    # Native selection flags are fixture inputs. The frame lifetime and the
    # candidate identity preparation/commit statements remain production code.
    frame = (declaration + "\nfor(unsigned i:{1u,3u}) {\n"
             "if(!(switchDrawSelected[i] || switchDrawAttempted[i]))continue;\n"
             "require(switchPrepared[i] && pendingSwitch[i] && switchRenderers[i] && pendingSwitch[i]->publication(),"
             '"fixture draw requires a prepared candidate");\n'
             + staging + '\nrequire(bool(switchDrawIdentity[i]),"candidate recording did not stage identity");'
             "\n(void)renderer;\n}\n")
    return (helpers + "\nstd::string Host::request(const std::string& method, const std::string& configuration,"
            "std::optional<std::uint32_t> lakeSamples, island::IslandWaterSwitchPurpose purpose, bool resetRequest) {\n"
            + factory + "\nif(resetRequest) {\n" + reset + "\nreturn message;\n}\n"
            "return prepareWaterSwitch(1,method,configuration,lakeSamples,purpose);\n}\n"
            "void Host::poll() {\n" + rollback + poll + "\n}\n"
            "void Host::submit(bool outcome) {\n" + frame + rollback + guard + lake + "\n}\n}\n")


def run(command, expected_success=True):
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=60)
    if (result.returncode == 0) != expected_success:
        raise AssertionError(f"exit {result.returncode}: {shlex.join(map(str, command))}\n" + result.stdout + result.stderr)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/lake-switch-admission")
    args = parser.parse_args()
    scratch = args.output.absolute()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Wno-misleading-indentation",
             f"-I{SCULPT}", f"-I{ROOT / 'include'}", f"-I{scratch}", "-pthread"]
    objects = []
    if args.library:
        library = args.library.absolute()
        library.relative_to(ROOT)
        if not library.is_file():
            raise AssertionError(f"missing water-contract archive: {library}")
        objects.append(str(library))
    else:
        for name in ("WaterFieldContract", "WaterMethodRegistry", "WaterBodySession"):
            obj = scratch / f"{name}.o"
            run(compiler + flags + ["-c", str(SCULPT / f"water/{name}.cpp"), "-o", str(obj)])
            objects.append(str(obj))
    source = (SCULPT / "island01/island01_demo.cpp").read_text()
    production = extracted(source)

    def variant(name, branches, rejection=None):
        (scratch / "island_water_switch_branches.inc").write_text(branches)
        binary = scratch / name
        run(compiler + flags + [str(ROOT / "mGFX/tests/test_island_water_switch_admission.cpp"),
                               *objects, "-o", str(binary)])
        result = run([str(binary)], rejection is None)
        if rejection and rejection not in result.stderr:
            raise AssertionError("negative control failed outside intended assertion: " + result.stderr)
        print(f"{name}: {'PASS' if rejection is None else 'expected rejection'}", flush=True)

    try:
        variant("contract", production)
        cancellations = production.replace("            std::string requestedMethod=method,requestedConfiguration=configuration;",
            "            pendingSwitch[index].reset();\n            std::string requestedMethod=method,requestedConfiguration=configuration;")
        wrong_grid = production.replace("resetLakeSamples=active.body().domain.samplesX;",
                                        "resetLakeSamples=state.requestedLakeSamples;")
        early_publish = production.replace("if(vk::frameOutcomeSubmitted(outcome))", "if(true)")
        staged = "switchDrawIdentity[i].emplace(publication.provenance.implementationId,publication.provenance.configurationId);"
        early_identity = production.replace(staged, staged + "\nswitchDrawIdentity[i]->publish("
            "state.methodIds[i],state.configurationIds[i],state.requestedMethodIds[i],state.requestedConfigurationIds[i]);")
        publication = ("                    switchDrawIdentity[i]->publish(state.methodIds[i],state.configurationIds[i],\n"
                       "                                                  state.requestedMethodIds[i],state.requestedConfigurationIds[i]);")
        skipped_identity = production.replace(publication, "")
        poll = block(production, "void Host::poll() {")
        commit = "                    (void)pendingSwitch[i]->commitCandidate();"
        renderer = "                    auto preparedRenderer=std::make_unique<water::WaterSurfaceRenderer>();"
        if poll.count(commit) != 1 or poll.count(renderer) != 1:
            raise AssertionError("private preparation ordering boundary changed")
        commit_first_poll = poll.replace(commit + "\n", "").replace(renderer, commit + "\n" + renderer)
        commit_first = production.replace(poll, commit_first_poll)
        caught = "catch(const std::exception& e) {rethrowNativeLoss(e);error=e.what();}"
        if poll.count(caught) != 1:
            raise AssertionError("preparation exception boundary changed")
        uncontained = production.replace(poll, poll.replace(caught, "catch(...) {throw;}"))
        flattened_native = production.replace(poll, poll.replace(caught, "catch(const std::exception& e) {error=e.what();}"))
        for name, mutation, rejection in (
            ("commit-before-renderer-negative-control", commit_first, "renderer preparation followed private commit"),
            ("uncontained-preparation-negative-control", uncontained, "ordinary preparation failure escaped host containment"),
            ("flattened-native-loss-negative-control", flattened_native, "native preparation loss was flattened"),
            ("early-cancel-negative-control", cancellations, "refusal lost pending owner"),
            ("pending-grid-negative-control", wrong_grid, "Backspace reset used pending grid"),
            ("early-publish-negative-control", early_publish, "refusal lost pending owner"),
            ("early-identity-negative-control", early_identity, "refusal changed admitted/requested metadata"),
            ("skipped-identity-negative-control", skipped_identity, "submitted preparation did not publish matching owners, identity and transport"),
        ):
            if mutation == production:
                raise AssertionError(f"mutation did not reach production branch: {name}")
            variant(name, mutation, rejection)
    finally:
        (scratch / "island_water_switch_branches.inc").write_text(production)


if __name__ == "__main__":
    main()
