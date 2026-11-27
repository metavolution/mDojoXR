#include <cassert>
#include <cmath>

#include "gameplay/Saber.h"
#include "gameplay/SaberController.h"

namespace {

mdojo::TrackingFrame trackedRightHand(float x) {
    mdojo::TrackingFrame frame{};
    frame.rightControllerTracked = 1;
    frame.rightControllerPose.position[0] = x;
    frame.rightControllerPose.position[1] = 0.0f;
    frame.rightControllerPose.position[2] = 0.0f;
    frame.rightControllerPose.orientation[3] = 1.0f;
    return frame;
}

}  // namespace

int main() {
    using namespace mdojo;

    const SaberSegment previous{{-1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, -1.0f}};
    const SaberSegment current {{ 1.0f, 0.0f, 0.0f}, { 1.0f, 0.0f, -1.0f}};
    const glm::vec3 crossedTarget{0.0f, 0.0f, -0.5f};

    assert(segmentPointDistance(previous, crossedTarget) > 0.9f);
    assert(segmentPointDistance(current, crossedTarget) > 0.9f);
    assert(sweptSegmentPointDistance(previous, current, crossedTarget) < 1.0e-4f);

    SaberController controller;
    controller.update(1.0f / 90.0f, trackedRightHand(-1.0f));
    assert(!controller.sweepValid());
    controller.update(1.0f / 90.0f, trackedRightHand(1.0f));
    assert(controller.sweepValid());
    assert(controller.sweptPointDistance(crossedTarget) < 1.0e-4f);

    // A source/resume discontinuity must not connect the new pose to the old
    // controller pose as one giant scoring cut.
    controller.breakKinematicContinuity();
    controller.update(1.0f / 90.0f, trackedRightHand(-1.0f));
    assert(!controller.sweepValid());
    assert(controller.sweptPointDistance(crossedTarget) > 0.9f);

    return 0;
}
