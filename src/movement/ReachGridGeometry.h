#pragma once

// Shared body-relative polar grid used by lead-hand reach coverage and
// bilateral spatial symmetry. One geometry owner prevents two analytics from
// silently classifying the same pose into different cells.

#include <cmath>
#include <cstdint>
#include <optional>

#include <glm/glm.hpp>

namespace mdojo {

struct ReachGridCell {
    uint8_t sector = 0;
    uint8_t band = 0;
};

// ============================================================================
// [EDUCATIONAL: Body-Relative Spherical Reach Discretization]
// ----------------------------------------------------------------------------
// 1. Coordinate System & Sagittal Origin:
//    The input `local` vector is expressed in the player's yaw-stabilized
//    head-relative frame (+X right, +Y up, -Z forward). A dead-zone sphere of
//    radius `kMinReachM = 0.15 m` filters out resting/tucked poses near the
//    head/chest where azimuth and elevation become numerically ill-conditioned.
// 2. Azimuthal Sectoring (8 Compass Wedges):
//    `atan2(local.x, -local.z)` maps forward (-Z) to 0 deg and right (+X) to
//    +90 deg. Shifting by +22.5 deg centers Sector 0 on [-22.5, +22.5] deg
//     directly ahead, partitioning the horizontal plane into 8 uniform 45-deg
//    sectors.
// 3. Elevation Banding (4 Vertical Tiers):
//    `asin(local.y / r)` yields elevation in [-90, +90] deg, partitioned at
//    {-15, +15, +45} deg into Low, Mid-Low, Mid-High, and High reach bands.
// ============================================================================
struct ReachGridGeometry {
    static constexpr int kSectors = 8;
    static constexpr int kBands = 4;
    static constexpr float kMinReachM = 0.15f;

    [[nodiscard]] static std::optional<ReachGridCell> classify(const glm::vec3& local) {
        const float r = glm::length(local);
        if (!std::isfinite(r) || r < kMinReachM) return std::nullopt;
        const float azimuthDeg = glm::degrees(std::atan2(local.x, -local.z));
        const int sector = static_cast<int>(
            std::fmod(azimuthDeg + 22.5f + 360.0f, 360.0f) / 45.0f) % kSectors;
        const float elevDeg = glm::degrees(std::asin(glm::clamp(local.y / r, -1.0f, 1.0f)));
        const int band = elevDeg < -15.0f ? 0 : elevDeg < 15.0f ? 1
                       : elevDeg < 45.0f ? 2 : 3;
        return ReachGridCell{static_cast<uint8_t>(sector), static_cast<uint8_t>(band)};
    }

    [[nodiscard]] static glm::vec3 centroidDirection(uint8_t sector, uint8_t band) {
        static constexpr float kBandCentreDeg[kBands] = {-35.0f, 0.0f, 30.0f, 60.0f};
        const uint8_t safeSector = sector < kSectors ? sector : 0;
        const uint8_t safeBand = band < kBands ? band : 1;
        const float az = glm::radians(45.0f * static_cast<float>(safeSector));
        const float el = glm::radians(kBandCentreDeg[safeBand]);
        return glm::vec3(std::cos(el) * std::sin(az),
                         std::sin(el),
                         -std::cos(el) * std::cos(az));
    }
};

}  // namespace mdojo
