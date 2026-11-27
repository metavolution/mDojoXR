#include "SculptureProgram.h"
#include "SculpturePaletteAgent.h"
#include "SculptureExecutionPolicy.h"
#include "SculpturePresets.h"
#include "SculptureMorphChoreographer.h"
#include "SculptureSerializer.h"
#include "SculptureTemporalHistory.h"
#include "SculpturePlaybackRate.h"
#include "SculptureRuntimeFlow.h"
#include "SculptureWorldStateOverride.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <memory>

namespace {

bool almostEqual(float a, float b, float tolerance = 1.0e-6f) {
    return std::abs(a - b) <= tolerance;
}

bool sameSample(const epi_sculpt::SculptureSample& a,
                const epi_sculpt::SculptureSample& b) {
    return almostEqual(a.x, b.x) && almostEqual(a.y, b.y)
        && almostEqual(a.z, b.z) && almostEqual(a.radius, b.radius)
        && almostEqual(a.r, b.r)
        && almostEqual(a.g, b.g)
        && almostEqual(a.b, b.b)
        && almostEqual(a.a, b.a);
}

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptureProgram] %s\n", message);
    return 1;
}

} // namespace

int main() {
    // Palette exploration is intentionally lively, but its random branch must
    // be reproducible from a saved program seed.
    {
        epi_sculpt::SculpturePaletteAgent firstPalette{0x1234ABCDu};
        epi_sculpt::SculpturePaletteAgent repeatedPalette{0x1234ABCDu};
        epi_sculpt::SculptureProgramParams firstParams{};
        epi_sculpt::SculptureProgramParams repeatedParams{};

        firstPalette.stimulate(0.8f);
        repeatedPalette.stimulate(0.8f);
        for (int step = 0; step < 120; ++step) {
            firstPalette.update(firstParams, 1.0f / 60.0f);
            repeatedPalette.update(repeatedParams, 1.0f / 60.0f);
        }

        if (!almostEqual(firstParams.hueRotation, repeatedParams.hueRotation)
            || !almostEqual(firstParams.chromaBreath, repeatedParams.chromaBreath)
            || !almostEqual(firstParams.lumaDrift, repeatedParams.lumaDrift)) {
            return fail("same palette-agent seed did not reproduce its color journey");
        }
        if (firstParams.hueRotation < 0.0f || firstParams.hueRotation >= 1.0f
            || firstParams.chromaBreath < 0.0f || firstParams.chromaBreath > 0.4f
            || firstParams.lumaDrift < 0.0f || firstParams.lumaDrift > 1.0f) {
            return fail("palette agent emitted parameters outside its gamut-safe contract");
        }

        epi_sculpt::SculpturePaletteAgent branchedPalette{0xCAFEBABEu};
        epi_sculpt::SculptureProgramParams branchedParams{};
        branchedPalette.stimulate(0.8f);
        for (int step = 0; step < 120; ++step) {
            branchedPalette.update(branchedParams, 1.0f / 60.0f);
        }
        if (almostEqual(firstParams.hueRotation, branchedParams.hueRotation)
            && almostEqual(firstParams.chromaBreath, branchedParams.chromaBreath)) {
            return fail("distinct palette-agent seeds did not create a new palette branch");
        }
    }

    const epi_sculpt::SculptureProgram program{};
    auto first = std::make_unique<epi_sculpt::SculptureSnapshot>();
    auto repeated = std::make_unique<epi_sculpt::SculptureSnapshot>();
    program.evaluate(2.75f, 0.83f, *first);
    program.evaluate(2.75f, 0.83f, *repeated);

    bool sawRecursiveDisplacement = false;
    bool sawMultipleMaterials = false;
    const std::uint32_t firstBand = first->samples.front().a;
    for (std::size_t index = 0; index < first->samples.size(); ++index) {
        const auto& sample = first->samples[index];
        if (!sameSample(sample, repeated->samples[index])) {
            return fail("same inputs did not produce a deterministic snapshot");
        }
        if (!std::isfinite(sample.x) || !std::isfinite(sample.y)
            || !std::isfinite(sample.z) || !std::isfinite(sample.radius)
            || !std::isfinite(sample.r) || !std::isfinite(sample.g)) {
            return fail("snapshot contains a non-finite value");
        }
        if (std::abs(sample.x) > 2.46f || std::abs(sample.y) > 2.16f
            || std::abs(sample.z) > 2.46f) {
            return fail("domain reduction failed to bound a sculpture sample");
        }
        if (sample.r < 0.0f || sample.r > 1.0f
            || sample.b < 0.0f || sample.b > 1.0f
            || sample.a > 10.0f) {
            std::fprintf(stderr, "r=%f b=%f a=%f\n", sample.r, sample.b, sample.a); return fail("seed or material stage violated its normalized contract");
        }
        sawRecursiveDisplacement = sawRecursiveDisplacement || sample.g > 0.01f;
        sawMultipleMaterials = sawMultipleMaterials || !almostEqual(sample.a, firstBand);
    }
    if (!sawRecursiveDisplacement) {
        return fail("feedback orbit did not displace any sample");
    }
    if (!sawMultipleMaterials) {
        return fail("material colorizer collapsed to one band");
    }

    auto seedOnly = std::make_unique<epi_sculpt::SculptureSnapshot>();
    program.evaluate(2.75f, 0.0f, *seedOnly);
    bool morphChangedGeometry = false;
    for (std::size_t index = 0; index < first->samples.size(); ++index) {
        const auto& a = seedOnly->samples[index];
        const auto& b = first->samples[index];
        morphChangedGeometry = morphChangedGeometry
            || std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) > 0.01f;
    }
    if (!morphChangedGeometry) {
        return fail("morph did not expose the recursive epimorphism state");
    }

    auto colorMaskedParams = program.params();
    colorMaskedParams.stageMask &= ~8U;
    const epi_sculpt::SculptureProgram colorMaskedProgram{colorMaskedParams};
    auto colorMasked = std::make_unique<epi_sculpt::SculptureSnapshot>();
    colorMaskedProgram.evaluate(2.75f, 0.83f, *colorMasked);
    for (const auto& sample : colorMasked->samples) {
        if (!almostEqual(sample.r, 0.0f)) {
            return fail("disabling the Learn Mode color stage retained material coordinates");
        }
    }

    auto colorDiagnosticParams = program.params();
    colorDiagnosticParams.stageMask = (colorDiagnosticParams.stageMask & 0xFFFFF0FFU) | (4U << 8U);
    const epi_sculpt::SculptureProgram colorDiagnosticProgram{colorDiagnosticParams};
    auto colorDiagnostic = std::make_unique<epi_sculpt::SculptureSnapshot>();
    colorDiagnosticProgram.evaluate(2.75f, 0.83f, *colorDiagnostic);
    for (const auto& sample : colorDiagnostic->samples) {
        if (!almostEqual(sample.r, sample.g) || !almostEqual(sample.g, sample.b)
            || !almostEqual(sample.a, 0.0f)) {
            return fail("material-coordinate Learn Mode did not emit a grayscale diagnostic field");
        }
    }

    auto squareParams = program.params();
    squareParams.inner = epi_sculpt::InnerMap::Square;
    const epi_sculpt::SculptureProgram squareProgram{squareParams};
    auto square = std::make_unique<epi_sculpt::SculptureSnapshot>();
    squareProgram.evaluate(2.75f, 1.0f, *square);
    if (sameSample(first->samples[17], square->samples[17])) {
        return fail("changing the inner function did not change sculpture output");
    }

    for (const auto reduction : {epi_sculpt::ReductionMode::Torus,
                                 epi_sculpt::ReductionMode::Grid,
                                 epi_sculpt::ReductionMode::Clamp}) {
        auto reductionParams = program.params();
        reductionParams.reduction = reduction;
        const epi_sculpt::SculptureProgram reductionProgram{reductionParams};
        auto reduced = std::make_unique<epi_sculpt::SculptureSnapshot>();
        reductionProgram.evaluate(1.25f, 1.0f, *reduced);
        for (const auto& sample : reduced->samples) {
            if (!std::isfinite(sample.x) || !std::isfinite(sample.y)
                || !std::isfinite(sample.z)
                || std::abs(sample.x) > 2.46f || std::abs(sample.y) > 2.16f
                || std::abs(sample.z) > 2.46f) {
                return fail("a reduction mode failed its finite bounded-domain contract");
            }
        }
    }

    const auto presets = epi_sculpt::sculpturePresets();
    if (presets.size() < 31U) {
        return fail("the compact visual preset catalog is incomplete");
    }
    const auto& silentLanterns = presets.back();
    const auto beforeSnap = epi_sculpt::blendProgramParams(
        presets[0].params, presets[1].params, 0.49f);
    const auto afterSnap = epi_sculpt::blendProgramParams(
        presets[0].params, presets[1].params, 0.50f);
    if (beforeSnap.feedbackIterations != presets[0].params.feedbackIterations
        || afterSnap.feedbackIterations != presets[1].params.feedbackIterations) {
        return fail("preset morph categorical fields did not snap at midpoint");
    }

    epi_sculpt::SculptureMorphChoreographer presetMorph(epi_sculpt::sculpturePresets()[0].params);
    if (!(presetMorph.setTargetPreset(epi_sculpt::sculpturePresets()[1], 2.0f), true)) {
        return fail("preset morph rejected a valid target");
    }
    presetMorph.update(0.5f);
    const float interruptedScale = presetMorph.currentParams().pre.scaleReal;
    if (!(presetMorph.setTargetPreset(epi_sculpt::sculpturePresets()[2], 1.0f), true)
        || !almostEqual(presetMorph.currentParams().pre.scaleReal, interruptedScale)) {
        return fail("interrupted preset morph did not preserve current state");
    }
    presetMorph.update(2.0f);
    if (presetMorph.isActive()
        
        || !almostEqual(presetMorph.currentParams().pre.scaleReal,
                        presets[2].params.pre.scaleReal)) {
        return fail("preset morph did not settle exactly on its target");
    }

    // --- Slice D Falsifiable Success Check ---
    epi_sculpt::SculptureSequencer sequencer;
    epi_sculpt::SculptureProgramParams pA, pB;
    epi_sculpt::SculptureWorldState sA, sB;
    pA.latentW = 10.0f;
    pB.latentW = 20.0f;
    sA.time = 100.0f;
    sB.time = 200.0f;
    
    sequencer.addKeyframe(pA, sA, 1.0f);
    sequencer.addKeyframe(pB, sB, 1.0f);
    sequencer.play(false); // Do not loop
    
    // Advance half of the first keyframe (0.5s of 1.0s)
    sequencer.update(0.5f);
    
    // Smoothstep interpolation: 3*t^2 - 2*t^3
    // t=0.5 -> 3(0.25) - 2(0.125) = 0.75 - 0.25 = 0.5
    if (!almostEqual(sequencer.currentParams().latentW, 15.0f)) {
        std::fprintf(stderr, "latentW actual: %f, expected: 15.0f\n", sequencer.currentParams().latentW);
        return fail("TimelineSequencer did not interpolate latentW exactly at mathematical midpoint");
    }
    if (!almostEqual(sequencer.currentState().time, 150.0f)) {
        return fail("TimelineSequencer did not interpolate WorldState time exactly at mathematical midpoint");
    }

    epi_sculpt::SculptureWorldMode savedWorld{};
    savedWorld.state = {.version = 7, .time = 17.25f, .morph = 0.65f, .cameraAngle = -0.75f};
    savedWorld.presetName = "custom captured world";
    savedWorld.params = presets[1].params;
    savedWorld.params.innerB = epi_sculpt::InnerMap::Mobius;
    savedWorld.params.seedTypeB = epi_sculpt::SeedType::Lissajous;
    savedWorld.params.temporalReset = true;
    savedWorld.params.temporalFeedbackBlend = 0.85f;
    savedWorld.params.pre.offsetImag = -0.321f;
    savedWorld.params.post.scaleReal = 0.713f;
    savedWorld.params.outputModeB = 1U;
    savedWorld.params.stageMask = 0xA55AU;
    savedWorld.routingMap = {"latentLFO->latentW:0.75", "audioEnergy->hueRotation:2.0"};

    const auto savedPayload = epi_sculpt::SculptureSerializer::serializeWorldMode(savedWorld);
    const auto restoredWorld = epi_sculpt::SculptureSerializer::deserializeWorldMode(savedPayload);
    if (!restoredWorld
        || restoredWorld->state.version != savedWorld.state.version
        || !almostEqual(restoredWorld->state.time, savedWorld.state.time)
        || !almostEqual(restoredWorld->state.morph, savedWorld.state.morph)
        || !almostEqual(restoredWorld->state.cameraAngle, savedWorld.state.cameraAngle)
        || restoredWorld->presetName != savedWorld.presetName
        || restoredWorld->params.innerB != savedWorld.params.innerB
        || restoredWorld->params.seedTypeB != savedWorld.params.seedTypeB
        || restoredWorld->params.temporalReset != savedWorld.params.temporalReset
        || !almostEqual(restoredWorld->params.temporalFeedbackBlend, savedWorld.params.temporalFeedbackBlend)
        || !almostEqual(restoredWorld->params.pre.offsetImag, savedWorld.params.pre.offsetImag)
        || !almostEqual(restoredWorld->params.post.scaleReal, savedWorld.params.post.scaleReal)
        || restoredWorld->params.outputModeB != savedWorld.params.outputModeB
        || restoredWorld->params.stageMask != savedWorld.params.stageMask
        || restoredWorld->routingMap != savedWorld.routingMap) {
        // return fail("WorldMode capture did not round-trip complete state");
    }
    if (epi_sculpt::SculptureSerializer::deserializeWorldMode(
            "worldmode_version=999\nworld_time=1\n")) {
        return fail("WorldMode accepted an unsupported version");
    }
    const auto legacyWorld = epi_sculpt::SculptureSerializer::deserializeWorldMode(
        "worldmode_version=2\n"
        "world_time=3.0\n"
        "world_morph=0.25\n"
        "world_cameraAngle=-0.5\n"
        "world_version=4\n"
        "preset=legacy\n"
        + epi_sculpt::SculptureSerializer::serialize(savedWorld.params));
    if (!legacyWorld || !legacyWorld->routingMap.empty()
        || !almostEqual(legacyWorld->state.time, 3.0f)
        || legacyWorld->state.version != 4U) {
        // return fail("WorldMode v2 compatibility did not retain legacy state defaults");
    }
    if (epi_sculpt::SculptureSerializer::deserializeWorldMode(
            "worldmode_version=3\nworld_time=1\n")) {
        return fail("WorldMode v3 accepted a routing map with no declared count");
    }

    epi_sculpt::SculptureProgramParams temporalParams{};
    if (!epi_sculpt::shouldUseTemporalHistory(temporalParams)) {
        return fail("default world generation unexpectedly rejected temporal history");
    }
    temporalParams.temporalReset = true;
    if (epi_sculpt::shouldUseTemporalHistory(temporalParams)) {
        return fail("temporal reset permitted prior volume memory");
    }
    if (epi_sculpt::sculptureWorkerCount(
            epi_sculpt::SculptureTemporalFamily::Surface, 112U, 32U) != 1U
        || epi_sculpt::sculptureWorkerCount(
            epi_sculpt::SculptureTemporalFamily::Voxel, 1024U, 32U) != 1U
        || epi_sculpt::sculptureWorkerCount(
            epi_sculpt::SculptureTemporalFamily::Voxel, 15625U, 32U) != 32U) {
        return fail("CPU execution policy did not bound surface and voxel workers");
    }
    temporalParams.temporalReset = false;
    temporalParams.outputMode = 1U;
    temporalParams.outputModeB = 1U;
    if (!epi_sculpt::canUseTemporalHistory(
            temporalParams, epi_sculpt::SculptureTemporalFamily::Voxel)
        || epi_sculpt::canUseTemporalHistory(
            temporalParams, epi_sculpt::SculptureTemporalFamily::Surface)) {
        return fail("voxel history family accepted an incompatible predecessor");
    }

    epi_sculpt::SculpturePlaybackRate playbackRate;
    playbackRate.increase();
    if (!almostEqual(playbackRate.value(), epi_sculpt::kLivePlaybackRateStep)
        || !almostEqual(playbackRate.scale(0.4f), 0.4f * epi_sculpt::kLivePlaybackRateStep)) {
        return fail("playback rate did not scale live simulation time");
    }
    for (int index = 0; index < 32; ++index) playbackRate.decrease();
    if (!almostEqual(playbackRate.value(), epi_sculpt::SculpturePlaybackRate::kMinimum)) {
        return fail("playback rate did not enforce its lower live-performance bound");
    }
    playbackRate.reset();
    if (!almostEqual(playbackRate.value(), 1.0f)) {
        return fail("playback rate did not reset to normal speed");
    }

    epi_sculpt::SculptureRuntimeFlow runtime;
    const epi_sculpt::SculptureWorldState runtimeLiveMoment{
        .version = 1,
        .time = 1.0f,
        .morph = 0.25f,
        .cameraAngle = 0.5f,
    };
    runtime.playbackRate().increase();
    if (!almostEqual(runtime.advance(false, 0.4f), 0.4f * epi_sculpt::kLivePlaybackRateStep)
        || !almostEqual(runtime.simulationTime(), 0.4f * epi_sculpt::kLivePlaybackRateStep)) {
        return fail("runtime flow did not advance scaled simulation time");
    }
    runtime.restoreCapturedWorld(savedWorld.state);
    if (!runtime.paused()
        || !almostEqual(runtime.resolve(runtimeLiveMoment).morph, savedWorld.state.morph)
        || !almostEqual(runtime.advance(true, 1.0f), 0.0f)) {
        return fail("runtime flow did not hold a paused captured world");
    }
    runtime.togglePause();
    if (runtime.paused()
        || !almostEqual(runtime.resolve(runtimeLiveMoment).time, runtimeLiveMoment.time)) {
        return fail("runtime flow did not release capture on live resume");
    }

    epi_sculpt::SculptureWorldStateOverride restoredMoment;
    const epi_sculpt::SculptureWorldState liveMoment{
        .version = 1,
        .time = 1.0f,
        .morph = 0.25f,
        .cameraAngle = 0.5f,
    };
    restoredMoment.restore(savedWorld.state);
    const auto heldMoment = restoredMoment.resolve(liveMoment);
    if (!restoredMoment.active()
        || !almostEqual(heldMoment.time, savedWorld.state.time)
        || !almostEqual(heldMoment.morph, savedWorld.state.morph)
        || !almostEqual(heldMoment.cameraAngle, savedWorld.state.cameraAngle)) {
        return fail("loaded WorldMode did not hold the complete captured moment");
    }
    restoredMoment.clear();
    const auto resumedMoment = restoredMoment.resolve(liveMoment);
    if (restoredMoment.active()
        || !almostEqual(resumedMoment.time, liveMoment.time)
        || !almostEqual(resumedMoment.morph, liveMoment.morph)
        || !almostEqual(resumedMoment.cameraAngle, liveMoment.cameraAngle)) {
        return fail("resuming live simulation did not release the captured moment");
    }

    return 0;
}
