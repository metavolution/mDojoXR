#pragma once

// One declared solid model for future collision, rendering and complementary
// plane cuts. These are closed faceted solids, not spherical collision proxies.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mdojo {

struct MeleeSolidGeometry {
    static constexpr const char* kRevision = "buzzsaw-solids-v1";
    static constexpr std::size_t kKnifeCount = 6;
    static constexpr std::size_t kPartCount = 1 + kKnifeCount;
    static constexpr double kShellRadiusM = 0.18;
    static constexpr double kShellHalfDepthM = 0.105;
    static constexpr double kKnifeTipRadiusM = 0.29;
    static constexpr double kKnifeHalfThicknessM = 0.012;
    static constexpr double kBoundingRadiusM = 0.291; // rejection only
    static constexpr double kTwoPi = 6.28318530717958647692;
    static constexpr std::uint8_t kAllParts = (1u << kPartCount) - 1u;
};

using MeleeSolidFace = std::array<std::uint8_t, 3>;

template<std::size_t Vertices, std::size_t Faces>
struct MeleeConvexSolid {
    std::array<glm::dvec3, Vertices> vertices;
    std::array<MeleeSolidFace, Faces> faces; // outward CCW, shared geometric edges
};

inline const MeleeConvexSolid<14, 24> kMeleeShellSolid = [] {
    MeleeConvexSolid<14, 24> solid{};
    constexpr double h = 0.86602540378443864676;
    constexpr std::array<std::array<double, 2>, 12> ring{{
        {1,0}, {h,0.5}, {0.5,h}, {0,1}, {-0.5,h}, {-h,0.5},
        {-1,0}, {-h,-0.5}, {-0.5,-h}, {0,-1}, {0.5,-h}, {h,-0.5}
    }};
    for (std::size_t i = 0; i < ring.size(); ++i) {
        solid.vertices[i] = glm::dvec3(ring[i][0], ring[i][1], 0) *
                            MeleeSolidGeometry::kShellRadiusM;
        const auto a = static_cast<std::uint8_t>(i);
        const auto b = static_cast<std::uint8_t>((i + 1) % ring.size());
        solid.faces[2 * i] = {a, b, 12};
        solid.faces[2 * i + 1] = {b, a, 13};
    }
    solid.vertices[12] = {0, 0, MeleeSolidGeometry::kShellHalfDepthM};
    solid.vertices[13] = {0, 0, -MeleeSolidGeometry::kShellHalfDepthM};
    return solid;
}();

inline const MeleeConvexSolid<6, 8> kMeleeKnifeSolid = [] {
    MeleeConvexSolid<6, 8> solid{};
    const double z = MeleeSolidGeometry::kKnifeHalfThicknessM;
    solid.vertices = {{
        {0.13,-0.025,-z}, {MeleeSolidGeometry::kKnifeTipRadiusM,0,-z}, {0.13,0.025,-z},
        {0.13,-0.025,z}, {MeleeSolidGeometry::kKnifeTipRadiusM,0,z}, {0.13,0.025,z}
    }};
    solid.faces = {{{0,2,1}, {3,4,5}, {0,1,4}, {0,4,3},
                    {1,2,5}, {1,5,4}, {2,0,3}, {2,3,5}}};
    return solid;
}();

struct MeleeSolidPose {
    glm::dvec3 position{0.0};
    glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
    // Unwrapped over one admitted interval. A full turn is motion, not zero
    // travel; only trigonometric evaluation reduces the angle modulo 2*pi.
    double rotorAngle = 0.0;
};

[[nodiscard]] inline bool finiteMeleeVector(const glm::dvec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] inline bool normalizeMeleeSolidPose(MeleeSolidPose& pose) noexcept {
    if (!finiteMeleeVector(pose.position) || !std::isfinite(pose.rotorAngle)) return false;
    const auto q = pose.orientation;
    const double norm2 = glm::dot(q, q);
    if (!std::isfinite(norm2) || norm2 < 1.0e-12) return false;
    pose.orientation /= std::sqrt(norm2);
    return true;
}

// Part 0 is the shell; parts 1..6 are stable rotor knife identities.
[[nodiscard]] inline glm::dquat meleeSolidPartRotation(
    const MeleeSolidPose& pose, std::uint8_t part) noexcept {
    if (part == 0) return pose.orientation;
    const double phase = std::remainder(pose.rotorAngle, MeleeSolidGeometry::kTwoPi) +
        (part - 1) * MeleeSolidGeometry::kTwoPi / MeleeSolidGeometry::kKnifeCount;
    return pose.orientation * glm::angleAxis(phase, glm::dvec3(0, 0, 1));
}

} // namespace mdojo
