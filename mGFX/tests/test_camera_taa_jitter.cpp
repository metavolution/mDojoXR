#include "SculpturePresentationDirector.h"
#include "SculptureRenderBridge.h"
#include "SculptureGpuAbi.h"
#include "mgfx/vk/Instance.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <numeric>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[CameraTaaJitter] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using epi_sculpt::SculpturePresentationDirector;
    using Halton = SculpturePresentationDirector::HaltonJitter;

    // -------------------------------------------------------------------------
    // Test 1: Halton (2,3) 8-Phase Sequence Sub-Pixel Range & Boundedness
    // -------------------------------------------------------------------------
    {
        mgfx::math::vec2 sumOffset(0.0f);
        for (std::uint32_t phase = 0; phase < Halton::kPhaseCount; ++phase) {
            auto offset = Halton::getOffset(phase);
            if (offset.x < -0.5f || offset.x > 0.5f || offset.y < -0.5f || offset.y > 0.5f) {
                return fail("Halton jitter offset exceeds [-0.5, +0.5] pixel bounds");
            }
            sumOffset += offset;
        }

        // Bounded low discrepancy: mean offset should stay close to origin
        if (std::abs(sumOffset.x / static_cast<float>(Halton::kPhaseCount)) > 0.15f ||
            std::abs(sumOffset.y / static_cast<float>(Halton::kPhaseCount)) > 0.15f) {
            return fail("Halton 8-phase sequence has severe DC offset drift");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: NDC Sub-Pixel Scaling across Viewport Resolutions
    // -------------------------------------------------------------------------
    {
        const float w = 3840.0f; // 4K resolution
        const float h = 2160.0f;

        auto ndc0 = Halton::computeJitterNdc(0, w, h);
        auto pixel0 = Halton::getOffset(0);

        float expectedNdcX = (2.0f * pixel0.x) / w;
        float expectedNdcY = (2.0f * pixel0.y) / h;

        if (std::abs(ndc0.x - expectedNdcX) > 1e-7f || std::abs(ndc0.y - expectedNdcY) > 1e-7f) {
            return fail("computeJitterNdc mismatch against mathematical expectation");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: InstanceData Velocity Attribute Streaming Layout
    // -------------------------------------------------------------------------
    {
        static_assert(sizeof(mgfx::vk::InstanceData) == 112, "InstanceData must maintain 112-byte stride");
        static_assert(offsetof(mgfx::vk::InstanceData, velocity) == 96, "Velocity attribute offset mismatch");

        epi_sculpt::gpu_abi::PackedSculptureSnapshot snapshot{};
        snapshot.frame.generation = 1;
        snapshot.activeInstanceCount = 1;
        snapshot.samples[0].positionRadius = {0.0f, 1.0f, 0.0f, 0.5f};
        snapshot.samples[0].colorTint = {1.0f, 0.5f, 0.2f, 0.0f};
        snapshot.samples[0].velocity = {1.25f, -2.5f, 3.75f, 4.0f};

        epi_sculpt::SculptureRenderBridge bridge;
        bridge.rebuild(&snapshot);

        if (bridge.instanceCount() != 1) {
            return fail("Instance batch rebuilding failed to produce 1 instance");
        }

        auto band0 = bridge.band(0);
        if (band0.empty()) {
            return fail("Material band 0 is empty");
        }

        const auto& inst = band0[0];
        if (inst.velocity.x != 1.25f || inst.velocity.y != -2.5f ||
            inst.velocity.z != 3.75f || inst.velocity.w != 4.0f) {
            return fail("InstanceData velocity stream corrupted during batch assembly");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Camera Sub-Pixel Jitter Separation & Angular Perturbation
    // -------------------------------------------------------------------------
    {
        mgfx::Camera cam{
            .eye = mgfx::math::vec3(0.0f, 2.0f, 4.0f),
            .target = mgfx::math::vec3(0.0f, 1.0f, 0.0f),
            .up = mgfx::math::vec3(0.0f, 1.0f, 0.0f),
            .fovYRad = glm::radians(50.0f)
        };

        const float w = 1920.0f;
        const float h = 1080.0f;
        auto ndcJitter0 = Halton::computeJitterNdc(0, w, h);
        auto ndcJitter1 = Halton::computeJitterNdc(1, w, h);

        if (ndcJitter0.x == ndcJitter1.x && ndcJitter0.y == ndcJitter1.y) {
            return fail("Consecutive Halton phases produced identical NDC offsets");
        }

        // Verify sub-pixel jitter perturbation magnitude <= 0.5 pixel in screen space
        float pixelDeltaX0 = std::abs(ndcJitter0.x * w * 0.5f);
        float pixelDeltaY0 = std::abs(ndcJitter0.y * h * 0.5f);
        if (pixelDeltaX0 > 0.5001f || pixelDeltaY0 > 0.5001f) {
            return fail("Sub-pixel jitter exceeds 0.5 pixel boundary");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Screen-Space Velocity Buffer Reprojection Accuracy
    // -------------------------------------------------------------------------
    {
        const float w = 1920.0f;
        const float h = 1080.0f;
        const float fovY = glm::radians(60.0f);
        const float aspect = w / h;

        mgfx::math::mat4 proj = glm::perspective(fovY, aspect, 0.1f, 100.0f);

        mgfx::math::vec3 eyeCurr(0.0f, 2.0f, 5.0f);
        mgfx::math::vec3 targetCurr(0.0f, 1.0f, 0.0f);
        mgfx::math::vec3 up(0.0f, 1.0f, 0.0f);
        mgfx::math::mat4 viewCurr = glm::lookAt(eyeCurr, targetCurr, up);
        mgfx::math::mat4 viewProjCurr = proj * viewCurr;

        // 5a. Static object under static camera -> zero motion vector
        mgfx::math::vec3 worldPos(0.0f, 1.0f, 0.0f);
        mgfx::math::vec3 zeroVel(0.0f);
        auto velZero = SculpturePresentationDirector::computeScreenSpaceVelocity(
            worldPos, zeroVel, viewProjCurr, viewProjCurr, 1.0f / 60.0f);
        if (std::abs(velZero.x) > 1e-6f || std::abs(velZero.y) > 1e-6f) {
            return fail("Static object under static camera produced non-zero motion vector");
        }

        // 5b. Dynamic object moving horizontally at 6.0 units/sec
        mgfx::math::vec3 horizVel(6.0f, 0.0f, 0.0f);
        const float dt = 1.0f / 60.0f;
        auto velMotion = SculpturePresentationDirector::computeScreenSpaceVelocity(
            worldPos, horizVel, viewProjCurr, viewProjCurr, dt);

        if (velMotion.x <= 0.0f) {
            return fail("Rightward moving object must have positive screen-space Δu velocity");
        }
        if (std::abs(velMotion.y) > 1e-5f) {
            return fail("Purely horizontal object velocity produced spurious vertical Δv");
        }

        // 5c. Translating / panning camera reprojection with parallax on off-center object
        mgfx::math::vec3 worldPosOff(1.2f, 1.0f, 0.0f);
        mgfx::math::vec3 eyePrev(-0.3f, 2.0f, 5.0f); // camera was laterally displaced
        mgfx::math::mat4 viewPrev = glm::lookAt(eyePrev, targetCurr, up);
        mgfx::math::mat4 viewProjPrev = proj * viewPrev;

        auto velCamMotion = SculpturePresentationDirector::computeScreenSpaceVelocity(
            worldPosOff, zeroVel, viewProjCurr, viewProjPrev, dt);

        if (!std::isfinite(velCamMotion.x) || !std::isfinite(velCamMotion.y)) {
            return fail("Camera motion reprojection produced non-finite screen-space velocity");
        }
        if (std::abs(velCamMotion.x) < 1e-4f) {
            return fail("Camera lateral displacement must induce measurable parallax Δu");
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: Atmospheric Participating Media In-Scattering
    // -------------------------------------------------------------------------
    {
        const mgfx::math::vec3 rayOrigin(0.0f, 1.0f, -5.0f);
        const mgfx::math::vec3 rayDirection(0.0f, 0.0f, 1.0f);
        const mgfx::math::vec3 sunDirection(0.577f, 0.577f, 0.577f);
        const mgfx::math::vec3 sunRadiance(3.0f, 2.7f, 2.2f);

        auto inScatter = SculpturePresentationDirector::evaluateAtmosphericInScattering(
            rayOrigin, rayDirection, 8.0f, sunDirection, sunRadiance, 0.5f, 0.55f
        );

        if (inScatter.r <= 0.0f || inScatter.g <= 0.0f || inScatter.b <= 0.0f) {
            return fail("Atmospheric in-scattering radiance must be positive");
        }
        if (!std::isfinite(inScatter.r) || !std::isfinite(inScatter.g) || !std::isfinite(inScatter.b)) {
            return fail("Atmospheric in-scattering radiance contains non-finite values");
        }
    }

    std::printf("[CameraTaaJitter] All Halton jitter, velocity stream, and atmospheric scattering tests PASSED successfully.\n");
    return 0;
}
