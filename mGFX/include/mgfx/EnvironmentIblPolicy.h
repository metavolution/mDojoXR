#pragma once

// Environment IBL ownership is intentionally separate from post processing:
// it owns cube descriptors, boot baking, and optional per-frame bake work.
// Disabled tiers (and stable mesh variants that cannot sample ambient) retain
// the black cube stub supplied by IBLPass so view descriptors stay valid; they
// simply never own real cubes or bake work.

#include "mgfx/RenderQuality.h"

#include <cstdint>

namespace mgfx {

enum class EnvironmentIblSource : std::uint8_t {
    Disabled,
    AtmosphereBake,
    PreparedStatic,
};

struct EnvironmentIblPlan {
    bool keepDescriptorStub = true;
    bool allocateRealCubes = false;
    bool bootBake = false;
    bool tickBake = false;
    bool useBakedAmbient = false;
    EnvironmentIblSource source = EnvironmentIblSource::Disabled;
};

// Atmospheric mesh ambient is a capture-sensitive renderer path. Keep named
// desktop tiers below High fail-closed even if an embedding application or a
// hand-authored config flips its raw feature booleans. This policy is shared
// by ownership, UBO upload, and mesh-pipeline selection so one layer cannot
// accidentally reintroduce the path by treating a flag as sufficient.
[[nodiscard]] constexpr bool atmosphereIblTierAdmitted(
    const RenderQuality& quality) noexcept {
    return quality.tier == QualityTier::High || quality.tier == QualityTier::Ultra;
}

// Keep raw-request detection distinct from admission: Engine uses it to emit
// one honest downgrade diagnostic before clearing unsafe lower-tier flags.
[[nodiscard]] constexpr bool environmentIblRequested(
    const RenderQuality& quality) noexcept {
    return quality.atmosphereIBLEnabled || quality.envIBLEnabled;
}

// Normalize only the restricted environment surface. Returning true lets the
// host report an honest downgrade once, while every later consumer receives
// the same zero/stub configuration.
constexpr bool normalizeEnvironmentIblRequest(RenderQuality& quality) noexcept {
    if (atmosphereIblTierAdmitted(quality) || !environmentIblRequested(quality)) {
        return false;
    }
    quality.atmosphereIBLEnabled = false;
    quality.envIBLEnabled = false;
    return true;
}

// This is the ambient-UBO admission decision consumed by Engine::packAtmosphere.
// Keep it beside cube ownership so a lower-tier custom flag cannot make the
// analytical fallback live while real IBL remains correctly disabled.
[[nodiscard]] constexpr bool atmosphereIblEnabled(
    const RenderQuality& quality) noexcept {
    return atmosphereIblTierAdmitted(quality) && quality.atmosphereIBLEnabled;
}

// A real environment is useful only when the constructed mesh variant can
// consume ambient lighting. The stable stage-1 safety variant intentionally
// returns before that code, so allocating/baking cubes there is pure work with
// no visible consumer. Keep the default overload above for quality-only policy
// callers; Engine passes its construction-time consumer fact explicitly.
[[nodiscard]] constexpr EnvironmentIblPlan
resolveEnvironmentIblPlan(const RenderQuality& quality,
                          bool environmentIblConsumerEnabled,
                          bool preparedStaticEnvironment = false) noexcept {
    const bool enabled = atmosphereIblEnabled(quality) && quality.envIBLEnabled &&
                         environmentIblConsumerEnabled;
    if (!enabled) {
        return {};
    }

    // A prepared environment is immutable presentation data. It owns the same
    // sampled cube resources as the atmosphere bake, but it does not schedule
    // boot/per-frame rebakes when Atmosphere changes. Keeping source cadence in
    // the ownership plan prevents a static room reflection from accidentally
    // inheriting the dynamic-sky update loop.
    if (preparedStaticEnvironment) {
        return {
            .keepDescriptorStub = true,
            .allocateRealCubes = true,
            .bootBake = false,
            .tickBake = false,
            .useBakedAmbient = true,
            .source = EnvironmentIblSource::PreparedStatic,
        };
    }

    return {
        .keepDescriptorStub = true,
        .allocateRealCubes = true,
        .bootBake = true,
        .tickBake = true,
        .useBakedAmbient = true,
        .source = EnvironmentIblSource::AtmosphereBake,
    };
}

[[nodiscard]] constexpr EnvironmentIblPlan
resolveEnvironmentIblPlan(const RenderQuality& quality) noexcept {
    return resolveEnvironmentIblPlan(quality, true, false);
}

}  // namespace mgfx
