#include "../3dEpiSculpTMorph/ExperimentParticleRenderBridge.h"
#include "../3dEpiSculpTMorph/ExperimentParticleAbi.h"
#include "../3dEpiSculpTMorph/ExperimentResourceManifest.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;
using namespace epi_sculpt::experiment_particle_gpu_abi;

int main() {
    std::cout << "[test_experiment_sprinkler_observer] Starting headless verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Accepts & Manifest Invariants
    // -------------------------------------------------------------------------
    {
        ExperimentParticleRenderBridge bridge;
        ExperimentResourceManifest manifest{};
        manifest.version = kVersion;
        manifest.generation = 10U;
        manifest.resetEpoch = 1U;
        manifest.sourceStateIdentity = 100U;
        manifest.simulationTime = 0.5f;
        manifest.resourceCount = 1U;

        std::vector<ParticleGpu> particles(4);
        // Initially empty / invalid descriptor
        bridge.rebuild(manifest, particles, nullptr);
        assert(bridge.metrics().generation == 0U);
        assert(bridge.metrics().acceptedParticleCount == 0U);

        // Correct descriptor
        manifest.resources[0].descriptor.id.value = 1U;
        manifest.resources[0].descriptor.role = ExperimentResourceRole::ParticlePopulation;
        manifest.resources[0].descriptor.kind = ExperimentResourceKind::Particles;
        manifest.resources[0].descriptor.shape = ExperimentResourceShape::ElementBuffer;
        manifest.resources[0].descriptor.transport = ExperimentResourceTransport::HostStaged;
        manifest.resources[0].descriptor.schemaVersion = kVersion;
        manifest.resources[0].descriptor.elementStrideBytes = kParticleBytes;
        manifest.resources[0].descriptor.elementCount = static_cast<std::uint32_t>(particles.size());
        manifest.resources[0].descriptor.elementCapacity = static_cast<std::uint32_t>(particles.size() + 16U);
        manifest.resources[0].descriptor.generation = 10U;
        manifest.resources[0].descriptor.resetEpoch = 1U;
        manifest.resources[0].descriptor.sourceStateIdentity = 100U;
        manifest.resources[0].hostStagedPayload = particles.data();

        // Populate valid particles
        for (auto& p : particles) {
            p.positionRadius = {0.0f, 1.0f, 0.0f, 0.002f}; // macro droplet
            p.velocityAge = {0.0f, 0.0f, 0.0f, 0.1f};
            p.lifetimeDragDensity = {2.0f, 0.47f, 1.2f, 0.0f};
            p.identity = {1U, 1U, ParticleClassActive | ParticleClassMacroDroplet, 0U};
        }

        assert(manifest.isConsumable());
        bridge.rebuild(manifest, particles, nullptr);
        assert(bridge.metrics().generation == 10U);
        assert(bridge.metrics().sourceParticleCount == 4U);
        assert(bridge.metrics().acceptedParticleCount == 4U);
        assert(bridge.metrics().macroInstanceCount == 4U);
        assert(bridge.metrics().mistInstanceCount == 0U);
        assert(bridge.metrics().droppedParticleCount == 0U);
        assert(bridge.macroInstances().size() == 4U);

        // Generation memoization check: rebuilding same generation must no-op
        bridge.rebuild(manifest, particles, nullptr);
        assert(bridge.metrics().generation == 10U);

        std::cout << "  [PASS] Accepts & manifest invariants verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Particle Sanitization (Spatial Bounding, Inactive, NaN, Extreme Outliers)
    // -------------------------------------------------------------------------
    {
        ExperimentParticleRenderStyle style{};
        style.visualRadiusMultiplier = 1.0f;
        style.minimumVisualRadiusMeters = 0.0004f;
        style.maximumVisualRadiusMeters = 0.005f;
        style.fineMistRadiusThresholdMeters = 0.0008f;
        style.macroOpacity = 0.5f;
        style.mistOpacity = 0.2f;

        ExperimentParticleRenderBridge bridge(style);

        std::vector<ParticleGpu> particles;

        auto makeValid = [](float x, float y, float z, float r) {
            ParticleGpu p{};
            p.positionRadius = {x, y, z, r};
            p.velocityAge = {0.0f, -1.0f, 0.0f, 0.5f};
            p.lifetimeDragDensity = {3.0f, 0.45f, 1.2f, 0.0f};
            p.identity = {1U, 1U, ParticleClassActive, 0U};
            return p;
        };

        // 0: Valid Macro Droplet (radius 0.002m)
        particles.push_back(makeValid(2.0f, 1.5f, -3.0f, 0.002f));

        // 1: Valid Fine Mist Droplet (radius 0.0005m <= 0.0008m threshold)
        particles.push_back(makeValid(-1.0f, 0.8f, 1.2f, 0.0005f));

        // 2: Inactive particle -> must be dropped
        {
            auto p = makeValid(0.0f, 1.0f, 0.0f, 0.002f);
            p.identity[2] = 0U; // not active
            particles.push_back(p);
        }

        // 3: NaN x-position -> must be dropped
        particles.push_back(makeValid(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.0f, 0.002f));

        // 4: Inf y-position -> must be dropped
        particles.push_back(makeValid(0.0f, std::numeric_limits<float>::infinity(), 0.0f, 0.002f));

        // 5: Out of bounds position (> 64m) -> must be dropped
        particles.push_back(makeValid(120.0f, 1.0f, 0.0f, 0.002f));

        // 6: Negative radius -> must be dropped
        particles.push_back(makeValid(1.0f, 1.0f, 1.0f, -0.001f));

        // 7: Zero radius -> must be dropped
        particles.push_back(makeValid(1.0f, 1.0f, 1.0f, 0.0f));

        // 8: Out of bounds negative z position (< -64m) -> must be dropped
        particles.push_back(makeValid(0.0f, 1.0f, -90.0f, 0.002f));

        // 9: Valid Macro Droplet at origin
        particles.push_back(makeValid(0.0f, 0.0f, 0.0f, 0.003f));

        ExperimentResourceManifest manifest{};
        manifest.version = kVersion;
        manifest.generation = 20U;
        manifest.resetEpoch = 1U;
        manifest.sourceStateIdentity = 200U;
        manifest.simulationTime = 1.0f;
        manifest.resourceCount = 1U;
        manifest.resources[0].descriptor.id.value = 1U;
        manifest.resources[0].descriptor.role = ExperimentResourceRole::ParticlePopulation;
        manifest.resources[0].descriptor.kind = ExperimentResourceKind::Particles;
        manifest.resources[0].descriptor.shape = ExperimentResourceShape::ElementBuffer;
        manifest.resources[0].descriptor.transport = ExperimentResourceTransport::HostStaged;
        manifest.resources[0].descriptor.schemaVersion = kVersion;
        manifest.resources[0].descriptor.elementStrideBytes = kParticleBytes;
        manifest.resources[0].descriptor.elementCount = static_cast<std::uint32_t>(particles.size());
        manifest.resources[0].descriptor.elementCapacity = static_cast<std::uint32_t>(particles.size() + 16U);
        manifest.resources[0].descriptor.generation = 20U;
        manifest.resources[0].descriptor.resetEpoch = 1U;
        manifest.resources[0].descriptor.sourceStateIdentity = 200U;
        manifest.resources[0].hostStagedPayload = particles.data();

        assert(manifest.isConsumable());
        bridge.rebuild(manifest, particles, nullptr);

        assert(bridge.metrics().sourceParticleCount == 10U);
        assert(bridge.metrics().acceptedParticleCount == 3U);
        assert(bridge.metrics().macroInstanceCount == 2U);
        assert(bridge.metrics().mistInstanceCount == 1U);
        assert(bridge.metrics().droppedParticleCount == 7U);

        // Verify macro instances
        assert(bridge.macroInstances().size() == 2U);
        for (const auto& inst : bridge.macroInstances()) {
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    assert(std::isfinite(inst.model[r][c]));
                }
            }
            assert(inst.baseColorTint.w == 0.5f);
        }

        // Verify mist instances
        assert(bridge.mistInstances().size() == 1U);
        for (const auto& inst : bridge.mistInstances()) {
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    assert(std::isfinite(inst.model[r][c]));
                }
            }
            assert(inst.baseColorTint.w == 0.2f);
        }

        std::cout << "  [PASS] Particle sanitization & filtering invariants verified.\n";
    }

    std::cout << "[test_experiment_sprinkler_observer] ALL INVARIANTS PASSED.\n";
    return 0;
}
