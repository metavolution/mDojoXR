#pragma once

// Presentation-only buzzsaw state palette. The simulated rotating knife solids
// exist solely for contact queries; no knife/rotor/fragment meshes are drawn.
// Each entry becomes one immutable generation-owned unlit HDR material. Mobile
// and Desktop High reuse the existing bloom pass; Low still shows state colors.
// Emission belongs to the material, not the per-draw tint, because the mesh
// shader does not multiply material emissiveFactor by the instance color.

#include <array>
#include <cstddef>
#include <cstdint>

namespace mdojo {

enum class MeleeDroneGlow : std::uint8_t {
    Hover,
    RevStarting,
    RevReady,
    Dash,
    Recover,
    StoppedUngraded,
    ModeledArcadeCut,
    Count,
};

// Explicit, finite presentation-only signal policy. The same palette hue and
// gameplay-state identity are retained in both modes: Comfort only reduces
// emitted light. A renderer without bloom uses a lower HDR strength so
// tonemapping does not wash several distinct warning colors toward white.
// Desktop Low can still own bloom (its renderer tier is Standard); never infer
// actual bloom ownership from the public Low/High string.
enum class MeleeGlowComfort : std::uint8_t { Normal, Reduced };

struct MeleeGlowSignalPolicy {
    bool bloomEnabled = false; // absent resolved quality must not assume bloom
    MeleeGlowComfort comfort = MeleeGlowComfort::Normal;
};

[[nodiscard]] constexpr float meleeGlowEmissionScale(
    MeleeGlowSignalPolicy policy) noexcept {
    constexpr float kNoBloomScale = 0.35f;
    constexpr float kComfortScale = 0.45f;
    return (policy.bloomEnabled ? 1.0f : kNoBloomScale) *
           (policy.comfort == MeleeGlowComfort::Reduced ? kComfortScale : 1.0f);
}

inline constexpr std::size_t kMeleeDroneGlowCount =
    static_cast<std::size_t>(MeleeDroneGlow::Count);

struct MeleeDroneGlowStyle {
    const char* label;
    std::array<float, 3> baseColor;
    std::array<float, 3> emissiveColor;
    float emissionStrength;
};

// Fixed, finite palette. In particular, a purple stop is NOT a cut; only the
// short-lived cyan state represents a game-defined modeled arcade kill.
inline constexpr std::array<MeleeDroneGlowStyle, kMeleeDroneGlowCount>
    kMeleeDroneGlowStyles{{
        {"hover",            {0.52f, 0.22f, 0.08f}, {0.85f, 0.30f, 0.08f}, 0.65f},
        {"rev-starting",     {0.70f, 0.40f, 0.13f}, {1.00f, 0.62f, 0.16f}, 1.20f},
        {"rev-ready",        {0.96f, 0.84f, 0.43f}, {1.00f, 0.88f, 0.51f}, 2.20f},
        {"dash",             {0.94f, 0.10f, 0.06f}, {1.00f, 0.10f, 0.05f}, 2.70f},
        {"recover",          {0.18f, 0.39f, 0.55f}, {0.20f, 0.49f, 0.75f}, 0.70f},
        {"stopped-ungraded", {0.48f, 0.19f, 0.75f}, {0.64f, 0.18f, 1.00f}, 2.00f},
        {"modeled-arcade-cut",{0.10f, 0.79f, 0.64f}, {0.08f, 1.00f, 0.76f}, 2.80f},
    }};

[[nodiscard]] constexpr std::size_t meleeDroneGlowIndex(MeleeDroneGlow state) noexcept {
    return static_cast<std::size_t>(state);
}

} // namespace mdojo
