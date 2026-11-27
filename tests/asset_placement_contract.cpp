#include <cmath>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>

#include "assets/DojoAssetPlacement.h"

namespace {

bool near(float a, float b, float eps = 1.0e-4f) {
    return std::fabs(a - b) <= eps;
}

bool nearVec3(const glm::vec3& a, const glm::vec3& b, float eps = 1.0e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

mdojo::AssetCpuSummary boundedSummary(const glm::vec3& aabbMin, const glm::vec3& aabbMax) {
    mdojo::AssetCpuSummary s;
    s.aabbMin = aabbMin;
    s.aabbMax = aabbMax;
    s.hasBounds = true;
    return s;
}

bool checkNoBoundsFallback() {
    mdojo::AssetCpuSummary s;
    s.hasBounds = false;

    const glm::vec3 targetCentre(3.0f, 0.0f, -2.0f);
    const float floorY = 1.5f;
    const auto plan = mdojo::planAssetOnFloor(s, targetCentre, 0.5f, floorY);

    if (plan.usedBounds) return fail("no-bounds summary should not report usedBounds");
    if (plan.model != glm::translate(glm::mat4(1.0f),
                                     glm::vec3(targetCentre.x, floorY, targetCentre.z))) {
        return fail("no-bounds fallback should be an identity-scale translate to (x, floorY, z)");
    }
    return true;
}

bool checkCenteredCubeBounds() {
    // 2x2x2 box centred at the origin.
    const auto s = boundedSummary(glm::vec3(-1.0f), glm::vec3(1.0f));
    const float targetHalfExtent = 0.5f;
    const float floorY = 0.0f;
    const glm::vec3 targetCentre(0.0f);

    const auto plan = mdojo::planAssetOnFloor(s, targetCentre, targetHalfExtent, floorY);

    if (!plan.usedBounds) return fail("bounded summary should report usedBounds");
    if (!near(plan.uniformScale, 0.5f)) return fail("uniform scale mismatch for cube bounds");
    if (!nearVec3(plan.assetCentre, glm::vec3(0.0f))) return fail("asset centre mismatch");
    if (!nearVec3(plan.assetHalfExtent, glm::vec3(1.0f))) return fail("asset half-extent mismatch");

    // The scaled AABB bottom must rest exactly at floorY.
    const glm::vec3 bottomCorner = glm::vec3(plan.model * glm::vec4(-1.0f, -1.0f, -1.0f, 1.0f));
    if (!near(bottomCorner.y, floorY)) return fail("scaled AABB bottom did not land on floorY");

    // The asset centre must land at targetCentre in X/Z.
    const glm::vec3 centre = glm::vec3(plan.model * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    if (!near(centre.x, targetCentre.x) || !near(centre.z, targetCentre.z)) {
        return fail("placed asset centre drifted off targetCentre in X/Z");
    }
    return true;
}

bool checkOffsetAsymmetricBounds() {
    // Off-centre box, half-extent (1, 2, 0.5): the Y axis is the dominant
    // extent, so the scale formula must take the *max* half-extent across
    // all three axes, not just X.
    const auto s = boundedSummary(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(3.0f, 6.0f, 4.0f));
    const float targetHalfExtent = 1.0f;
    const float floorY = 10.0f;
    const glm::vec3 targetCentre(100.0f, 0.0f, -50.0f);

    const auto plan = mdojo::planAssetOnFloor(s, targetCentre, targetHalfExtent, floorY);

    if (!near(plan.uniformScale, 0.5f)) {
        return fail("uniform scale should key off the dominant (Y) half-extent");
    }
    if (!nearVec3(plan.assetCentre, glm::vec3(2.0f, 4.0f, 3.5f))) {
        return fail("asset centre mismatch for offset bounds");
    }

    // The bottom-Y corner (min Y, any X/Z) must land exactly on floorY.
    const glm::vec3 bottomCorner =
        glm::vec3(plan.model * glm::vec4(1.0f, 2.0f, 3.0f, 1.0f));
    if (!near(bottomCorner.y, floorY)) {
        return fail("offset-bounds scaled AABB bottom did not land on floorY");
    }

    // The asset centre (not an arbitrary corner) must land at targetCentre
    // in X/Z.
    const glm::vec3 centre =
        glm::vec3(plan.model * glm::vec4(plan.assetCentre, 1.0f));
    if (!near(centre.x, targetCentre.x) || !near(centre.z, targetCentre.z)) {
        return fail("offset-bounds placement drifted off targetCentre in X/Z");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkNoBoundsFallback()) return 1;
    if (!checkCenteredCubeBounds()) return 1;
    if (!checkOffsetAsymmetricBounds()) return 1;
    std::printf("asset placement contract ok\n");
    return 0;
}
