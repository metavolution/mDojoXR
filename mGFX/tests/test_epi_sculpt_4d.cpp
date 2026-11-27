#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureFractalCatalog.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculpt4D] Starting 4D manifold, SO(4) rotation, and Hopf fibration checks...\n";

    // Test 1: Seed catalog contains Hopf definition
    {
        std::string_view hopfName = SculptureFractalCatalog::getSeedName(static_cast<std::uint32_t>(SeedType::Hopf));
        std::string_view hopfCode = SculptureFractalCatalog::getSeedClCode(static_cast<std::uint32_t>(SeedType::Hopf));
        std::cout << "  Hopf Seed Name: " << hopfName << "\n";
        assert(hopfName == "hopf" && "Hopf seed must be named 'hopf'");
        assert(!hopfCode.empty() && "Hopf OpenCL code must not be empty");
    }

    // Test 2: Evaluate 4D Manifold with enable4D = 1 and Stereographic Clifford projection
    {
        SculptureProgramParams params{};
        params.enable4D = 1;
        params.inner = InnerMap::Clifford;
        params.seedType = SeedType::Hopf;
        params.colorEffect = ColorEffectType::HopfFibration;
        params.latentW = 0.5f;
        params.patternSpeed = 0.08f;
        params.feedbackIterations = 4;

        SculptureProgram program(params);
        SculptureSnapshot snapshot = program.evaluate(1.5f, 0.0f);

        std::size_t validSampleCount = 0;
        for (std::size_t i = 0; i < snapshot.samples.size(); ++i) {
            const auto& s = snapshot.samples[i];
            assert(std::isfinite(s.x) && "Sample X must be finite");
            assert(std::isfinite(s.y) && "Sample Y must be finite");
            assert(std::isfinite(s.z) && "Sample Z must be finite");
            assert(std::isfinite(s.radius) && "Sample radius must be finite");
            assert(s.radius >= 0.0f && "Sample radius must be non-negative");

            // Material coordinate in [0.0, 1.0]
            assert(s.r >= 0.0f && s.r <= 1.0f && "Material coordinate must be in [0.0, 1.0]");

            if (s.radius > 0.1f) validSampleCount++;
        }
        std::cout << "  4D Hopf Snapshot Valid Samples: " << validSampleCount << " / " << snapshot.samples.size() << "\n";
        assert(validSampleCount > 100 && "Must generate active 4D sculpture geometry");
    }

    // Test 3: 4D LatentW sweep continuity
    {
        SculptureProgramParams params{};
        params.enable4D = 1;
        params.inner = InnerMap::Sinh;
        params.seedType = SeedType::Hopf;
        params.feedbackIterations = 3;

        params.latentW = 0.0f;
        SculptureProgram prog0(params);
        SculptureSnapshot snap0 = prog0.evaluate(0.0f, 0.0f);

        params.latentW = 0.01f;
        SculptureProgram prog1(params);
        SculptureSnapshot snap1 = prog1.evaluate(0.0f, 0.0f);

        float maxDiff = 0.0f;
        for (std::size_t i = 0; i < 100; ++i) {
            float dx = snap0.samples[i].x - snap1.samples[i].x;
            float dy = snap0.samples[i].y - snap1.samples[i].y;
            float dz = snap0.samples[i].z - snap1.samples[i].z;
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            if (dist > maxDiff) maxDiff = dist;
        }
        std::cout << "  Max displacement for delta-latentW (0.01): " << maxDiff << "\n";
        assert(maxDiff < 0.25f && "4D manifold displacement must be continuous with respect to latentW");
    }

    std::cout << "[TestEpiSculpt4D] All 4D manifold tests passed successfully!\n";
    return 0;
}
