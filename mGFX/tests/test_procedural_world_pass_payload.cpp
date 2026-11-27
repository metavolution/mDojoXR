#include "mgfx/ProceduralWorldPass.h"
#include "SculptureRenderBridge.h"
#include "mgfx/Engine.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[ProceduralWorldPassPayload] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Push Constant Size, Alignment & Payload Packaging
    // -------------------------------------------------------------------------
    {
        static_assert(sizeof(epi_sculpt::ProceduralPushConstants) <= 128,
                      "ProceduralPushConstants exceeds Vulkan 128-byte limit");

        epi_sculpt::ProceduralPushConstants pc{};
        pc.groupModel = glm::mat4(2.0f);
        pc.activeCount = 1024U;
        pc.colorEffect = 3U;
        pc.stageMask = 0x3FU;
        pc.time = 12.345f;
        pc.chromaBreath = 0.75f;
        pc.lumaDrift = 0.5f;
        pc.paletteBlend = 0.25f;
        pc.audioSpectrum = mgfx::math::vec4(0.1f, 0.2f, 0.3f, 0.4f);
        pc.temporalFeedbackBlend = 0.9f;
        pc.temporalReset = 1U;

        mgfx::ProceduralPayload payload{};
        payload.setPushConstants(pc);

        if (payload.pushConstantSize != sizeof(epi_sculpt::ProceduralPushConstants)) {
            return fail("ProceduralPayload reported incorrect pushConstantSize");
        }

        epi_sculpt::ProceduralPushConstants unpacked{};
        std::memcpy(&unpacked, payload.pushConstants.data(), sizeof(unpacked));

        if (unpacked.activeCount != 1024U || unpacked.colorEffect != 3U
            || unpacked.stageMask != 0x3FU || std::abs(unpacked.time - 12.345f) > 1.0e-5f
            || std::abs(unpacked.chromaBreath - 0.75f) > 1.0e-5f
            || std::abs(unpacked.temporalFeedbackBlend - 0.9f) > 1.0e-5f
            || unpacked.temporalReset != 1U) {
            return fail("ProceduralPayload unpack corrupted push constant data");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Camera Ray Unprojection & Endpoint Reconstruction
    // -------------------------------------------------------------------------
    {
        const glm::vec3 cameraEye(0.0f, 5.0f, 10.0f);
        const glm::vec3 cameraTarget(0.0f, 0.0f, 0.0f);
        const glm::vec3 cameraUp(0.0f, 1.0f, 0.0f);

        const glm::mat4 view = glm::lookAt(cameraEye, cameraTarget, cameraUp);
        const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);

        // Center ray (NDC: 0, 0)
        glm::vec3 rayOrigin(0.0f);
        glm::vec3 rayDir(0.0f);
        const bool unprojected = mgfx::ProceduralWorldPass::unprojectScreenRay(
            view, proj, glm::vec2(0.0f, 0.0f), rayOrigin, rayDir);

        if (!unprojected) {
            return fail("unprojectScreenRay returned false for standard perspective camera");
        }

        const float dirNorm = glm::length(rayDir);
        if (std::abs(dirNorm - 1.0f) > 1.0e-5f) {
            return fail("unprojectScreenRay did not produce a normalized direction vector");
        }

        const glm::vec3 expectedDir = glm::normalize(cameraTarget - cameraEye);
        const float dirDot = glm::dot(rayDir, expectedDir);
        if (dirDot < 0.9999f) {
            return fail("Screen center ray direction does not align with camera look-at vector");
        }

        // Ray endpoints test
        const glm::mat4 invVP = glm::inverse(proj * view);
        glm::vec3 nearWorld(0.0f);
        glm::vec3 farWorld(0.0f);
        mgfx::ProceduralWorldPass::computeRayEndpoints(invVP, glm::vec2(0.0f, 0.0f), nearWorld, farWorld);

        const float distNear = glm::length(nearWorld - cameraEye);
        const float distFar = glm::length(farWorld - cameraEye);

        if (std::abs(distNear - 0.1f) > 1.0e-3f) {
            return fail("Near endpoint distance does not match near clipping plane (0.1)");
        }
        if (std::abs(distFar - 1000.0f) > 1.0f) {
            return fail("Far endpoint distance does not match far clipping plane (1000.0)");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Degenerate Camera Safety
    // -------------------------------------------------------------------------
    {
        const glm::mat4 zeroMat(0.0f);
        glm::vec3 rayOrigin(0.0f);
        glm::vec3 rayDir(0.0f);
        const bool handled = mgfx::ProceduralWorldPass::unprojectScreenRay(
            zeroMat, zeroMat, glm::vec2(0.0f, 0.0f), rayOrigin, rayDir);

        if (handled) {
            return fail("unprojectScreenRay failed to reject singular view-projection matrix");
        }
    }

    std::printf("[ProceduralWorldPassPayload] PASS: Payload layout, packaging, and ray unprojection validated.\n");
    return 0;
}
