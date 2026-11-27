#pragma once

// XRTrackingSample — handle-free spatial/input facts sampled from the same
// OpenXR presentation frame that owns predictedDisplayTime.
//
// mGFX deliberately does not know mDojo's canonical TrackingFrame schema.
// This POD vocabulary is the renderer/host boundary: a consuming application
// may translate it into its own evidence model without gaining ownership of
// XrSession, action sets, spaces, or swapchain images.

#include <cstdint>

namespace mgfx::vk {

struct XRPoseSample {
    float position[3] = {0.0f, 0.0f, 0.0f};
    float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool tracked = false;
};

struct XRControllerSample {
    XRPoseSample pose{};
    float trigger = 0.0f;
    float grip = 0.0f;
    float thumbstickX = 0.0f;
    float thumbstickY = 0.0f;
    bool primaryPressed = false;
    bool secondaryPressed = false;
    bool menuPressed = false;
    // Availability is distinct from state. An action that is not active for
    // the current interaction profile must not masquerade as a released B/Y.
    bool secondaryAvailable = false;
};

struct XRTrackingSample {
    // Raw OpenXR XrTime represented as a signed 64-bit integer. For a graphics
    // host this is exactly the predicted display time used for pose location.
    std::int64_t sourceTimestamp = 0;
    XRPoseSample head{};
    XRControllerSample left{};
    XRControllerSample right{};
};

enum class XRTrackingSampleStatus : std::uint8_t {
    Sampled,
    TemporarilyUnavailable,
    SessionEnded,
    Failure,
};

enum class XRTrackingSampleStage : std::uint8_t {
    None,
    PollEvents,
    BeginSession,
    EndSession,
    WaitFrame,
    BeginFrame,
    SyncActions,
    LocateHead,
    LocateLeftHand,
    LocateRightHand,
    ReadTrigger,
    ReadGrip,
    ReadThumbstick,
    ReadPrimary,
    ReadSecondary,
    ReadMenu,
};

struct XRTrackingSampleResult {
    XRTrackingSampleStatus status = XRTrackingSampleStatus::TemporarilyUnavailable;
    XRTrackingSampleStage failureStage = XRTrackingSampleStage::None;
    std::int32_t nativeResult = 0;

    [[nodiscard]] constexpr bool sampled() const noexcept {
        return status == XRTrackingSampleStatus::Sampled;
    }
};

}  // namespace mgfx::vk
