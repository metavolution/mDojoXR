#include "../../3dEpiSculpTMorph/SculptureCaptureCamera.h"
#include "../../3dEpiSculpTMorph/SculptureCaptureAdmission.h"
#include <cassert>
#include <optional>

using namespace epi_sculpt;
using namespace mgfx::vk;

int main() {
    SculptureWorldState state;
    state.time = 12.5f;
    state.morph = 0.75f;
    state.cameraAngle = 1.2f;
    mgfx::Camera camera;
    camera.eye = {8.0f, 4.0f, -2.0f};
    camera.target = {1.0f, -3.0f, 2.0001f}; // Retain even small target jitter.
    camera.up = {0.0f, 0.8f, 0.6f};
    const auto expected = captureCameraPose(state, camera);
    assert(!state.hasCameraOverride); // No mutation of live state.
    assert(expected.time == state.time && expected.morph == state.morph);
    assert(expected.cameraAngle == state.cameraAngle);
    for (int axis = 0; axis < 3; ++axis) {
        assert(expected.cameraEye[axis] == camera.eye[axis]);
        assert(expected.cameraTarget[axis] == camera.target[axis]);
        assert(expected.cameraUp[axis] == camera.up[axis]);
    }

    SculptureCaptureAdmission intent;
    CaptureLifecycle lifecycle(1);
    std::optional<SculptureWorldState> saved;
    const auto recordFrame = [&] {
        return intent.admit([&](auto) {
            const auto captured = captureCameraPose(state, camera);
            return lifecycle.request(SculptureCaptureAdmission::completedOnly(
                [&, captured](const CaptureResult&) { saved = captured; }));
        });
    };
    intent.onEvent(EventCapture{});
    // Without a recording callback (e.g. minimized), intent is not consumed.
    assert(intent.snapshotPending() && !lifecycle.queued());
    assert(recordFrame() == CaptureAdmission::Accepted);
    assert(lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM}));
    lifecycle.markSubmitted(0);
    camera.eye = {-100.0f, -100.0f, -100.0f};
    camera.target = {0.0f, 0.0f, 0.0f};
    state.time = 99.0f;
    std::uint8_t pixels[4]{};
    lifecycle.complete(0, pixels);
    assert(saved && saved->hasCameraOverride);
    assert(saved->cameraEye[0] == expected.cameraEye[0]);
    assert(saved->cameraTarget[2] == expected.cameraTarget[2]);
    assert(saved->time == expected.time);

    // Busy snapshots must bind the later recording camera on retry, never the
    // attempted camera whose callback was rejected by admission.
    assert(lifecycle.request([](const CaptureOutcome&) {}) == CaptureAdmission::Accepted);
    intent.onEvent(EventSnapshotControl{});
    assert(recordFrame() == CaptureAdmission::Busy);
    camera.eye = {21.0f, 22.0f, 23.0f};
    assert(lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM}));
    lifecycle.markSubmitted(0);
    lifecycle.complete(0, pixels);
    assert(recordFrame() == CaptureAdmission::Accepted);
    assert(lifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM}));
    lifecycle.markSubmitted(0);
    camera.eye = {0.0f, 0.0f, 0.0f};
    lifecycle.complete(0, pixels);
    assert(saved->cameraEye[0] == 21.0f && saved->time == 99.0f);
}
