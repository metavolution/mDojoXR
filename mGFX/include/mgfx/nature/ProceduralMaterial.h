#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace mgfx::nature {

// Material revision describes the procedural field and mip interpretation,
// not the device, shader binary or final display transform.
enum class MaterialFamily : std::uint32_t {
    Soil, Sand, Rock, Vegetation, Bark, FoliageCard, BankFoliageCard, BrickWall
};

// Adding wetness grows the CPU recipe ABI from 44 to 48 bytes; rebuild callers
// and the matching compute shader artifact. Versions 3 and 4 default to dry.
struct SurfaceMaterialRecipe {
    static constexpr std::uint32_t kLegacyGeneratorVersion = 3;
    static constexpr std::uint32_t kGeneratorVersion = 4;
    std::uint32_t generatorVersion = kGeneratorVersion;
    MaterialFamily family = MaterialFamily::Soil;
    std::uint32_t seed = 0;
    float tileMeters = 4.0f;
    float grainMeters = 0.25f;
    float hue = 0.1f;
    // Optional structural & frame-animatable surface transition parameters:
    // - brickAspect: brick width/height ratio in [0.5, 8.0] for BrickWall.
    // - petrify: [0, 1] progressive petrification ("turning to stone") front.
    // - corrosion: [0, 1] progressive chemical/acid surface damage front.
    // - damageUvX, damageUvY: [0, 1] contact UV center for acid damage.
    float brickAspect = 2.0f;
    float petrify = 0.0f;
    float corrosion = 0.0f;
    float damageUvX = 0.5f;
    float damageUvY = 0.5f;
    // Surface wetness in [0, 1]; zero preserves the dry appearance.
    float wetness = 0.0f;

    [[nodiscard]] constexpr bool operator==(const SurfaceMaterialRecipe&) const noexcept = default;
};

struct MaterialWearProfile {
    double metersToFullWear = 8.0;
    std::uint32_t steps = 32;
};

struct MaterialWetnessResponseProfile {
    double wettingHalfLifeSeconds = 1.0;
    double dryingHalfLifeSeconds = 4.0;
    std::uint32_t steps = 32;
};

// Owns a validated recipe and response profile, without storing simulation
// state or time. Half-lives must be finite and nonnegative; zero makes that
// direction instantaneous after a positive elapsed time. Steps must be nonzero.
// advance requires finite current and target wetness in [0, 1] and finite,
// nonnegative elapsed time. It returns continuous, bounded wetness; the caller
// must retain this value as state rather than feeding back the quantized recipe.
// sample requires finite wetness in [0, 1], rounds down to the steps grid and
// changes only the recipe's wetness. Endpoints are exact; float rounding may
// merge grid levels. Valid calls allocate no memory or revalidate the base.
// Invalid inputs throw std::invalid_argument.
class PreparedMaterialWetness {
public:
    explicit PreparedMaterialWetness(const SurfaceMaterialRecipe& base,
                                     const MaterialWetnessResponseProfile& profile = {});
    [[nodiscard]] double advance(double currentWetness, double targetWetness,
                                 double elapsedSeconds) const;
    [[nodiscard]] SurfaceMaterialRecipe sample(double wetness) const;

private:
    SurfaceMaterialRecipe m_base;
    MaterialWetnessResponseProfile m_profile;
};

struct MaterialWetnessResponseBand {
    double upperWetness = 1.0;
    double wettingHalfLifeSeconds = 1.0;
    double dryingHalfLifeSeconds = 4.0;
};

inline constexpr std::size_t kMaxMaterialWetnessResponseBands = 8;

// Owns a validated recipe and 1..kMaxMaterialWetnessResponseBands bands.
// Upper bounds must be finite, strictly increasing from above zero, and end
// exactly at one. Both half-lives of every band must be finite and positive,
// including for unused directions (unlike the constant profile, zero is not
// accepted). Steps must be nonzero. The caller owns wetness state and time.
// advance requires finite wetness in [0, 1] and finite nonnegative elapsed
// seconds. At a threshold, wetting uses the band above and drying the band below;
// a target exactly at a threshold is approached without crossing. For an unchanged
// target, splitting time into calls agrees within floating-point tolerance,
// subject to rounding and underflow at numerical limits. Retain the continuous
// result as state, not the quantized sample. sample uses the same quantization
// as PreparedMaterialWetness, with exact endpoints. Valid calls allocate no
// memory and do not revalidate the base. Invalid inputs throw invalid_argument.
class PreparedMaterialWetnessCurve {
public:
    explicit PreparedMaterialWetnessCurve(const SurfaceMaterialRecipe& base,
                                          std::span<const MaterialWetnessResponseBand> bands,
                                          std::uint32_t steps = 32);
    [[nodiscard]] double advance(double currentWetness, double targetWetness,
                                 double elapsedSeconds) const;
    [[nodiscard]] SurfaceMaterialRecipe sample(double wetness) const;

private:
    PreparedMaterialWetness m_sampler;
    std::array<MaterialWetnessResponseBand, kMaxMaterialWetnessResponseBands> m_bands{};
    std::size_t m_count = 0;
};

// Stateless transition between recipes sharing generator version, family and
// seed. Progress is finite and in [0, 1]; steps is nonzero. Interior progress
// is rounded down to a step, yielding at most steps + 1 recipe levels (float
// rounding may merge levels). Hue interpolates linearly. Endpoints are returned
// exactly. Invalid recipes, identity, progress or steps throw invalid_argument.
[[nodiscard]] SurfaceMaterialRecipe interpolateMaterialRecipe(
    const SurfaceMaterialRecipe& from, const SurfaceMaterialRecipe& to,
    double progress, std::uint32_t steps = 32);

// Smootherstep applies the quintic 6t^5-15t^4+10t^3 before quantization.
// Its unquantized slope and curvature vanish at both interval endpoints.
enum class MaterialRecipeInterpolation : std::uint8_t {
    Linear = 0, Smoothstep = 1, Hold = 2, Smootherstep = 3
};

// The interpolation mode controls the interval from this stop to the next.
// The final stop's mode is unused but must still be valid. The interpolation
// mode and recipe fields are part of the CPU stop and sequence ABI.
struct MaterialRecipeStop {
    double progress = 0.0;
    SurfaceMaterialRecipe recipe;
    MaterialRecipeInterpolation interpolation = MaterialRecipeInterpolation::Linear;
};

inline constexpr std::size_t kMaxMaterialRecipeStops = 16;

// Owns a fixed inline snapshot of 2..kMaxMaterialRecipeStops authored stops.
// Construction requires finite, strictly increasing positions from 0 to 1,
// valid recipes with matching generator version, family and seed, valid
// interpolation modes on every stop, and nonzero stepsPerSegment. Sampling
// requires finite progress in [0, 1], returns exact
// authored stops and uses the same downward quantization as the stateless API.
// Invalid inputs throw std::invalid_argument. Valid samples allocate no memory
// and never depend on the source storage's lifetime.
class MaterialRecipeSequence {
public:
    explicit MaterialRecipeSequence(std::span<const MaterialRecipeStop> stops,
                                    std::uint32_t stepsPerSegment = 32);
    [[nodiscard]] SurfaceMaterialRecipe sample(double progress) const;

    // Map caller-owned cumulative travel distance to this sequence. Distance
    // must be finite and nonnegative; metersToEnd must be finite and positive.
    // Distance at or beyond metersToEnd selects the final stop. Interior
    // normalized progress is kept below one even if division rounds upward;
    // float rounding or equal authored stops can still merge recipe levels.
    // The caller owns distance, including any reset or reversal policy. Valid
    // samples allocate no memory and do not revalidate the prepared stops.
    [[nodiscard]] SurfaceMaterialRecipe sampleDistance(double traveledMeters,
                                                        double metersToEnd) const;

    // Map cumulative distance back and forth over the sequence, with one leg
    // per metersPerLeg. Zero and even leg boundaries select the first stop;
    // odd boundaries select the last. Distance must be finite and nonnegative,
    // and metersPerLeg finite and positive, or std::invalid_argument is thrown.
    // Interior progress uses the prepared stops and their quantization. The
    // caller owns distance and time; valid samples allocate no memory and do
    // not revalidate the stops.
    [[nodiscard]] SurfaceMaterialRecipe samplePingPongDistance(double traveledMeters,
                                                                double metersPerLeg) const;

private:
    std::array<MaterialRecipeStop, kMaxMaterialRecipeStops> m_stops{};
    std::size_t m_count = 0;
    std::uint32_t m_steps = 0;
};

// Sample a caller-owned sequence of 2..kMaxMaterialRecipeStops stops. Stop
// positions must be finite, strictly increasing in [0, 1], and start at 0
// and end at 1. All recipes must be valid and share generator version, family
// and seed. Progress must be finite and in [0, 1], and stepsPerSegment nonzero.
// Every stop is validated, including when sampling an exact stop. Exact stops
// return their authored recipes; between stops the left stop selects linear,
// smoothstep, quintic smootherstep or hold interpolation. The non-hold modes use
// local progress and the same downward quantization as interpolateMaterialRecipe.
// Float rounding may merge levels.
// Work is bounded by kMaxMaterialRecipeStops; invalid inputs throw
// std::invalid_argument.
[[nodiscard]] SurfaceMaterialRecipe sampleMaterialRecipeStops(
    std::span<const MaterialRecipeStop> stops, double progress,
    std::uint32_t stepsPerSegment = 32);

// Owns a validated snapshot of a wear base and profile. The caller supplies
// cumulative distance; samples validate only that distance and allocate no
// memory for valid input. Construction rejects invalid bases, foliage families,
// nonfinite/nonpositive full-wear distance and zero steps. Sampling rejects
// nonfinite/negative distance. Copies retain independent value snapshots.
class PreparedMaterialWear {
public:
    explicit PreparedMaterialWear(const SurfaceMaterialRecipe& base,
                                  const MaterialWearProfile& profile = {});
    [[nodiscard]] SurfaceMaterialRecipe sampleDistance(double traveledMeters) const;

private:
    SurfaceMaterialRecipe m_base;
    MaterialWearProfile m_profile;
};

// Derive wear from the host's absolute cumulative travel distance. Always pass
// the original base recipe; this stateless mapping does not track motion or
// preserve contact history. Corrosion moves toward one in downward-quantized
// steps, with at most steps + 1 levels. Foliage recipes are unsupported.
// Distance must be finite/nonnegative, metersToFullWear finite/positive, and
// steps nonzero. All other recipe fields retain their authored values.
// Invalid base recipes, distances or profiles throw std::invalid_argument.
[[nodiscard]] SurfaceMaterialRecipe materialRecipeWithWear(
    const SurfaceMaterialRecipe& base, double traveledMeters,
    const MaterialWearProfile& profile = {});

[[nodiscard]] constexpr bool supportsMaterialGeneratorVersion(std::uint32_t version) noexcept {
    return version == SurfaceMaterialRecipe::kLegacyGeneratorVersion ||
           version == SurfaceMaterialRecipe::kGeneratorVersion;
}

// The first six words of the shared compute shader's push constants.
struct MaterialGeneratePush {
    std::uint32_t extent, seed, family;
    float tileMeters, grainMeters, hue;
};

std::string validateMaterialRecipe(const SurfaceMaterialRecipe& recipe);
MaterialGeneratePush materialGeneratePush(const SurfaceMaterialRecipe& recipe, std::uint32_t extent);
struct MaterialBakeFootprint {
    std::uint64_t outputBytes = 0;
    std::uint64_t scratchBytes = 0;
    std::uint64_t totalBytes = 0;
    [[nodiscard]] constexpr bool fits(std::uint64_t maxPayloadBytes) const noexcept {
        return totalBytes != 0 && totalBytes <= maxPayloadBytes;
    }
};
// Unaligned payload sizes; excludes native allocation alignment and metadata.
// Unsupported extents return zero fields.
[[nodiscard]] MaterialBakeFootprint materialBakeFootprint(std::uint32_t extent) noexcept;
std::uint64_t estimatedMaterialBytes(std::uint32_t extent) noexcept;

} // namespace mgfx::nature
