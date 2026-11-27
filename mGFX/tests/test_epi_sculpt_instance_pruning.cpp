#include "SculptureRenderBridge.h"

#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptureInstancePruning] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    // -------------------------------------------------------------------------
    // Test 1: Density Threshold Filtering
    // -------------------------------------------------------------------------
    {
        epi_sculpt::gpu_abi::PackedSculptureSnapshot snapshot{};
        snapshot.frame.generation = 101U;
        snapshot.activeInstanceCount = 5U;

        // Sample 0: radius 0.1 (low density)
        snapshot.samples[0].positionRadius = {0.0f, 0.0f, -5.0f, 0.1f};
        snapshot.samples[0].colorTint = {0.1f, 0.2f, 0.3f, 0.0f};

        // Sample 1: radius 0.35 (medium-low density)
        snapshot.samples[1].positionRadius = {0.5f, 0.0f, -5.0f, 0.35f};
        snapshot.samples[1].colorTint = {0.2f, 0.3f, 0.4f, 1.0f};

        // Sample 2: radius 0.65 (medium-high density)
        snapshot.samples[2].positionRadius = {-0.5f, 0.0f, -5.0f, 0.65f};
        snapshot.samples[2].colorTint = {0.3f, 0.4f, 0.5f, 2.0f};

        // Sample 3: radius 0.95 (high density)
        snapshot.samples[3].positionRadius = {0.0f, 0.5f, -5.0f, 0.95f};
        snapshot.samples[3].colorTint = {0.4f, 0.5f, 0.6f, 0.0f};

        // Sample 4: invalid radius (-1.0f)
        snapshot.samples[4].positionRadius = {0.0f, 0.0f, -5.0f, -1.0f};
        snapshot.samples[4].colorTint = {0.5f, 0.6f, 0.7f, 1.0f};

        epi_sculpt::SculptureRenderBridge bridge;

        // Default rebuild (no threshold): 1 invalid dropped, 4 retained
        bridge.rebuild(&snapshot);
        if (bridge.instanceCount() != 4U || bridge.droppedSampleCount() != 1U
            || bridge.prunedSampleCount() != 0U || bridge.culledSampleCount() != 0U) {
            return fail("Default rebuild did not retain 4 valid samples with 1 dropped");
        }

        // Filter with threshold 0.5: samples 0 and 1 pruned (radius < 0.5), samples 2 and 3 kept
        epi_sculpt::InstanceFilterOptions densityFilter;
        densityFilter.minDensityThreshold = 0.5f;

        bridge.rebuild(&snapshot, densityFilter);
        if (bridge.instanceCount() != 2U || bridge.droppedSampleCount() != 1U
            || bridge.prunedSampleCount() != 2U || bridge.culledSampleCount() != 0U) {
            return fail("Density filtering did not prune 2 sub-threshold instances");
        }
        if (bridge.band(0U).size() != 1U || bridge.band(2U).size() != 1U || !bridge.band(1U).empty()) {
            return fail("Density filtering corrupted material band distribution");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Frustum Plane Extraction & Sphere / AABB Visibility
    // -------------------------------------------------------------------------
    {
        // Camera at origin looking down -Z with 60 degree vertical FOV, aspect 16:9, near 0.1, far 100.0
        const glm::mat4 view = glm::lookAt(
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 0.0f, -1.0f),
            glm::vec3(0.0f, 1.0f, 0.0f)
        );
        const glm::mat4 proj = glm::perspective(
            glm::radians(60.0f),
            16.0f / 9.0f,
            0.1f,
            100.0f
        );
        const glm::mat4 viewProj = proj * view;

        const auto frustum = epi_sculpt::SculptureRenderBridge::extractFrustum(viewProj);

        // Point directly in front of camera
        const glm::vec3 pInFront(0.0f, 0.0f, -5.0f);
        if (!frustum.isSphereInside(pInFront, 0.5f)) {
            return fail("Frustum failed to classify sphere directly in front of camera as visible");
        }

        // Point behind camera
        const glm::vec3 pBehind(0.0f, 0.0f, 5.0f);
        if (frustum.isSphereInside(pBehind, 0.5f)) {
            return fail("Frustum failed to cull sphere behind camera");
        }

        // Point far to the right (+X outside FOV)
        const glm::vec3 pFarRight(50.0f, 0.0f, -5.0f);
        if (frustum.isSphereInside(pFarRight, 0.5f)) {
            return fail("Frustum failed to cull sphere outside lateral FOV");
        }

        // Point beyond far plane
        const glm::vec3 pBeyondFar(0.0f, 0.0f, -150.0f);
        if (frustum.isSphereInside(pBeyondFar, 0.5f)) {
            return fail("Frustum failed to cull sphere beyond far plane");
        }

        // AABB tests
        if (!frustum.isAABBInside(glm::vec3(-1.0f, -1.0f, -6.0f), glm::vec3(1.0f, 1.0f, -4.0f))) {
            return fail("Frustum failed to classify center AABB as visible");
        }
        if (frustum.isAABBInside(glm::vec3(40.0f, 40.0f, -10.0f), glm::vec3(50.0f, 50.0f, -5.0f))) {
            return fail("Frustum failed to cull off-screen AABB");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Combined Frustum Culling + Density Pruning Batch Rebuild
    // -------------------------------------------------------------------------
    {
        const glm::mat4 view = glm::lookAt(
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 0.0f, -1.0f),
            glm::vec3(0.0f, 1.0f, 0.0f)
        );
        const glm::mat4 proj = glm::perspective(
            glm::radians(60.0f),
            16.0f / 9.0f,
            0.1f,
            100.0f
        );
        const glm::mat4 viewProj = proj * view;

        epi_sculpt::gpu_abi::PackedSculptureSnapshot snapshot{};
        snapshot.frame.generation = 202U;
        snapshot.activeInstanceCount = 4U;

        // Sample 0: in frustum, high density (KEPT)
        snapshot.samples[0].positionRadius = {0.0f, 0.0f, -10.0f, 0.8f};
        snapshot.samples[0].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};

        // Sample 1: in frustum, sub-threshold density (PRUNED by density)
        snapshot.samples[1].positionRadius = {0.0f, 0.0f, -10.0f, 0.2f};
        snapshot.samples[1].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};

        // Sample 2: outside frustum (behind), high density (CULLED by frustum)
        snapshot.samples[2].positionRadius = {0.0f, 0.0f, 10.0f, 0.8f};
        snapshot.samples[2].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};

        // Sample 3: outside frustum (lateral), high density (CULLED by frustum)
        snapshot.samples[3].positionRadius = {50.0f, 0.0f, -10.0f, 0.8f};
        snapshot.samples[3].colorTint = {1.0f, 1.0f, 1.0f, 0.0f};

        epi_sculpt::SculptureRenderBridge bridge;
        epi_sculpt::InstanceFilterOptions options;
        options.minDensityThreshold = 0.5f;
        options.viewProjMatrix = &viewProj;

        bridge.rebuild(&snapshot, options);

        if (bridge.instanceCount() != 1U) {
            return fail("Combined filter did not retain exactly 1 instance");
        }
        if (bridge.prunedSampleCount() != 1U) {
            return fail("Combined filter did not report 1 density-pruned sample");
        }
        if (bridge.culledSampleCount() != 2U) {
            return fail("Combined filter did not report 2 frustum-culled samples");
        }
        if (bridge.droppedSampleCount() != 0U) {
            return fail("Combined filter reported non-zero dropped samples");
        }
    }

    std::printf("[EpiSculptureInstancePruning] PASS: Density thresholding and frustum culling validated.\n");
    return 0;
}
