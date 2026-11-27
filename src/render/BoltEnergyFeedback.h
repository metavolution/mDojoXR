#pragma once

// Fixed presentation scale over completed virtual projectile energy. Neither
// the current scene nor the operator's movement statistics normalize this map.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mdojo {

enum class BoltEnergyBand : uint8_t { Unknown, Low, Normal, High, Intense };

struct BoltEnergyStyle {
    std::array<float, 3> color;
    float emission;
    float headRadiusM;
    float tailLengthM;
};

inline constexpr const char* kBoltEnergyFeedbackName = "energy-palette-v1";
inline constexpr float kBoltReferenceEnergyJ = 0.125f; // 1/2 * 0.01 kg * (5 m/s)^2
inline constexpr std::size_t kBoltEnergyMaterialCount = 5;
inline constexpr std::array<BoltEnergyStyle, kBoltEnergyMaterialCount> kBoltEnergyStyles{{
    // Unknown is a separate neutral appearance, never an inferred low impact.
    {{0.20f, 0.32f, 0.48f}, 1.5f, 0.046f, 0.52f},
    {{0.025f, 0.16f, 1.0f}, 1.8f, 0.040f, 0.40f},
    {{0.035f, 0.62f, 1.0f}, 2.8f, 0.046f, 0.48f},
    {{0.10f, 0.78f, 1.0f}, 3.8f, 0.052f, 0.56f},
    {{0.30f, 0.85f, 1.0f}, 4.8f, 0.058f, 0.64f},
}};

[[nodiscard]] inline BoltEnergyBand returnedBoltEnergyBand(float joules, bool available) noexcept {
    if (!available || !std::isfinite(joules) || joules < 0.0f) return BoltEnergyBand::Unknown;
    if (joules < 0.5f * kBoltReferenceEnergyJ) return BoltEnergyBand::Low;
    if (joules < 1.5f * kBoltReferenceEnergyJ) return BoltEnergyBand::Normal;
    if (joules < 3.0f * kBoltReferenceEnergyJ) return BoltEnergyBand::High;
    return BoltEnergyBand::Intense;
}

[[nodiscard]] inline std::size_t boltEnergyMaterialIndex(BoltEnergyBand band) noexcept {
    const auto index = static_cast<std::size_t>(band);
    return index < kBoltEnergyMaterialCount ? index : 0;
}

[[nodiscard]] inline const BoltEnergyStyle& boltEnergyStyle(BoltEnergyBand band) noexcept {
    return kBoltEnergyStyles[boltEnergyMaterialIndex(band)];
}

} // namespace mdojo
