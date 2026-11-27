"""Actual active-pair and particle-history contracts; native effects are controlled."""
from pathlib import Path
import argparse
import os
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def extracted(host, renderer):
    drawable_source = (ROOT / "mGFX/src/Drawable.cpp").read_text()
    drawable = "\n".join(block(drawable_source, marker).replace("Drawable::", "Draw::", 1)
        for marker in ("bool Drawable::tryAtomicExternalStreams(", "bool Drawable::tryAtomicOwnedDraws(",
                       "bool Drawable::tryOwnedAlternatives("))
    if "DrawSelection Drawable::drawSelection(" in drawable_source:
        drawable += "\n" + block(drawable_source,"DrawSelection Drawable::drawSelection(").replace("Drawable::","Draw::",1)
    else:
        drawable += "\nmgfx::DrawSelection Draw::drawSelection() { return {}; }\n"
    coverage = (SCULPT / "island01/IslandWaterCoverage.h").read_text()
    profile = "namespace epi::island01 {\n" + "\n".join(
        block(coverage, marker) + ";" for marker in (
            "struct alignas(16) IslandWaterEdgeSample", "struct IslandWaterEdgeProfile")) + "\n}\n"
    profile += "\n" + block(host, "struct WaterRecordingDiagnostics {") + ";\n"
    helpers = "\n".join(block(host, marker) for marker in (
        "bool samePublication(", "bool usesExternal("))
    helpers += "\n" + block(host, "struct SeamPresentationHistory") + ";\n"
    native = "namespace epi_sculpt::water {\n" + "\n".join(block(renderer, marker) + suffix
        for marker, suffix in (
            ("bool sameDomain(", ""), ("bool sameLineage(", ""),
            ("struct WaterSurfaceRenderer::TemporalState", ";"),
            ("struct WaterSurfaceRenderer::PairDrawState", ";")))
    if "bool sameSeamInputs(" in renderer:
        native += "\n" + block(renderer, "bool sameSeamInputs(")
        native += "\n" + block(renderer, "std::optional<std::uint64_t> WaterSurfaceRenderer::retainedSurfaceGeneration(")
    else:
        # The pre-repair renderer qualified reuse by its mutable preparation
        # counter. Keep that exact predicate for the historical negative control.
        predicate = next(line.strip() for line in renderer.splitlines()
                         if line.strip().startswith("const bool sameCurrent ="))
        native += ("\nstd::optional<std::uint64_t> WaterSurfaceRenderer::retainedSurfaceGeneration("
                   "const WaterPublication&,FieldSchema,bool) const {\n"
                   "const auto current=temporal_->current;\n" + predicate +
                   "\nreturn sameCurrent ? std::optional(current->generation) : std::nullopt;\n}\n")
    native += "\n" + block(renderer, "void WaterSurfaceRenderer::setSeamProfile(")
    native += "\n" + block(renderer, "bool solidTouchesPairEdge(")
    native += "\n" + block(renderer, "bool WaterSurfaceRenderer::drawSeamPair(")
    native += "\n}\n"
    native = native.replace("namespace epi_sculpt::water {", "namespace epi_sculpt::water {\n"
        + block(renderer, "const WaterField* find("), 1)
    # Run the actual native-history commit body with controlled allocation/draw.
    draw = block(renderer, "bool WaterSurfaceRenderer::draw(")
    if "    const auto retained=retainedSurfaceGeneration(" in draw:
        selection_start = draw.index("    const auto retained=retainedSurfaceGeneration(")
        selection = draw[selection_start:draw.index("    const auto compatible =", selection_start)]
    else:
        selection = ("const auto retained=retainedSurfaceGeneration(p,source->schema,contextChanged);\n"
                     "const auto surfaceGeneration=retained.value_or(generation_);\n")
    commit = draw[draw.index("    struct TemporalCommit {"):draw.index("    WaterPresentationObservation observation;")]
    if "surfaceGeneration" not in commit:
        commit = commit.replace("generation_", "surfaceGeneration")
    commit_start = host.index("            if(pairDrawn && proposedOcean && proposedCoast && proposedProfile)")
    host_commit = host[commit_start:host.index("        if(state.runtimeReconstructionEvent", commit_start)]
    recording = block(host, "            const auto recordActiveOcean=[&]() -> bool") + ";\n"
    eligibility = block(host, "        const auto sameActiveInstance=[&](") + ";\n"
    start = host.index("        if(!sameActiveInstance(0,fullOceanFallback))")
    end = host.index("        auto env=comparing?", start)
    frame = ("FrameResult Host::frame(bool submitted) {\n++engine.attempt;draw.m_items.clear();engine.publicationInFrame.clear();\n"
             "if(engine.preservePrefix)draw.m_items.push_back(\"unrelated\");\n" + eligibility + host[start:end] +
             "\nFrameResult result;\nstd::array<const water::WaterPublication*,4> frameWater{};\n"
             "std::array<bool,4> waterDrawn{},frameInspectionDataAvailable{};\n"
             "std::array<std::optional<water::WaterPresentationObservation>,4> frameWaterPresentation;\n"
             "std::array<std::optional<double>,4> frameInspectionAge;\n"
             "bool pairAttempted=false,pairDrawn=false,fullOceanDrawn=false;\n"
             "WaterRecordingDiagnostics waterRecording;waterRecording.enabled=true;\n" + recording +
             "result.recorded=recordActiveOcean();\nresult.pair=pairDrawn;\n"
             "result.drawn=waterDrawn[0] || waterDrawn[2];\n"
             "result.observation=bool(frameWaterPresentation[0]) || bool(frameWaterPresentation[2]);\n"
             "result.inspection=frameInspectionDataAvailable[0] || frameInspectionDataAvailable[2];\n"
             "result.diagnostic=waterRecording;\n"
             "if(frameWater[0])result.ocean=frameWater[0]->provenance;\n"
             "if(frameWater[2])result.coast=frameWater[2]->provenance;\n"
             "engine.loop.settle(submitted);\nconst bool outcome=submitted;\nif(vk::frameOutcomeSubmitted(submitted)) {\n" +
             host_commit + "\nproposedOcean.reset();proposedCoast.reset();proposedProfile.reset();\nreturn result;\n}\n")
    return profile, helpers, native, commit, frame, selection, drawable


def extracted_particle_history(renderer):
    particle = block(renderer,
        "std::optional<WaterSurfaceRenderer::ParticleSelection> WaterSurfaceRenderer::prepareParticleSelection(")
    start = "    auto drawn=std::make_shared<bool>(false);"
    end = "    WaterPresentationObservation observation{"
    if particle.count(start) != 1 or particle.count(end) != 1:
        raise AssertionError("particle history registration boundary changed")
    commit = particle[particle.index(start):particle.index(end)]
    # Keep both the held-sample guard and the real callback registration.
    block(commit, "    if (!same) {")
    block(commit, "        struct ParticleTemporalCommit {")
    cleanup = "if (!engine.frameLoop().enqueueSubmitCommit([reject](bool ok) noexcept { if (!ok) reject.reject(); })) return {};"
    if particle.count(cleanup) != 2:
        raise AssertionError("particle snapshot/blend rejection registration changed")
    return commit, cleanup


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/active-water-fallback")
    parser.add_argument("--before", type=Path, help="Historical source directory; expect the regression assertion")
    parser.add_argument("--negative-controls", action="store_true", help="Check thirteen surgical rejection controls")
    args = parser.parse_args()
    output = args.output.resolve(); output.relative_to(ROOT); output.mkdir(parents=True, exist_ok=True)
    before = args.before.resolve() if args.before else None
    if before: before.relative_to(ROOT)
    host = ((before / "island01_demo.cpp") if before else SCULPT / "island01/island01_demo.cpp").read_text()
    renderer = ((before / "WaterSurfaceRenderer.cpp") if before else SCULPT / "water/WaterSurfaceRenderer.cpp").read_text()
    profile, helpers, native, commit, frame, selection, drawable = extracted(host, renderer)
    particle_commit, particle_cleanup = extracted_particle_history(renderer)
    compiler = shlex.split(os.environ.get("CXX", "c++"))

    def variant(name, native_source, frame_source, rejection=None, commit_source=commit,
                drawable_source=drawable, particle_source=particle_commit):
        for filename, source in (("active_profile.inc", profile), ("active_helpers.inc", helpers),
                ("active_native.inc", native_source), ("active_commit.inc", commit_source), ("active_frame.inc", frame_source),
                ("active_generation.inc", selection), ("active_drawable.inc", drawable_source),
                ("active_particle_commit.inc", particle_source), ("active_particle_cleanup.inc", particle_cleanup)):
            (output / filename).write_text(source)
        # Controls are transient counterexamples; reuse their executable while
        # preserving the passing baseline and per-control assertion evidence.
        binary = output / ("negative-control" if rejection else name)
        run(compiler + ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
            "-Wno-misleading-indentation", f"-I{SCULPT}", f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}", f"-I{output}",
            str(ROOT / "mGFX/tests/test_island_water_active_fallback.cpp"), "-o", str(binary)])
        result = run([str(binary)], expected_success=rejection is None)
        if rejection and rejection not in result.stderr:
            raise AssertionError(name + " failed outside the regression assertion: " + result.stderr)
        print(name + ": " + ("expected rejection" if rejection else result.stdout.strip()), flush=True)

    variant("contract", native, frame, "refused candidate regressed to bootstrap" if before else None)
    if args.negative_controls and not before:
        def replace_once(source, old, new):
            if source.count(old) != 1: raise AssertionError("mutation boundary changed: " + old)
            return source.replace(old, new, 1)
        key = block(native, "std::optional<std::uint64_t> WaterSurfaceRenderer::retainedSurfaceGeneration(")
        broken_key = key[:key.index("{")+1] + "return std::nullopt;}"
        try:
            variant("no-retained-generation", replace_once(native,key,broken_key), frame,
                    "refused candidate lost the submitted pair")
            variant("no-pair-retry", native, replace_once(frame,"(retryRetainedPair || !proposedProfile)", "(!proposedProfile)"),
                    "refused candidate lost the submitted pair")
            variant("no-submission-guard", native, replace_once(frame,"if(vk::frameOutcomeSubmitted(submitted))", "if(true)"),
                    "aborted candidate discarded the submitted pair")
            variant("older-bootstrap-allowed", native, replace_once(frame,"if(pairedOcean && (fallback->", "if(false && pairedOcean && (fallback->"),
                    "refused candidate regressed to bootstrap")
            variant("same-frame-host-retry", native, replace_once(frame,"result.recorded=recordActiveOcean();",
                "result.recorded=recordActiveOcean();\nif(!result.recorded && pairedOcean && pairedCoast && pairedProfile) {"
                "proposedOcean=*pairedOcean;proposedCoast=*pairedCoast;proposedProfile=pairedProfile;recordActiveOcean();}"),
                    "pair refusal diagnostics lost current error or fallback decision")
            variant("no-selected-history-guard", native, frame,
                    "outer rollback promoted unselected water history",
                    commit_source=replace_once(commit,"commit->selection.selected() && ",""))
            variant("replaced-fallback-still-selected", native, frame,
                    "replaced fallback promoted water history",
                drawable_source=replace_once(drawable,"fallbackSelection.reject();\n        m_dq->eraseItems",
                                             "m_dq->eraseItems"))
            variant("no-ocean-transaction", native, replace_once(frame,
                    "draw.tryAtomicOwnedDraws(std::ref(record))", "record()"),
                    "horizon refusal retained partial ocean draws")
            variant("horizon-refusal-ignored", native, replace_once(frame,
                    "if(!horizonRecorded)return false;", "if(false && !horizonRecorded)return false;"),
                    "horizon refusal published partial ocean facts")
            variant("particle-no-selection-guard", native, frame,
                    "particle eligibility matrix promoted rejected history",
                    particle_source=replace_once(particle_commit," && commit->selection.selected()",""))
            variant("particle-no-submission-guard", native, frame,
                    "particle eligibility matrix promoted rejected history",
                    particle_source=replace_once(particle_commit,"ok && ",""))
            variant("particle-no-drawn-guard", native, frame,
                    "particle eligibility matrix promoted rejected history",
                    particle_source=replace_once(particle_commit,"*commit->drawn && ",""))
            variant("particle-held-promotes", native, frame,
                    "held particle sample queued history promotion",
                    particle_source=replace_once(particle_commit,"if (!same)","if (true)"))
        finally:
            (output / "active_native.inc").write_text(native)
            (output / "active_frame.inc").write_text(frame)
            (output / "active_commit.inc").write_text(commit)
            (output / "active_drawable.inc").write_text(drawable)
            (output / "active_particle_commit.inc").write_text(particle_commit)


if __name__ == "__main__":
    main()
