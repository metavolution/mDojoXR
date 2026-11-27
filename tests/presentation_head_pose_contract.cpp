#include <cmath>
#include <cstdio>

#include "app/PresentationHeadPose.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool samePosition(const glm::vec3& actual, const glm::vec3& expected) {
    return std::fabs(actual.x - expected.x) < 1.0e-5f &&
           std::fabs(actual.y - expected.y) < 1.0e-5f &&
           std::fabs(actual.z - expected.z) < 1.0e-5f;
}

}  // namespace

int main() {
    mdojo::PresentationHeadPose presentationHead;
    mdojo::TrackingFrame untrackedAtStart;
    if (!samePosition(presentationHead.observe(untrackedAtStart), {0.0f, 1.70f, 0.0f})) {
        return fail("initial untracked frame did not use the neutral standing location");
    }

    mdojo::TrackingFrame tracked;
    tracked.headsetTracked = 1;
    tracked.headsetPose.position[0] = 1.0f;
    tracked.headsetPose.position[1] = 1.80f;
    tracked.headsetPose.position[2] = -2.0f;
    if (!samePosition(presentationHead.observe(tracked), {1.0f, 1.80f, -2.0f})) {
        return fail("tracked headset pose was not accepted for presentation");
    }

    mdojo::TrackingFrame dropped;
    dropped.headsetTracked = 0;
    dropped.headsetPose.position[0] = -50.0f;
    dropped.headsetPose.position[1] = -50.0f;
    dropped.headsetPose.position[2] = -50.0f;
    if (!samePosition(presentationHead.observe(dropped), {1.0f, 1.80f, -2.0f})) {
        return fail("untracked headset pose replaced the last trusted presentation location");
    }

    mdojo::TrackingFrame recovered;
    recovered.headsetTracked = 1;
    recovered.headsetPose.position[0] = -1.0f;
    recovered.headsetPose.position[1] = 1.75f;
    recovered.headsetPose.position[2] = 3.0f;
    if (!samePosition(presentationHead.observe(recovered), {-1.0f, 1.75f, 3.0f})) {
        return fail("recovered headset pose did not replace the cached presentation location");
    }

    std::printf("presentation head pose contract ok\n");
    return 0;
}
