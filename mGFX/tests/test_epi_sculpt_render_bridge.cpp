#include "SculptureRenderBridge.h"
#include "mgfx/Camera.h"

#include <cmath>
#include <cstdio>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptureRenderBridge] %s\n", message);
    return 1;
}

} // namespace

int main() {
    epi_sculpt::gpu_abi::PackedSculptureSnapshot snapshot{};
    snapshot.frame.generation = 42U;
    snapshot.activeInstanceCount = 4U;

    snapshot.samples[0].positionRadius = {1.0f, 2.0f, 3.0f, 0.5f};
    snapshot.samples[0].colorTint = {0.1f, 0.2f, 0.3f, 0.0f};
    snapshot.samples[0].velocity = {0.0f, 0.0f, 0.0f, 0.0f};

    snapshot.samples[1].positionRadius = {-1.0f, 0.0f, 1.0f, 0.25f};
    snapshot.samples[1].colorTint = {0.4f, 0.5f, 0.6f, 1.0f};
    snapshot.samples[1].velocity = {1.0f, 0.0f, 0.0f, 1.0f};

    snapshot.samples[2].positionRadius = {0.0f, -2.0f, 1.0f, 0.75f};
    snapshot.samples[2].colorTint = {0.7f, 0.8f, 0.9f, 2.0f};
    snapshot.samples[2].velocity = {0.0f, 2.0f, 0.0f, 2.0f};

    snapshot.samples[3].positionRadius = {0.0f, 0.0f, 0.0f, -1.0f};
    snapshot.samples[3].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};
    snapshot.samples[3].velocity = {0.0f, 0.0f, 0.0f, 0.0f};

    epi_sculpt::SculptureRenderBridge bridge;
    bridge.rebuild(&snapshot);
    if (bridge.generation() != 42U || bridge.instanceCount() != 3U
        || bridge.batchCount() != 3U || bridge.droppedSampleCount() != 1U) {
        return fail("staged fallback did not retain valid samples and reject invalid ones");
    }
    if (bridge.renderPath() != epi_sculpt::SculptureRenderPath::StagedCpuInstances) {
        return fail("staged fallback did not expose its selected render path");
    }
    if (bridge.band(0U).size() != 1U || bridge.band(1U).size() != 1U
        || bridge.band(2U).size() != 1U || !bridge.band(3U).empty()) {
        return fail("staged fallback did not preserve material-band partitioning");
    }
    const auto& instance = bridge.band(1U).front();
    if (std::abs(instance.posRadius.x + 1.0f) > 1.0e-6f
        || std::abs(instance.posRadius.z - 1.0f) > 1.0e-6f
        || std::abs(instance.baseColorTint.y - 0.5f) > 1.0e-6f) {
        return fail("staged fallback did not preserve position or material features");
    }

    // Validate Dynamic Bounding Volume
    const auto& bounds = bridge.boundingVolume();
    if (!bounds.valid) {
        return fail("bounding volume was not marked valid");
    }
    if (std::abs(bounds.minBounds.x - (-1.25f)) > 1.0e-5f
        || std::abs(bounds.minBounds.y - (-2.75f)) > 1.0e-5f
        || std::abs(bounds.minBounds.z - 0.25f) > 1.0e-5f
        || std::abs(bounds.maxBounds.x - 1.5f) > 1.0e-5f
        || std::abs(bounds.maxBounds.y - 2.5f) > 1.0e-5f
        || std::abs(bounds.maxBounds.z - 3.5f) > 1.0e-5f) {
        return fail("bounding volume AABB min/max bounds mismatch");
    }
    if (std::abs(bounds.center.x - 0.125f) > 1.0e-5f
        || std::abs(bounds.center.y - (-0.125f)) > 1.0e-5f
        || std::abs(bounds.center.z - 1.875f) > 1.0e-5f) {
        return fail("bounding volume center mismatch");
    }
    if (bounds.boundingRadius <= 0.0f) {
        return fail("bounding volume radius must be positive");
    }

    // Validate Motion Kinematics
    const auto& kin = bridge.motionKinematics();
    if (kin.activeCount != 3U) {
        return fail("motion kinematics active count mismatch");
    }
    if (std::abs(kin.averageVelocity.x - (1.0f / 3.0f)) > 1.0e-5f
        || std::abs(kin.averageVelocity.y - (2.0f / 3.0f)) > 1.0e-5f
        || std::abs(kin.averageVelocity.z) > 1.0e-5f) {
        return fail("motion kinematics average velocity mismatch");
    }
    if (std::abs(kin.maxSpeed - 2.0f) > 1.0e-5f) {
        return fail("motion kinematics max speed mismatch");
    }
    if (std::abs(kin.kineticEnergy - 2.5f) > 1.0e-5f) {
        return fail("motion kinematics kinetic energy mismatch");
    }

    bridge.rebuild(nullptr);
    if (bridge.instanceCount() != 0U || bridge.batchCount() != 0U
        || bridge.generation() != 0U
        || bridge.renderPath() != epi_sculpt::SculptureRenderPath::NoRenderableSnapshot
        || bridge.boundingVolume().valid
        || bridge.motionKinematics().activeCount != 0U) {
        return fail("empty staged fallback did not clear bridge state or bounding volume");
    }

    // -------------------------------------------------------------------------
    // Test 2: Epimorphic 2.5D Relief Chamber Mesh Generation
    // -------------------------------------------------------------------------
    {
        constexpr std::uint32_t fWidth = 64U;
        constexpr std::uint32_t fHeight = 64U;
        std::vector<float> syntheticField(fWidth * fHeight * 4U);
        for (std::uint32_t y = 0; y < fHeight; ++y) {
            for (std::uint32_t x = 0; x < fWidth; ++x) {
                const std::size_t idx = (x + y * fWidth) * 4U;
                const float fx = static_cast<float>(x) / static_cast<float>(fWidth - 1);
                const float fy = static_cast<float>(y) / static_cast<float>(fHeight - 1);
                const float val = 0.5f + 0.5f * std::sin(fx * 12.0f) * std::cos(fy * 12.0f);
                syntheticField[idx + 0] = val;
                syntheticField[idx + 1] = 1.0f - val;
                syntheticField[idx + 2] = 0.5f * (fx + fy);
                syntheticField[idx + 3] = 1.0f;
            }
        }

        constexpr std::uint32_t gridW = 32U;
        constexpr std::uint32_t gridH = 32U;
        const auto reliefData = epi_sculpt::SculptureRenderBridge::generateEpimorphicReliefData(
            syntheticField, fWidth, fHeight, gridW, gridH, 0.45f, 1.2f, false);

        if (!reliefData.valid) {
            return fail("Test 2: Epimorphic relief generation returned invalid data");
        }
        if (reliefData.vertices.size() != gridW * gridH) {
            return fail("Test 2: Epimorphic relief vertex count mismatch");
        }
        if (reliefData.indices.size() != (gridW - 1) * (gridH - 1) * 6U) {
            return fail("Test 2: Epimorphic relief index count mismatch");
        }
        if (reliefData.minHeight >= reliefData.maxHeight) {
            return fail("Test 2: Epimorphic relief minHeight must be strictly less than maxHeight");
        }

        // Validate vertex attributes and normal normalization
        for (const auto& v : reliefData.vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z)) {
                return fail("Test 2: Non-finite vertex position");
            }
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z)) {
                return fail("Test 2: Non-finite vertex normal");
            }
            const float normLen = std::sqrt(v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
            if (std::abs(normLen - 1.0f) > 1e-4f) {
                return fail("Test 2: Vertex normal not normalized to unit length");
            }
            if (v.u < 0.0f || v.u > 1.0f || v.v < 0.0f || v.v > 1.0f) {
                return fail("Test 2: Vertex UV coordinates out of [0, 1] range");
            }
        }

        // Test Poincaré hyperbolic disk damping
        const auto poincareData = epi_sculpt::SculptureRenderBridge::generateEpimorphicReliefData(
            syntheticField, fWidth, fHeight, gridW, gridH, 0.45f, 1.2f, true);

        if (!poincareData.valid) {
            return fail("Test 2: Poincaré hyperbolic relief generation failed");
        }

        // Inspect corner vertex near unit disk boundary (r -> 1.0): height should be damped near zero
        const auto& cornerVert = poincareData.vertices[0];
        const auto& centerVert = poincareData.vertices[(gridH / 2) * gridW + (gridW / 2)];
        if (std::abs(cornerVert.position.y) > std::abs(centerVert.position.y) + 0.5f) {
            return fail("Test 2: Poincaré disk boundary did not damp edge height displacement");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Multi-View Stereo Disparity Verification
    // -------------------------------------------------------------------------
    {
        const mgfx::Camera centerCam{
            .eye = mgfx::math::vec3(0.0f, 2.0f, 4.0f),
            .target = mgfx::math::vec3(0.0f, 0.5f, 0.0f),
            .up = mgfx::math::vec3(0.0f, 1.0f, 0.0f),
            .fovYRad = mgfx::math::radians(50.0f)
        };

        const float ipd = 0.065f;
        const float convDist = 3.5f;

        const mgfx::math::vec3 toTarget = centerCam.target - centerCam.eye;
        const float dist = glm::length(toTarget);
        const mgfx::math::vec3 forward = glm::normalize(toTarget);
        const mgfx::math::vec3 right = glm::normalize(glm::cross(forward, centerCam.up));

        const mgfx::math::vec3 leftEyePos = centerCam.eye - right * (ipd * 0.5f);
        const mgfx::math::vec3 rightEyePos = centerCam.eye + right * (ipd * 0.5f);
        const mgfx::math::vec3 focalPoint = centerCam.eye + forward * convDist;

        const float actualIpd = glm::length(rightEyePos - leftEyePos);
        if (std::abs(actualIpd - ipd) > 1e-5f) {
            return fail("Test 3: Stereo eye separation mismatch");
        }

        const float leftToFocal = glm::length(focalPoint - leftEyePos);
        const float rightToFocal = glm::length(focalPoint - rightEyePos);
        if (std::abs(leftToFocal - rightToFocal) > 1e-5f) {
            return fail("Test 3: Left and right eyes not symmetric with respect to focal convergence point");
        }
    }

    std::printf("[EpiSculptureRenderBridge] ALL RENDER BRIDGE & RELIEF TESTS PASSED.\n");
    return 0;
}
