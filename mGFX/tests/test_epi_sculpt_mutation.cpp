#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureMorphChoreographer.h"
#include "../3dEpiSculpTMorph/SculptureModulator.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptMutation] Starting Harmonic Parameter Mutation & Guided Preset Tour checks...\n";

    // Test 1: SculptureMutator Mathematical Invariants & Non-Divergence
    {
        SculptureMutator mutator(42);
        mutator.setStrength(0.25f);
        assert(std::abs(mutator.strength() - 0.25f) < 1e-4f);

        SculptureProgramParams current = sculpturePresets()[0].params;

        for (std::size_t step = 0; step < 500; ++step) {
            current = mutator.mutate(current);

            // Invariant 1: Finite coordinates
            assert(std::isfinite(current.pre.scaleReal) && current.pre.scaleReal >= 0.25f && current.pre.scaleReal <= 2.5f);
            assert(std::isfinite(current.pre.scaleImag) && current.pre.scaleImag >= -1.5f && current.pre.scaleImag <= 1.5f);
            assert(std::isfinite(current.post.scaleReal) && current.post.scaleReal >= 0.25f && current.post.scaleReal <= 2.5f);
            assert(std::isfinite(current.post.scaleImag) && current.post.scaleImag >= -1.5f && current.post.scaleImag <= 1.5f);

            // Invariant 2: Topology blend in [0.0, 1.0]
            assert(current.topologyBlend >= 0.0f && current.topologyBlend <= 1.0f);

            // Invariant 3: Seed parameters
            assert(current.seedWidth >= 0.1f && current.seedWidth <= 1.5f);
            assert(current.seedAlpha >= 0.05f && current.seedAlpha <= 0.95f);
            assert(current.seedPulseFrequency >= 0.02f && current.seedPulseFrequency <= 0.6f);

            // Invariant 4: Scale sanity
            assert(current.worldScale >= 0.25f && current.worldScale <= 2.0f);
            assert(current.radiusScale >= 0.25f && current.radiusScale <= 2.0f);
            assert(current.feedbackIterations >= 1 && current.feedbackIterations <= 8);
        }

        std::cout << "  SculptureMutator 500-step random walk preserved all bounds and invariants.\n";

        // Evaluate snapshot with heavily mutated parameters to verify numerical stability
        SculptureProgram prog(current);
        SculptureSnapshot snap = prog.evaluate(2.5f, 0.5f);
        std::size_t activeCount = 0;
        for (std::size_t i = 0; i < snap.samples.size(); ++i) {
            const auto& s = snap.samples[i];
            assert(std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z));
            assert(std::isfinite(s.radius) && s.radius >= 0.0f);
            if (s.radius > 0.1f) activeCount++;
        }
        std::cout << "  Mutated snapshot active samples: " << activeCount << " / " << snap.samples.size() << "\n";
        assert(activeCount > 100 && "Mutated program must generate valid, active geometry");
    }

    // Test 2: SculptureGuidedTour Autonomous Transitions
    {
        SculptureGuidedTour tour(2.0f, 1.0f); // 2 sec dwell, 1 sec morph
        assert(!tour.active());

        tour.start();
        assert(tour.active());

        SculptureMorphChoreographer morph(sculpturePresets()[0].params);
        

        // Step 1: Advance by 1.0 sec (dwell remaining should be 1.0s, no morph yet)
        tour.update(1.0f, morph);
        assert(!morph.isActive() && "Morph should not be active during dwell period");
        assert(std::abs(tour.dwellRemaining() - 1.0f) < 1e-3f);

        // Step 2: Advance by 1.1 sec (dwell expires, transitions to preset 1)
        tour.update(1.1f, morph);
        assert(tour.currentTourIndex() == 1 && "Tour must advance to next preset index");
        assert(morph.isActive() && "Morph must become active upon preset change");
        

        // Step 3: Advance morph to completion (1.0 sec)
        morph.update(0.5f);
        assert(morph.isActive());
        morph.update(0.6f);
        assert(!morph.isActive() && "Morph should finish after duration");

        // Step 4: Advance another dwell period (2.1 sec) to verify wrap/continuation
        tour.update(2.1f, morph);
        assert(tour.currentTourIndex() == 2 && "Tour must advance to preset 2");

        tour.stop();
        assert(!tour.active());
        std::cout << "  SculptureGuidedTour state machine and morph sequencing validated.\n";
    }

    std::cout << "[TestEpiSculptMutation] All tests passed successfully!\n";
    return 0;
}
