#include <cmath>
#include <cstdio>
#include <limits>

#include "gameplay/BasicEncounterFrame.h"
#include "mgfx/math/Projection.h"

namespace {
bool near(float a, float b) { return std::fabs(a - b) < 0.0001f; }
bool same(glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 0.0001f; }
int fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return 1;
}
}

int main() {
    mdojo::BasicEncounterFrame frame;
    mdojo::TrackingFrame tracking;
    if (frame.acquire(tracking)) return fail("untracked startup accepted");
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = std::numeric_limits<float>::quiet_NaN();
    if (frame.acquire(tracking)) return fail("nonfinite startup accepted");

    tracking.headsetPose.position[0] = 2.0f;
    tracking.headsetPose.position[1] = 0.2f;
    tracking.headsetPose.position[2] = -3.0f;
    const glm::quat yaw = glm::angleAxis(0.7f, glm::vec3(0, 1, 0));
    tracking.headsetPose.orientation[1] = yaw.y;
    tracking.headsetPose.orientation[3] = yaw.w;
    if (!frame.acquire(tracking)) return fail("valid seated startup rejected");
    const auto frozen = frame.worldFromAuthored();
    const auto head = glm::vec3(frozen * glm::vec4(mdojo::BasicEncounterLayout::kAuthoredHead, 1));
    if (!same(head, glm::vec3(2, 0.2f, -3))) return fail("authored head mapping");
    // Authored deck .60m and head 1.70m: 1.10m comfort clearance.
    const auto floor = glm::vec3(frozen * glm::vec4(0, 0.60f, 0, 1));
    if (!near(head.y - floor.y, 1.10f)) return fail("seated floor clearance");
    for (auto point : mdojo::BasicEncounterLayout::kTargetSpots) {
        if (!same(glm::vec3(frozen * glm::vec4(point, 1)), frame.toWorld(point)))
            return fail("environment and gameplay placement diverge");
        if (!same(frame.toAuthored(frame.toWorld(point)), point))
            return fail("yaw transform round trip");
    }
    tracking.headsetPose.position[1] = 1.2f;
    if (!frame.acquire(tracking) || !same(frame.toWorld(mdojo::BasicEncounterLayout::kAuthoredHead), head))
        return fail("ordinary motion dragged environment");
    frame.reset();
    if (!frame.acquire(tracking) || !near(frame.toWorld(mdojo::BasicEncounterLayout::kAuthoredHead).y, 1.2f))
        return fail("continuity reset failed to reacquire");

    // Asymmetric rays must hit the exact Vulkan image edges. Symmetric FOV
    // alone hides an incorrect sign on the vertical principal-point offset.
    constexpr float left = -0.8f, right = 0.6f, up = 0.7f, down = -0.5f;
    constexpr float zNear = 0.1f, zFar = 20.0f;
    for (bool reverse : {false, true}) {
        const auto p = reverse
            ? mgfx::math::perspectiveVkOffCenterReverseZ(left, right, up, down, zNear, zFar)
            : mgfx::math::perspectiveVkOffCenter(left, right, up, down, zNear, zFar);
        const auto ndc = [&](glm::vec3 ray) {
            const glm::vec4 clip = p * glm::vec4(ray, 1);
            return glm::vec3(clip) / clip.w;
        };
        if (!near(ndc({std::tan(left), 0, -1}).x, -1) ||
            !near(ndc({std::tan(right), 0, -1}).x, 1) ||
            !near(ndc({0, std::tan(up), -1}).y, -1) ||
            !near(ndc({0, std::tan(down), -1}).y, 1))
            return fail("asymmetric eye ray misses image edge");
        if (!near(ndc({0, 0, -zNear}).z, reverse ? 1 : 0) ||
            !near(ndc({0, 0, -zFar}).z, reverse ? 0 : 1))
            return fail("eye projection depth endpoints");
    }
    std::puts("Quest startup placement/projection contract passed");
}
