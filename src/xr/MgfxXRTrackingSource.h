#pragma once

// Adapter from mGFX's graphics-session sample vocabulary into mDojo's raw XR
// tracking vocabulary. Both sides remain handle-free here: the application can
// borrow the renderer-owned XrSession through XRTrackingSource without learning
// OpenXR/Vulkan lifetime details or inventing a second session.

#include "mgfx/vk/XRTrackingSample.h"
#include "xr/XRTrackingSource.h"

namespace mgfx::vk {
class XRSwapchain;
}

namespace mdojo {

[[nodiscard]] constexpr OpenXRFailureStage translateMgfxXRTrackingStage(
    mgfx::vk::XRTrackingSampleStage stage) noexcept {
    using Source = mgfx::vk::XRTrackingSampleStage;
    switch (stage) {
        case Source::None: return OpenXRFailureStage::None;
        case Source::PollEvents: return OpenXRFailureStage::PollEvents;
        case Source::BeginSession: return OpenXRFailureStage::BeginSession;
        case Source::EndSession: return OpenXRFailureStage::EndSession;
        case Source::WaitFrame: return OpenXRFailureStage::WaitFrame;
        case Source::BeginFrame: return OpenXRFailureStage::BeginFrame;
        case Source::SyncActions: return OpenXRFailureStage::SyncActions;
        case Source::LocateHead: return OpenXRFailureStage::LocateHead;
        case Source::LocateLeftHand: return OpenXRFailureStage::LocateLeftHand;
        case Source::LocateRightHand: return OpenXRFailureStage::LocateRightHand;
        case Source::ReadTrigger: return OpenXRFailureStage::ReadTrigger;
        case Source::ReadGrip: return OpenXRFailureStage::ReadGrip;
        case Source::ReadThumbstick: return OpenXRFailureStage::ReadThumbstick;
        case Source::ReadPrimary: return OpenXRFailureStage::ReadPrimary;
        case Source::ReadSecondary: return OpenXRFailureStage::ReadSecondary;
        case Source::ReadMenu: return OpenXRFailureStage::ReadMenu;
    }
    return OpenXRFailureStage::None;
}

[[nodiscard]] constexpr OpenXRSampleStatus translateMgfxXRTrackingStatus(
    mgfx::vk::XRTrackingSampleStatus status) noexcept {
    using Source = mgfx::vk::XRTrackingSampleStatus;
    switch (status) {
        case Source::Sampled: return OpenXRSampleStatus::Sampled;
        case Source::TemporarilyUnavailable:
            return OpenXRSampleStatus::TemporarilyUnavailable;
        case Source::SessionEnded: return OpenXRSampleStatus::SessionEnded;
        case Source::Failure: return OpenXRSampleStatus::Failure;
    }
    return OpenXRSampleStatus::Failure;
}

inline TrackingPose translateMgfxXRPose(const mgfx::vk::XRPoseSample& source) noexcept {
    TrackingPose out{};
    for (int i = 0; i < 3; ++i) out.position[i] = source.position[i];
    for (int i = 0; i < 4; ++i) out.orientation[i] = source.orientation[i];
    return out;
}

inline ControllerState translateMgfxXRController(
    const mgfx::vk::XRControllerSample& source) noexcept {
    ControllerState out{};
    out.trigger = source.trigger;
    out.grip = source.grip;
    out.thumbstickX = source.thumbstickX;
    out.thumbstickY = source.thumbstickY;
    if (source.primaryPressed) out.buttons |= ControllerButton::Primary;
    if (source.secondaryPressed) out.buttons |= ControllerButton::Secondary;
    if (source.menuPressed) out.buttons |= ControllerButton::Menu;
    return out;
}

inline XRSample translateMgfxXRTrackingSample(
    const mgfx::vk::XRTrackingSample& source) noexcept {
    XRSample out{};
    out.sourceTimestampNs = source.sourceTimestamp;
    out.head = translateMgfxXRPose(source.head);
    out.headTracked = source.head.tracked;
    out.leftPose = translateMgfxXRPose(source.left.pose);
    out.leftTracked = source.left.pose.tracked;
    out.leftState = translateMgfxXRController(source.left);
    out.leftSecondaryAvailable = source.left.secondaryAvailable;
    out.rightPose = translateMgfxXRPose(source.right.pose);
    out.rightTracked = source.right.pose.tracked;
    out.rightState = translateMgfxXRController(source.right);
    out.rightSecondaryAvailable = source.right.secondaryAvailable;
    return out;
}

inline OpenXRSampleResult translateMgfxXRTrackingResult(
    const mgfx::vk::XRTrackingSampleResult& source) noexcept {
    return {
        translateMgfxXRTrackingStatus(source.status),
        translateMgfxXRTrackingStage(source.failureStage),
        source.nativeResult,
    };
}

class MgfxXRTrackingSource final : public XRTrackingSource {
public:
    explicit MgfxXRTrackingSource(mgfx::vk::XRSwapchain& swapchain) noexcept
        : m_swapchain(swapchain) {}

    OpenXRSampleResult sample(XRSample& out) override;
    [[nodiscard]] std::uint64_t continuityGeneration() const noexcept override;

private:
    mgfx::vk::XRSwapchain& m_swapchain;
};

}  // namespace mdojo
