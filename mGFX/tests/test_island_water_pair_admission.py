"""Execute Island pair admission and submitted publication without a native backend."""
from pathlib import Path
import argparse
import os
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def extracted(source):
    helpers = block(source, "bool adjustableLakeGrid(") + "\n" + block(source, "void applyLakeGrid(")
    pair = block(source, "    auto prepareCoastalPair=[&](") + ";\n"
    factory = block(source, "    auto prepareWaterSwitch=[&](") + ";\n"
    return (helpers + "\nstd::string PairHost::request(unsigned index, const std::string& method,"
            "const std::string& configuration, island::IslandWaterSwitchPurpose purpose) {\n"
            + pair + factory + "\nreturn prepareWaterSwitch(index,method,configuration,std::nullopt,purpose);\n}\n"
            "std::string PairHost::requestPair(const std::string& oceanMethod,const std::string& oceanConfiguration,"
            "const std::string& coastMethod,const std::string& coastConfiguration,"
            "std::uint64_t oceanGeneration,std::uint64_t coastGeneration) {\n"
            + pair + "\nreturn prepareCoastalPair(oceanMethod,oceanConfiguration,coastMethod,coastConfiguration,"
            "oceanGeneration,coastGeneration);\n}\n" + frame_source(source))


def frame_source(source):
    drawable = (ROOT / "mGFX/src/Drawable.cpp").read_text()
    alternatives = block(drawable, "bool Drawable::tryOwnedAlternatives(")
    alternatives = alternatives.replace("Drawable::tryOwnedAlternatives", "FixtureDrawable::tryOwnedAlternatives", 1)
    declarations = []
    for line in (
        "        std::array<bool,4> switchDrawAttempted{},switchDrawSelected{};",
        "        std::array<std::optional<island::IslandWaterSwitchIdentity>,4> switchDrawIdentity;",
        "        std::array<std::string,4> switchDrawError;",
    ):
        if source.count(line) != 1:
            raise AssertionError(f"pair frame declaration changed: {line!r}")
        declarations.append(line)
    recording = block(source, "            if(!frameHidesWater && pairSwitchPending && switchPairReady && !firstFamily")
    submitted = block(source, "        if(vk::frameOutcomeSubmitted(outcome)) {")
    promotion = block(submitted, "            if(switchDrawSelected[0] && switchDrawSelected[2]) {")
    refusal = block(submitted, "else if(switchDrawAttempted[0] && !switchDrawSelected[0]) {")
    guard = submitted[:submitted.index("{") + 1]
    rollback = block(source, "    const auto rollbackRequestedWater=[&](") + ";\n"
    return alternatives + "\nFrameResult PairHost::frame(const FrameInputs& inputs) {\n" + "\n".join(declarations) + r'''
        FixtureEngine engine; engine.inputs=inputs; engine.loop.active=inputs.active;
        FixtureDrawQueue queue; queue.m_items={7};
        FixtureDrawable draw{&engine,&queue};
        FrameResult result;
        const auto activeMethods=state.methodIds, activeConfigurations=state.configurationIds;
        const auto requestedMethods=state.requestedMethodIds, requestedConfigurations=state.requestedConfigurationIds;
        engine.observeCandidate=[&] {
            result.staged &= bool(switchDrawIdentity[0]) && bool(switchDrawIdentity[2]);
            result.unchangedDuringRecording &= state.methodIds==activeMethods && state.configurationIds==activeConfigurations &&
                state.requestedMethodIds==requestedMethods && state.requestedConfigurationIds==requestedConfigurations;
        };
        const auto recordActiveOcean=[&] {queue.m_items.push_back(100);return inputs.fallback;};
        bool frameHidesWater=false,firstFamily=false,pending=false,comparing=false,comparisonRequested=false;
        struct {bool pending=false;} worldStatus;
        int frameInspection=0,look=0;
        std::array<int,4> waterMaterials{};
        bool pairAttempted=false,pairDrawn=false,fullOceanDrawn=false;
        std::array<const water::WaterPublication*,4> frameWater{};
        std::array<bool,4> waterDrawn{},frameInspectionDataAvailable{};
        std::array<std::optional<int>,4> frameWaterPresentation;
        std::array<std::optional<double>,4> frameInspectionAge;
''' + recording + "\n" + rollback + "\nconst bool outcome=inputs.submitted;\n" + guard + promotion + "\n" + refusal + r'''
        }
        result.selected={switchDrawSelected[0],switchDrawSelected[2]};
        result.attempted={switchDrawAttempted[0],switchDrawAttempted[2]};
        result.surfaceCalls=engine.surfaceCalls; result.horizonCalls=engine.horizonCalls;
        result.items=std::move(queue.m_items);
        return result;
    }
'''


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError(f"pair mutation boundary is not unique: {old!r}")
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/pair-switch-admission")
    args = parser.parse_args()
    scratch, library = args.output.resolve(), args.library.resolve()
    scratch.relative_to(ROOT)
    library.relative_to(ROOT)
    if not library.is_file():
        raise AssertionError(f"missing water-contract archive: {library}")
    scratch.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Wno-misleading-indentation",
             f"-I{SCULPT}", f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}", f"-I{scratch}", "-pthread"]
    source = (SCULPT / "island01/island01_demo.cpp").read_text()
    production = extracted(source)

    def variant(name, branches, rejection=None):
        (scratch / "island_water_pair_branches.inc").write_text(branches)
        binary = scratch / name
        run(compiler + flags + [str(ROOT / "mGFX/tests/test_island_water_pair_admission.cpp"),
                               str(library), "-o", str(binary)])
        result = run([str(binary)], rejection is None)
        if rejection and rejection not in result.stderr:
            raise AssertionError("pair negative control failed outside intended assertion: " + result.stderr)
        print(f"{name}: {'PASS' if rejection is None else 'expected rejection'}", flush=True)

    try:
        variant("contract", production)
        pair = block(source, "    auto prepareCoastalPair=[&](")
        factory = block(source, "    auto prepareWaterSwitch=[&](")
        coast_request = "            error=coast->requestSwitch("
        early_cancel = replace_once(source, coast_request,
                                    "            pendingSwitch[0].reset();\n" + coast_request)
        metadata = replace_once(factory, "                if(error.empty()) {", "                if(true) {")
        early_metadata = replace_once(source, factory, metadata)
        wrong_partner = replace_once(source, "index==0?method:state.requestedMethodIds[0]",
                                     "index==0?method:state.methodIds[0]")
        swallowed = replace_once(pair, "rethrowNativeLoss(e);return e.what();", "return e.what();")
        flattened_native = replace_once(source, pair, swallowed)
        staged = "                        switchDrawIdentity[0].emplace(oceanPublication.provenance.implementationId,oceanPublication.provenance.configurationId);"
        early_identity = replace_once(source, staged, staged + "\nswitchDrawIdentity[0]->publish("
            "state.methodIds[0],state.configurationIds[0],state.requestedMethodIds[0],state.requestedConfigurationIds[0]);")
        missing_staging = replace_once(source,
            "                        switchDrawIdentity[2].emplace(coastPublication.provenance.implementationId,coastPublication.provenance.configurationId);", "")
        submitted = block(source, "        if(vk::frameOutcomeSubmitted(outcome)) {")
        promotion = block(submitted, "            if(switchDrawSelected[0] && switchDrawSelected[2]) {")
        skipped = replace_once(promotion, "switchDrawIdentity[i]->publish(", "if(i==0) switchDrawIdentity[i]->publish(")
        skipped_identity = replace_once(source, promotion, skipped)
        for name, mutation, rejection in (
            ("early-pair-cancel", early_cancel, "refusal changed pending pair owners"),
            ("early-requested-metadata", early_metadata, "refusal changed requested pair metadata"),
            ("active-partner-instead-of-requested", wrong_partner, "one-member edit lost partner requested identity"),
            ("flattened-native-loss", flattened_native, "native pair preparation loss was flattened"),
        ):
            variant(name, extracted(mutation), rejection)
        for name, branches, rejection in (
            ("identity-during-recording", extracted(early_identity), "pair identity published during recording"),
            ("missing-coast-staging", extracted(missing_staging), "both pair identities were not staged before candidate draws"),
            ("skipped-coast-publication", extracted(skipped_identity), "submitted pair identity did not match selected publications"),
            ("publication-without-submission", replace_once(production,
                "if(vk::frameOutcomeSubmitted(outcome))", "if(true)"), "request changed active pair owners or transport"),
        ):
            variant(name, branches, rejection)
    finally:
        (scratch / "island_water_pair_branches.inc").write_text(production)


if __name__ == "__main__":
    main()
