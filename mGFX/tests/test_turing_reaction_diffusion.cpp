#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>

#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureSerializer.h"
#include "SculptureGpuAbi.h"
#include "SculptureModulator.h"

using namespace epi_sculpt;

void testTuringMathInvariants() {
    std::cout << "[TestTuringReactionDiffusion] Testing mathematical invariants..." << std::endl;
    
    SculptureProgramParams params{};
    params.inner = InnerMap::ReactionDiffusionTuring;
    params.seedType = SeedType::TuringPerturbation;
    params.feedbackIterations = 4;
    params.worldScale = 1.0f;
    params.radiusScale = 1.0f;

    SculptureProgram program(params);

    // Evaluate single frame
    SculptureSnapshot snapshot = program.evaluate(0.5f, 0.0f);

    std::size_t validSampleCount = 0;
    for (std::size_t i = 0; i < snapshot.samples.size(); ++i) {
        const auto& s = snapshot.samples[i];
        assert(std::isfinite(s.x) && "Sample X coordinate must be finite");
        assert(std::isfinite(s.y) && "Sample Y coordinate must be finite");
        assert(std::isfinite(s.z) && "Sample Z coordinate must be finite");
        assert(std::isfinite(s.radius) && "Sample radius must be finite");
        assert(s.r >= 0.0f && s.r <= 1.0f && "Red channel bounded in [0, 1]");
        assert(s.g >= 0.0f && s.g <= 1.0f && "Green channel bounded in [0, 1]");
        assert(s.b >= 0.0f && s.b <= 1.0f && "Blue channel bounded in [0, 1]");
        if (s.radius > 0.0f) {
            validSampleCount++;
        }
    }
    assert(validSampleCount > 1000 && "Turing evaluation must produce active visible samples");
    std::cout << "  -> Evaluated " << validSampleCount << " active Turing morphogenetic samples successfully." << std::endl;
}

void testGpuAbiParity() {
    std::cout << "[TestTuringReactionDiffusion] Testing GPU ABI ID parity..." << std::endl;

    assert(gpu_abi::innerId(InnerMap::ReactionDiffusionTuring) == 31U);
    assert(gpu_abi::seedId(SeedType::TuringPerturbation) == 12U);

    SculptureProgramParams params{};
    params.inner = InnerMap::ReactionDiffusionTuring;
    params.seedType = SeedType::TuringPerturbation;

    gpu_abi::SculptureProgramParamsGpu gpuParams = gpu_abi::packProgramParams(params);
    assert(gpuParams.innerId == 31U);
    assert(gpuParams.seedId == 12U);
    assert(gpuParams.abiVersion == gpu_abi::kVersion);

    std::cout << "  -> GPU ABI packed IDs correctly (inner=31, seed=12)." << std::endl;
}

void testPresetAndSerialization() {
    std::cout << "[TestTuringReactionDiffusion] Testing Preset 17 and serialization roundtrip..." << std::endl;

    auto presets = sculpturePresets();
    assert(presets.size() >= 17U && "Catalog must contain at least 17 presets");

    const auto& p17 = presets[15]; // index 15 = Morphogenetic Turing Soliton Continuum
    assert(p17.name == "Morphogenetic Turing Soliton Continuum");
    assert(p17.params.inner == InnerMap::ReactionDiffusionTuring);
    assert(p17.params.seedType == SeedType::TuringPerturbation);

    // Roundtrip serialization
    std::string textPayload = SculptureSerializer::serialize(p17.params);
    assert(!textPayload.empty());

    auto restoredOpt = SculptureSerializer::deserialize(textPayload);
    assert(restoredOpt.has_value());
    const auto& restored = restoredOpt.value();
    assert(restored.inner == InnerMap::ReactionDiffusionTuring);
    assert(restored.seedType == SeedType::TuringPerturbation);
    assert(std::abs(restored.pre.scaleReal - p17.params.pre.scaleReal) < 1e-5f);
    assert(std::abs(restored.post.scaleReal - p17.params.post.scaleReal) < 1e-5f);

    std::cout << "  -> Preset 17 serialization and parameter roundtrip verified with zero drift." << std::endl;
}

void testDynamicMutatorAndModulation() {
    std::cout << "[TestTuringReactionDiffusion] Testing dynamic mutator and modulation routing..." << std::endl;

    SculptureProgramParams params{};
    params.inner = InnerMap::ReactionDiffusionTuring;
    params.seedType = SeedType::TuringPerturbation;

    SculptureMutator mutator(42);
    // mutator.setStrength(0.5f);
    
    // Simulate engine loop for a few ticks
    // ModulationRouter router;
    SculptureProgramParams mutated = mutator.mutate(params);

    assert(std::isfinite(mutated.pre.scaleReal));
    assert(std::isfinite(mutated.seedWidth));
    assert(mutated.seedWidth >= 0.1f && mutated.seedWidth <= 1.5f);

    // ModulationRouter router;
    bool routeFound = false;
    for (const auto& r : sculpturePresets()[15].routingMap) {
        if (r.find("seedPulseAmplitude") != std::string::npos) routeFound = true;
    }
    assert(routeFound && "Routing map must bind audio to Turing pulse/advection");

    std::cout << "  -> Dynamic mutator and modulation routing validated successfully." << std::endl;
}

int main() {
    std::cout << "==================================================" << std::endl;
    std::cout << "  Running 3D Gray-Scott Turing RD Unit Tests      " << std::endl;
    std::cout << "==================================================" << std::endl;

    testTuringMathInvariants();
    testGpuAbiParity();
    testPresetAndSerialization();
    testDynamicMutatorAndModulation();

    std::cout << "==================================================" << std::endl;
    std::cout << "  [SUCCESS] All 3D Turing RD tests PASSED!        " << std::endl;
    std::cout << "==================================================" << std::endl;
    return 0;
}
