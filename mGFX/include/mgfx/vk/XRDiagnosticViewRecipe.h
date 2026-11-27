#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mgfx::vk {

// Stable generator inputs, not a sampled pose or a claim of physical tracking.
// Revision names the pose algorithm; all tunable values travel with the frame.
struct XRDiagnosticViewRecipe {
    std::uint32_t revision = 0;
    std::array<float, 4> fov{}; // left, right, up, down; radians
    std::array<float, 2> eyeOffsetsM{};
    float headHeightM = 0.0f;
    std::array<double, 4> yawBoundariesSeconds{};
    std::array<float, 5> yawRadians{};
    // Revision 2: a fixed pitched/translated pose after the first boundary.
    // Before that boundary the original forward 1.70m head acquires room anchors.
    float pitchRadians = 0;
    std::array<float, 2> headOffsetM{}; // X/Z; stereo offsets remain head-local.
    bool operator==(const XRDiagnosticViewRecipe&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        if ((revision != 1 && revision != 2) || !std::isfinite(headHeightM) || headHeightM < 0.0f)
            return false;
        if (!std::isfinite(pitchRadians) || std::abs(pitchRadians) >= 1.5707964f ||
            !std::isfinite(headOffsetM[0]) || !std::isfinite(headOffsetM[1])) return false;
        if (revision == 1 && (pitchRadians != 0 || headOffsetM[0] != 0 || headOffsetM[1] != 0))
            return false;
        if (revision == 2 && (headHeightM < .1f || headHeightM > 3 ||
            std::abs(headOffsetM[0]) > 24 || std::abs(headOffsetM[1]) > 32)) return false;
        for (const float angle : fov)
            if (!std::isfinite(angle) || std::abs(angle) >= 1.5707963267948966f)
                return false;
        if (!(fov[0] < fov[1] && fov[3] < fov[2]) ||
            !std::isfinite(eyeOffsetsM[0]) || !std::isfinite(eyeOffsetsM[1]) ||
            !(eyeOffsetsM[0] < eyeOffsetsM[1])) return false;
        double previous = 0.0;
        for (const double boundary : yawBoundariesSeconds) {
            if (!std::isfinite(boundary) || boundary <= previous) return false;
            previous = boundary;
        }
        for (const float yaw : yawRadians)
            if (!std::isfinite(yaw)) return false;
        return true;
    }

    [[nodiscard]] float yawAtTime(double seconds) const noexcept {
        for (std::size_t i = 0; i < yawBoundariesSeconds.size(); ++i)
            if (seconds < yawBoundariesSeconds[i]) return yawRadians[i];
        return yawRadians.back();
    }

    [[nodiscard]] std::array<float, 3> headAtTime(double seconds) const noexcept {
        if (revision == 2 && seconds < yawBoundariesSeconds[0]) return {0, 1.70f, 0};
        return {headOffsetM[0], headHeightM, headOffsetM[1]};
    }
    [[nodiscard]] std::array<float, 4> orientationAtTime(double seconds) const noexcept {
        const float yaw = yawAtTime(seconds);
        if (revision == 1) return {0, std::sin(yaw * .5f), 0, std::cos(yaw * .5f)};
        const float pitch = seconds < yawBoundariesSeconds[0] ? 0 : pitchRadians;
        const float sy=std::sin(yaw*.5f), cy=std::cos(yaw*.5f);
        const float sp=std::sin(pitch*.5f), cp=std::cos(pitch*.5f);
        return {cy*sp, sy*cp, -sy*sp, cy*cp}; // yaw about Y, then local pitch about X
    }
};

// The generator consumes these same bytes that its output carries downstream.
// Eye offsets preserve the existing arithmetic, including rotation about head Y.
inline constexpr XRDiagnosticViewRecipe kXRDiagnosticViewRecipe{
    1, {-0.90f, 0.90f, 0.90f, -0.90f}, {-0.032f, 0.032f}, 1.70f,
    {3.0, 7.0, 11.0, 14.0}, {0.0f, -0.60f, 0.60f, 0.0f, -0.60f}};

} // namespace mgfx::vk
