#include <cstdio>

#include "xr/MgfxXRTrackingSource.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

}  // namespace

int main() {
    using namespace mdojo;
    using namespace mgfx::vk;

    XRTrackingSample source{};
    source.sourceTimestamp = 987654321;
    source.head.tracked = true;
    source.head.position[0] = 1.0f;
    source.head.position[1] = 2.0f;
    source.head.position[2] = 3.0f;
    source.head.orientation[3] = 0.5f;

    source.left.pose.tracked = true;
    source.left.pose.position[0] = -0.4f;
    source.left.trigger = 0.25f;
    source.left.grip = 0.5f;
    source.left.thumbstickX = -0.75f;
    source.left.thumbstickY = 0.8f;
    source.left.primaryPressed = true;
    source.left.menuPressed = true;
    source.left.secondaryAvailable = false;

    source.right.pose.tracked = true;
    source.right.pose.position[2] = -1.25f;
    source.right.trigger = 0.9f;
    source.right.grip = 0.7f;
    source.right.secondaryAvailable = true;
    source.right.secondaryPressed = true;

    const XRSample translated = translateMgfxXRTrackingSample(source);
    if (translated.sourceTimestampNs != source.sourceTimestamp) {
        return fail("predicted display time did not remain exact source timestamp") ? 0 : 1;
    }
    if (!translated.headTracked || translated.head.position[1] != 2.0f) {
        return fail("head tracking pose was not preserved") ? 0 : 1;
    }
    if (!translated.leftTracked || translated.leftState.trigger != 0.25f ||
        translated.leftState.grip != 0.5f || translated.leftState.thumbstickX != -0.75f ||
        translated.leftState.thumbstickY != 0.8f) {
        return fail("left controller analog state was not preserved") ? 0 : 1;
    }
    if ((translated.leftState.buttons & ControllerButton::Primary) == 0 ||
        (translated.leftState.buttons & ControllerButton::Menu) == 0 ||
        translated.leftSecondaryAvailable) {
        return fail("left controller button/availability semantics drifted") ? 0 : 1;
    }
    if ((translated.rightState.buttons & ControllerButton::Secondary) == 0 ||
        !translated.rightSecondaryAvailable) {
        return fail("right Secondary/B state was not preserved") ? 0 : 1;
    }

    const XRTrackingSampleResult unavailable{
        XRTrackingSampleStatus::TemporarilyUnavailable,
        XRTrackingSampleStage::None,
        0,
    };
    const auto unavailableResult = translateMgfxXRTrackingResult(unavailable);
    if (unavailableResult.status != OpenXRSampleStatus::TemporarilyUnavailable) {
        return fail("temporary graphics-source unavailability became a hard failure") ? 0 : 1;
    }

    const XRTrackingSampleResult waitFailure{
        XRTrackingSampleStatus::Failure,
        XRTrackingSampleStage::WaitFrame,
        -42,
    };
    const auto failureResult = translateMgfxXRTrackingResult(waitFailure);
    if (failureResult.status != OpenXRSampleStatus::Failure ||
        failureResult.failureStage != OpenXRFailureStage::WaitFrame ||
        failureResult.nativeResult != -42) {
        return fail("graphics XR failure provenance was not preserved") ? 0 : 1;
    }

    const XRTrackingSampleResult ended{
        XRTrackingSampleStatus::SessionEnded,
        XRTrackingSampleStage::None,
        0,
    };
    if (translateMgfxXRTrackingResult(ended).status != OpenXRSampleStatus::SessionEnded) {
        return fail("graphics XR session end was not preserved") ? 0 : 1;
    }

    std::puts("mGFX XR tracking adapter contract ok");
    return 0;
}
