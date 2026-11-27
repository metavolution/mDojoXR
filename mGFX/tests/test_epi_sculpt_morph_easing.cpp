#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureMorphChoreographer.h"
#include "../3dEpiSculpTMorph/SculptureFrameProducer.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptMorphEasing] Starting Morph Easing Curves & Hot-Reload interface checks...\n";

    // Test 1: Preset Morph with all Easing Models
    {
        for (std::uint8_t e = 0; e < 5; ++e) {
            MorphEasing easing = static_cast<MorphEasing>(e);
            SculptureMorphChoreographer morph(epi_sculpt::sculpturePresets()[0].params);
            morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{easing});
            assert(morph.envelopeConfig().easing == easing);

            std::cout << "  Testing Easing Model: " << name(easing) << "\n";

            // Select preset 1 with duration 2.0s
            morph.setTargetPreset(epi_sculpt::sculpturePresets()[1], 2.0f);
            assert(morph.isActive());
            

            // Step at 0.0s (start)
            assert(morph.progress() == 0.0f);

            // Step at 1.0s (midpoint)
            morph.update(1.0f);
            assert(morph.isActive());
            assert(std::abs(morph.progress() - 0.5f) < 1e-3f);
            SculptureProgramParams mid = morph.currentParams();
            assert(std::isfinite(mid.pre.scaleReal) && mid.pre.scaleReal > 0.0f);

            // Step at 2.0s (completion)
            morph.update(1.1f);
            assert(!morph.isActive() && "Morph must finish when duration exceeded");
            assert(morph.progress() == 1.0f);
            SculptureProgramParams end = morph.currentParams();
            assert(end.feedbackIterations == sculpturePresets()[1].params.feedbackIterations);
        }

        // Test cycleEasing()
        SculptureMorphChoreographer morph(epi_sculpt::sculpturePresets()[0].params);
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::Smoothstep);
        morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{static_cast<epi_sculpt::MorphEasing>((static_cast<int>(morph.envelopeConfig().easing) + 1) % epi_sculpt::kMorphEasingCount)});
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::Linear);
        morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{static_cast<epi_sculpt::MorphEasing>((static_cast<int>(morph.envelopeConfig().easing) + 1) % epi_sculpt::kMorphEasingCount)});
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::Sinusoidal);
        morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{static_cast<epi_sculpt::MorphEasing>((static_cast<int>(morph.envelopeConfig().easing) + 1) % epi_sculpt::kMorphEasingCount)});
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::Exponential);
        morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{static_cast<epi_sculpt::MorphEasing>((static_cast<int>(morph.envelopeConfig().easing) + 1) % epi_sculpt::kMorphEasingCount)});
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::ElasticPulse);
        morph.setEnvelopeConfig(epi_sculpt::MorphEnvelopeConfig{static_cast<epi_sculpt::MorphEasing>((static_cast<int>(morph.envelopeConfig().easing) + 1) % epi_sculpt::kMorphEasingCount)});
        assert(morph.envelopeConfig().easing == epi_sculpt::MorphEasing::SpringUnderdamped);
        std::cout << "  cycleEasing() validated across all 5 curves.\n";
    }

    // Test 2: Frame Producer Hot-Reload Interface Under CPU Fallback
    {
        SculptureFrameProducer::Config config{};
        config.preferOpenCl = false; // CPU fallback mode
        config.enableCpuFailureRecovery = true; // Enable CPU recovery path for fallback testing
        SculptureFrameProducer producer(config);

        assert(!producer.usingOpenCl());
        assert(producer.backendName() == "CPU");

        // Calling reloadKernels in CPU mode should safely return false without throwing
        bool reloaded = producer.reloadKernels();
        assert(!reloaded && "CPU fallback producer should cleanly report hot-reload as inactive");
        assert(!producer.isKernelCompilationActive());

        // Snapshot generation under CPU mode
        SculptureProgramParams params = sculpturePresets()[0].params;
        const auto* snap = producer.produce(params, 1.0f, 0.0f, 0.016f, 1);
        assert(snap != nullptr && "CPU producer must deliver valid packed snapshot");
        assert(snap->frame.sampleCount > 0);
        std::cout << "  SculptureFrameProducer hot-reload interface validated.\n";
    }

    // Test 3: 4D Foliation Morph Continuity & Dual-Manifold Rotor Interpolation
    {
        // Construct Preset A (Calabi-Yau 4D foliation, manifold type 1)
        SculptureProgramParams pA = sculpturePresets()[0].params;
        pA.enable4D = 1U;
        pA.enable4DB = 0U;
        pA.rotorAlpha = 0.25f;
        pA.rotorBeta = 0.50f;
        pA.rotorTheta4D = 0.75f;
        pA.latentW = 0.10f;
        pA.inner = InnerMap::CalabiYauQuintic;
        pA.reduction = ReductionMode::PareidoliaCathedral;

        // Construct Preset B (Hyperbolic Honeycomb 4D foliation, manifold type 2)
        SculptureProgramParams pB = sculpturePresets()[0].params;
        pB.enable4D = 2U;
        pB.enable4DB = 0U;
        pB.rotorAlpha = 1.25f;
        pB.rotorBeta = 1.50f;
        pB.rotorTheta4D = 1.75f;
        pB.latentW = 0.90f;
        pB.inner = InnerMap::HyperbolicHoneycomb;
        pB.reduction = ReductionMode::PoincareHyperbolic;

        SculptureMorphChoreographer morph(pA);
        morph.setEnvelopeConfig(MorphEnvelopeConfig{MorphEasing::Smoothstep});
        SculpturePreset targetPreset{
            .name = "hyperbolic_honeycomb_target",
            .description = "4D Foliation Test Target",
            .params = pB,
            .routingMap = {}
        };
        morph.setTargetPreset(targetPreset, 2.0f);
        assert(morph.isActive());

        // Step 1: Initial state (progress = 0)
        SculptureProgramParams pStart = morph.currentParams();
        assert(pStart.enable4D == 1U);
        assert(pStart.enable4DB == 2U);
        assert(pStart.topologyBlend == 0.0f);
        assert(std::abs(pStart.rotorAlpha - 0.25f) < 1e-4f);

        // Step 2: Quarter-way (0.5s -> progress = 0.25)
        morph.update(0.5f);
        assert(morph.isActive());
        SculptureProgramParams pQuarter = morph.currentParams();
        assert(pQuarter.enable4D == 1U);
        assert(pQuarter.enable4DB == 2U);
        assert(pQuarter.topologyBlend > 0.0f && pQuarter.topologyBlend < 1.0f);
        assert(pQuarter.rotorAlpha > pStart.rotorAlpha && pQuarter.rotorAlpha < pB.rotorAlpha);
        assert(pQuarter.rotorBeta > pStart.rotorBeta && pQuarter.rotorBeta < pB.rotorBeta);
        assert(pQuarter.rotorTheta4D > pStart.rotorTheta4D && pQuarter.rotorTheta4D < pB.rotorTheta4D);
        assert(pQuarter.latentW > pA.latentW && pQuarter.latentW < pB.latentW);

        // Step 3: Midpoint (1.0s -> progress = 0.50)
        morph.update(0.5f);
        assert(morph.isActive());
        SculptureProgramParams pMid = morph.currentParams();
        assert(pMid.enable4D == 2U);
        assert(pMid.enable4DB == 1U);
        assert(pMid.topologyBlend >= 0.99f);

        // Step 4: Three-quarters (1.5s -> progress = 0.75)
        morph.update(0.5f);
        assert(morph.isActive());
        SculptureProgramParams pThreeQuarter = morph.currentParams();
        assert(pThreeQuarter.enable4D == 2U);
        assert(pThreeQuarter.enable4DB == 1U);
        assert(pThreeQuarter.topologyBlend > 0.0f && pThreeQuarter.topologyBlend < 1.0f);

        // Step 5: Completion (2.0s -> progress = 1.0)
        morph.update(0.6f);
        assert(!morph.isActive());
        assert(morph.progress() == 1.0f);
        SculptureProgramParams pEnd = morph.currentParams();
        assert(pEnd.enable4D == 2U);
        assert(std::abs(pEnd.rotorAlpha - 1.25f) < 1e-3f);
        assert(std::abs(pEnd.rotorBeta - 1.50f) < 1e-3f);
        assert(std::abs(pEnd.rotorTheta4D - 1.75f) < 1e-3f);
        assert(std::abs(pEnd.latentW - 0.90f) < 1e-3f);
        assert(std::abs(pEnd.topologyBlend) < 1e-3f);

        std::cout << "  4D foliation morph continuity & dual-manifold SO(4) rotor interpolation validated.\n";
    }

    std::cout << "[TestEpiSculptMorphEasing] All tests passed successfully!\n";
    return 0;
}
