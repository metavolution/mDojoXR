#include "SculptureSpatialMemoryField.h"
#include "SculptureAutoDirector.h"
#include "SculpturePipelineCoordinator.h"
#include "SculpturePipeline.h"
#include "SculpturePresetLibrary.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestSculptureAutoDirector] Starting autonomous director verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Initialization & Baseline State
    // -------------------------------------------------------------------------
    {
        AutoDirectorConfig config{};
        config.baseCameraRadius = 5.0f;
        SculptureAutoDirector director(config);

        assert(director.telemetry().cameraDistance == 5.0f);
        assert(director.telemetry().totalInterventions == 0U);
        assert(!director.telemetry().isStagnant);

        const auto camPos = director.cameraPosition();
        assert(std::abs(camPos.z - 5.0f) < 1e-4f);
        std::cout << "  [PASS] Test 1: Initialization & default camera state verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Spatial Entropy Computation
    // -------------------------------------------------------------------------
    {
        SculptureSnapshot snapshot{};
        // Generate uniform spherical point cloud
        for (std::size_t i = 0; i < 256; ++i) {
            float th = static_cast<float>(i) * 0.1f;
            snapshot.samples[i].x = std::sin(th);
            snapshot.samples[i].y = std::cos(th);
            snapshot.samples[i].z = std::sin(th * 0.5f);
            snapshot.samples[i].radius = 0.05f;
            snapshot.samples[i].vx = 0.1f * std::cos(th);
            snapshot.samples[i].vy = 0.1f * std::sin(th);
            snapshot.samples[i].vz = 0.05f;
        }

        SculpturePresetLibrary library;
        SculpturePipelineCoordinatorConfig coordConfig{};
        SculpturePipelineCoordinator coordinator(coordConfig, &library);

        SculptureAutoDirector director{};
        director.update(0.05f, coordinator, &snapshot, nullptr);

        assert(std::isfinite(director.telemetry().currentEntropy));
        assert(director.telemetry().currentKineticEnergy > 0.0f);

        std::cout << "  [PASS] Test 2: Spatial entropy (" << director.telemetry().currentEntropy
                  << ") & kinetic energy (" << director.telemetry().currentKineticEnergy << ") verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Stagnation Detection & Autonomous Intervention Triggering
    // -------------------------------------------------------------------------
    {
        AutoDirectorConfig config{};
        config.stagnationThresholdSeconds = 1.0f;
        config.enableStagnationIntervention = true;
        config.mutationScale = 0.25f;

        SculptureAutoDirector director(config);
        SculpturePresetLibrary library;
        SculpturePipelineCoordinatorConfig coordConfig{};
        SculpturePipelineCoordinator coordinator(coordConfig, &library);

        // Constant static snapshot (zero velocity) -> triggers stagnation
        SculptureSnapshot staticSnapshot{};
        staticSnapshot.samples[0].x = 0.0f;
        staticSnapshot.samples[0].y = 0.0f;
        staticSnapshot.samples[0].z = 0.0f;
        staticSnapshot.samples[0].radius = 0.1f;

        // Step through 1.5 seconds (30 frames at 0.05s)
        for (int step = 0; step < 30; ++step) {
            director.update(0.05f, coordinator, &staticSnapshot, nullptr);
        }

        assert(director.telemetry().totalInterventions > 0U && "Stagnation must trigger autonomous intervention");
        std::cout << "  [PASS] Test 3: Stagnation detection & intervention count ("
                  << director.telemetry().totalInterventions << ") verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Geodesic Orbital Camera Smoothing & Audio Reactivity
    // -------------------------------------------------------------------------
    {
        AutoDirectorConfig config{};
        config.enableAutonomousNavigation = true;
        config.cameraOrbitSpeed = 0.5f;
        SculptureAutoDirector director(config);

        SculpturePresetLibrary library;
        SculpturePipelineCoordinatorConfig coordConfig{};
        SculpturePipelineCoordinator coordinator(coordConfig, &library);

        AudioSignalContext audio{};
        audio.bass = 0.85f;
        audio.spectralFlux = 0.65f;

        // Step camera through orbital spline
        for (int step = 0; step < 20; ++step) {
            director.update(0.05f, coordinator, nullptr, &audio);
            const auto pos = director.cameraPosition();
            assert(std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z));
        }

        const auto finalPos = director.cameraPosition();
        float dist = std::sqrt(finalPos.x * finalPos.x + finalPos.y * finalPos.y + finalPos.z * finalPos.z);
        assert(dist > 2.0f && dist < 10.0f && "Smoothed camera distance must remain bounded");

        std::cout << "  [PASS] Test 4: Geodesic orbital camera trajectory & smoothing verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 5: Closed-Loop Coordinator Integration & Holographic Ingestion
    // -------------------------------------------------------------------------
    {
        SculpturePresetLibrary library;
        SculpturePipelineCoordinatorConfig coordConfig{};
        coordConfig.enableAutoDirector = true;
        coordConfig.autoDirectorConfig.baseCameraRadius = 4.5f;

        SculpturePipelineCoordinator coordinator(coordConfig, &library);
        assert(coordinator.autoDirector() != nullptr && "AutoDirector must be instantiated by coordinator");

        SculpturePipeline pipeline{};

        // Inject 2D auxiliary test pattern
        std::vector<float> texRgba(64 * 64 * 4, 1.0f);
        coordinator.setAuxiliary2DTexture(texRgba, 64, 64);

        // Execute coordinated tick
        const auto maybeFrame = coordinator.executeCoordinatedTick(pipeline, 0.05f);
        assert(maybeFrame.has_value() && "Coordinator must emit coordinated frame");

        // Verify spatial memory field ingested slice density
        assert(pipeline.spatialMemoryField().meanDensity() > 0.0f && "Spatial memory field must accumulate slice density");
        assert(coordinator.autoDirector()->telemetry().cameraDistance > 0.0f);

        std::cout << "  [PASS] Test 5: Closed-loop coordinator execution & holographic slice ingestion verified.\n";
    }

    std::cout << "[TestSculptureAutoDirector] ALL 5 AUTONOMOUS DIRECTOR TESTS PASSED (100%).\n";
    return 0;
}
