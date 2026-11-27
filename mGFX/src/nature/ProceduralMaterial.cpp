#include "mgfx/nature/ProceduralMaterial.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mgfx::nature {
namespace {
// Public boundaries validate finite progress in [0, 1] and nonzero steps.
// Use the representable level/steps grid: multiplication rounding must not
// select a grid value above the supplied progress.
double quantizeValidatedMaterialProgress(double progress, std::uint32_t steps) noexcept {
    const double level = std::floor(progress * steps);
    const double quantized = level / steps;
    return quantized > progress ? (level - 1.0) / steps : quantized;
}

// Call only after recipes, identity, progress and steps have been validated.
SurfaceMaterialRecipe interpolateValidatedMaterialRecipe(
        const SurfaceMaterialRecipe& from, const SurfaceMaterialRecipe& to,
        double progress, std::uint32_t steps) {
    if (progress == 0.0) return from;
    if (progress == 1.0) return to;

    const double quantized = quantizeValidatedMaterialProgress(progress, steps);
    if (quantized == 0.0) return from;
    auto result = from;
    result.tileMeters = static_cast<float>(std::lerp(from.tileMeters, to.tileMeters, quantized));
    result.grainMeters = static_cast<float>(std::lerp(from.grainMeters, to.grainMeters, quantized));
    result.grainMeters = std::clamp(result.grainMeters, result.tileMeters / 32.0f, result.tileMeters);
    result.hue = static_cast<float>(std::lerp(from.hue, to.hue, quantized));
    result.brickAspect = static_cast<float>(std::lerp(from.brickAspect, to.brickAspect, quantized));
    result.petrify = static_cast<float>(std::lerp(from.petrify, to.petrify, quantized));
    result.corrosion = static_cast<float>(std::lerp(from.corrosion, to.corrosion, quantized));
    result.damageUvX = static_cast<float>(std::lerp(from.damageUvX, to.damageUvX, quantized));
    result.damageUvY = static_cast<float>(std::lerp(from.damageUvY, to.damageUvY, quantized));
    result.wetness = static_cast<float>(std::lerp(from.wetness, to.wetness, quantized));
    return result;
}
} // namespace

std::string validateMaterialRecipe(const SurfaceMaterialRecipe& r) {
    if (!supportsMaterialGeneratorVersion(r.generatorVersion) || static_cast<std::uint32_t>(r.family) > 7)
        return "unsupported material generator or family";
    if (!std::isfinite(r.tileMeters) || !std::isfinite(r.grainMeters) || !std::isfinite(r.hue) ||
        r.tileMeters <= 0 || r.tileMeters > 1000 || r.grainMeters < r.tileMeters/32.f ||
        r.grainMeters > r.tileMeters || r.hue < 0 || r.hue > 1)
        return "invalid material dimensions or hue";
    if (!std::isfinite(r.brickAspect) || r.brickAspect < 0.5f || r.brickAspect > 8.0f ||
        !std::isfinite(r.petrify) || r.petrify < 0.0f || r.petrify > 1.0f ||
        !std::isfinite(r.corrosion) || r.corrosion < 0.0f || r.corrosion > 1.0f ||
        !std::isfinite(r.damageUvX) || r.damageUvX < 0.0f || r.damageUvX > 1.0f ||
        !std::isfinite(r.damageUvY) || r.damageUvY < 0.0f || r.damageUvY > 1.0f ||
        !std::isfinite(r.wetness) || r.wetness < 0.0f || r.wetness > 1.0f)
        return "invalid material transition or brick parameters";
    return {};
}
SurfaceMaterialRecipe interpolateMaterialRecipe(
        const SurfaceMaterialRecipe& from, const SurfaceMaterialRecipe& to,
        double progress, std::uint32_t steps) {
    const auto fromError = validateMaterialRecipe(from);
    if (!fromError.empty()) throw std::invalid_argument(fromError);
    const auto toError = validateMaterialRecipe(to);
    if (!toError.empty()) throw std::invalid_argument(toError);
    if (from.generatorVersion != to.generatorVersion || from.family != to.family ||
        from.seed != to.seed)
        throw std::invalid_argument("material transition requires matching generator identity");
    if (!std::isfinite(progress) || progress < 0.0 || progress > 1.0 || steps == 0)
        throw std::invalid_argument("invalid material transition progress or steps");
    return interpolateValidatedMaterialRecipe(from, to, progress, steps);
}
namespace {
void validateStopCount(std::span<const MaterialRecipeStop> stops) {
    if (stops.size() < 2 || stops.size() > kMaxMaterialRecipeStops)
        throw std::invalid_argument("invalid material recipe stop count");
}
void validateStopProgress(double progress) {
    if (!std::isfinite(progress) || progress < 0.0 || progress > 1.0)
        throw std::invalid_argument("invalid material stop progress or steps");
}
void validateStopSteps(std::uint32_t stepsPerSegment) {
    if (stepsPerSegment == 0)
        throw std::invalid_argument("invalid material stop progress or steps");
}
// Caller has already admitted the stop count.
void validateStops(std::span<const MaterialRecipeStop> stops) {
    if (stops.front().progress != 0.0 || stops.back().progress != 1.0)
        throw std::invalid_argument("material stops must begin at 0 and end at 1");

    const auto& identity = stops.front().recipe;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const auto& stop = stops[i];
        if (!std::isfinite(stop.progress) || stop.progress < 0.0 || stop.progress > 1.0 ||
            (i != 0 && stop.progress <= stops[i - 1].progress))
            throw std::invalid_argument("invalid material stop position");
        switch (stop.interpolation) {
        case MaterialRecipeInterpolation::Linear:
        case MaterialRecipeInterpolation::Smoothstep:
        case MaterialRecipeInterpolation::Hold:
        case MaterialRecipeInterpolation::Smootherstep:
            break;
        default:
            throw std::invalid_argument("invalid material stop interpolation");
        }
        const auto error = validateMaterialRecipe(stop.recipe);
        if (!error.empty()) throw std::invalid_argument(error);
        if (stop.recipe.generatorVersion != identity.generatorVersion ||
            stop.recipe.family != identity.family || stop.recipe.seed != identity.seed)
            throw std::invalid_argument("material stops require matching generator identity");
    }
}

// Caller has already validated the stops, step count and progress.
SurfaceMaterialRecipe sampleValidatedStops(std::span<const MaterialRecipeStop> stops,
                                           double progress, std::uint32_t stepsPerSegment) {
    if (progress == 0.0) return stops.front().recipe;
    for (std::size_t i = 1; i < stops.size(); ++i) {
        if (progress == stops[i].progress) return stops[i].recipe;
        if (progress < stops[i].progress) {
            const auto& left = stops[i - 1];
            const auto& right = stops[i];
            if (left.interpolation == MaterialRecipeInterpolation::Hold) return left.recipe;
            // Division can round an interior position up to one.
            const double local = std::min((progress - left.progress) /
                                              (right.progress - left.progress),
                                          std::nextafter(1.0, 0.0));
            if (left.interpolation == MaterialRecipeInterpolation::Smoothstep) {
                // The easing calculation can also round an interior position up to one.
                const double eased = std::min(local * local * (3.0 - 2.0 * local),
                                              std::nextafter(1.0, 0.0));
                return interpolateValidatedMaterialRecipe(left.recipe, right.recipe, eased, stepsPerSegment);
            }
            if (left.interpolation == MaterialRecipeInterpolation::Smootherstep) {
                // Evaluate the upper half by symmetry to avoid cancellation near one.
                const double t = local <= 0.5 ? local : 1.0 - local;
                const double lower = t * t * t * (10.0 + t * (-15.0 + 6.0 * t));
                const double eased = std::min(local <= 0.5 ? lower : 1.0 - lower,
                                              std::nextafter(1.0, 0.0));
                return interpolateValidatedMaterialRecipe(left.recipe, right.recipe, eased, stepsPerSegment);
            }
            return interpolateValidatedMaterialRecipe(left.recipe, right.recipe, local, stepsPerSegment);
        }
    }
    // Valid progress is at most the final stop, which is handled above.
    return stops.back().recipe;
}
} // namespace

SurfaceMaterialRecipe sampleMaterialRecipeStops(
        std::span<const MaterialRecipeStop> stops, double progress,
        std::uint32_t stepsPerSegment) {
    validateStopCount(stops);
    validateStopProgress(progress);
    validateStopSteps(stepsPerSegment);
    validateStops(stops);
    return sampleValidatedStops(stops, progress, stepsPerSegment);
}

MaterialRecipeSequence::MaterialRecipeSequence(std::span<const MaterialRecipeStop> stops,
                                               std::uint32_t stepsPerSegment) {
    validateStopCount(stops);
    validateStopSteps(stepsPerSegment);
    validateStops(stops);
    std::copy(stops.begin(), stops.end(), m_stops.begin());
    m_count = stops.size();
    m_steps = stepsPerSegment;
}

SurfaceMaterialRecipe MaterialRecipeSequence::sample(double progress) const {
    validateStopProgress(progress);
    return sampleValidatedStops({m_stops.data(), m_count}, progress, m_steps);
}

SurfaceMaterialRecipe MaterialRecipeSequence::sampleDistance(
        double traveledMeters, double metersToEnd) const {
    if (!std::isfinite(traveledMeters) || traveledMeters < 0.0 ||
        !std::isfinite(metersToEnd) || metersToEnd <= 0.0)
        throw std::invalid_argument("invalid material sequence distance or extent");
    if (traveledMeters >= metersToEnd) return sample(1.0);
    const double progress = std::min(traveledMeters / metersToEnd, std::nextafter(1.0, 0.0));
    return sample(progress);
}

SurfaceMaterialRecipe MaterialRecipeSequence::samplePingPongDistance(
        double traveledMeters, double metersPerLeg) const {
    if (!std::isfinite(traveledMeters) || traveledMeters < 0.0 ||
        !std::isfinite(metersPerLeg) || metersPerLeg <= 0.0)
        throw std::invalid_argument("invalid material sequence distance or extent");

    // remquo supplies quotient parity without overflowing either a quotient or
    // a doubled leg length, even for extreme finite inputs.
    int quotient = 0;
    const double remainder = std::remquo(traveledMeters, metersPerLeg, &quotient);
    const bool odd = quotient % 2 != 0;
    if (remainder == 0.0) return sample(odd ? 1.0 : 0.0);
    const double fraction = std::abs(remainder) / metersPerLeg;
    const double progress = odd ? 1.0 - fraction : fraction;
    return sample(std::min(progress, std::nextafter(1.0, 0.0)));
}

namespace {
void validateWearBase(const SurfaceMaterialRecipe& base) {
    const auto error = validateMaterialRecipe(base);
    if (!error.empty()) throw std::invalid_argument(error);
    if (base.family == MaterialFamily::FoliageCard ||
        base.family == MaterialFamily::BankFoliageCard)
        throw std::invalid_argument("distance wear is unavailable for foliage materials");
}
bool validWearDistance(double traveledMeters) noexcept {
    return std::isfinite(traveledMeters) && traveledMeters >= 0.0;
}
bool validWearProfile(const MaterialWearProfile& profile) noexcept {
    return std::isfinite(profile.metersToFullWear) && profile.metersToFullWear > 0.0 &&
           profile.steps != 0;
}
// The base, profile and distance have been validated by the calling boundary.
SurfaceMaterialRecipe sampleValidatedWear(const SurfaceMaterialRecipe& base, double traveledMeters,
                                          const MaterialWearProfile& profile) {
    if (traveledMeters == 0.0) return base;
    auto result = base;
    if (traveledMeters >= profile.metersToFullWear) {
        result.corrosion = 1.0f;
        return result;
    }
    const double fraction = traveledMeters / profile.metersToFullWear;
    const double quantized = quantizeValidatedMaterialProgress(fraction, profile.steps);
    if (quantized == 0.0) return base;
    result.corrosion = std::lerp(base.corrosion, 1.0f, static_cast<float>(quantized));
    return result;
}
} // namespace

SurfaceMaterialRecipe materialRecipeWithWear(
        const SurfaceMaterialRecipe& base, double traveledMeters,
        const MaterialWearProfile& profile) {
    validateWearBase(base);
    if (!validWearDistance(traveledMeters) || !validWearProfile(profile))
        throw std::invalid_argument("invalid material wear distance or profile");
    return sampleValidatedWear(base, traveledMeters, profile);
}

PreparedMaterialWear::PreparedMaterialWear(const SurfaceMaterialRecipe& base,
                                           const MaterialWearProfile& profile)
    : m_base(base), m_profile(profile) {
    validateWearBase(base);
    if (!validWearProfile(profile))
        throw std::invalid_argument("invalid material wear distance or profile");
}

SurfaceMaterialRecipe PreparedMaterialWear::sampleDistance(double traveledMeters) const {
    if (!validWearDistance(traveledMeters))
        throw std::invalid_argument("invalid material wear distance or profile");
    return sampleValidatedWear(m_base, traveledMeters, m_profile);
}

PreparedMaterialWetness::PreparedMaterialWetness(
        const SurfaceMaterialRecipe& base, const MaterialWetnessResponseProfile& profile)
    : m_base{base}, m_profile{profile} {
    const auto error = validateMaterialRecipe(base);
    if (!error.empty()) throw std::invalid_argument(error);
    if (!std::isfinite(profile.wettingHalfLifeSeconds) || profile.wettingHalfLifeSeconds < 0.0 ||
        !std::isfinite(profile.dryingHalfLifeSeconds) || profile.dryingHalfLifeSeconds < 0.0 ||
        profile.steps == 0)
        throw std::invalid_argument("invalid material wetness response profile");
}

namespace {
void validateWetnessResponseInput(double currentWetness, double targetWetness,
                                  double elapsedSeconds) {
    if (!std::isfinite(currentWetness) || currentWetness < 0.0 || currentWetness > 1.0 ||
        !std::isfinite(targetWetness) || targetWetness < 0.0 || targetWetness > 1.0 ||
        !std::isfinite(elapsedSeconds) || elapsedSeconds < 0.0)
        throw std::invalid_argument("invalid material wetness response input");
}

// Inputs have been validated and the caller handles zero time and equal state.
double advanceValidatedWetness(double currentWetness, double targetWetness,
                               double elapsedSeconds, double halfLife) {
    // At 1075 half-lives the decay rounds to zero. Guard the division so
    // finite, extreme inputs cannot overflow the ratio.
    if (halfLife == 0.0 || (halfLife < 1.0 && elapsedSeconds > halfLife * 1075.0))
        return targetWetness;
    const double ratio = elapsedSeconds / halfLife;
    double result;
    if (ratio < 1.0) {
        constexpr double ln2 = 0.69314718055994530942;
        const double progress = -std::expm1(-ln2 * ratio);
        result = currentWetness + (targetWetness - currentWetness) * progress;
    } else {
        const double decay = std::exp2(-ratio);
        result = targetWetness + (currentWetness - targetWetness) * decay;
    }
    return std::clamp(result, std::min(currentWetness, targetWetness),
                      std::max(currentWetness, targetWetness));
}
} // namespace

double PreparedMaterialWetness::advance(double currentWetness, double targetWetness,
                                        double elapsedSeconds) const {
    validateWetnessResponseInput(currentWetness, targetWetness, elapsedSeconds);
    if (elapsedSeconds == 0.0 || currentWetness == targetWetness) return currentWetness;
    const double halfLife = targetWetness > currentWetness ? m_profile.wettingHalfLifeSeconds
                                                           : m_profile.dryingHalfLifeSeconds;
    return advanceValidatedWetness(currentWetness, targetWetness, elapsedSeconds, halfLife);
}

SurfaceMaterialRecipe PreparedMaterialWetness::sample(double wetness) const {
    if (!std::isfinite(wetness) || wetness < 0.0 || wetness > 1.0)
        throw std::invalid_argument("invalid material wetness sample");
    auto result = m_base;
    if (wetness == 0.0 || wetness == 1.0) {
        result.wetness = static_cast<float>(wetness);
        return result;
    }
    result.wetness = static_cast<float>(quantizeValidatedMaterialProgress(wetness, m_profile.steps));
    return result;
}

PreparedMaterialWetnessCurve::PreparedMaterialWetnessCurve(
        const SurfaceMaterialRecipe& base, std::span<const MaterialWetnessResponseBand> bands,
        std::uint32_t steps)
    : m_sampler(base, MaterialWetnessResponseProfile{1.0, 4.0, steps}) {
    if (bands.empty() || bands.size() > kMaxMaterialWetnessResponseBands)
        throw std::invalid_argument("invalid material wetness response band count");
    double previousUpper = 0.0;
    for (const auto& band : bands) {
        if (!std::isfinite(band.upperWetness) || band.upperWetness <= previousUpper ||
            !std::isfinite(band.wettingHalfLifeSeconds) || band.wettingHalfLifeSeconds <= 0.0 ||
            !std::isfinite(band.dryingHalfLifeSeconds) || band.dryingHalfLifeSeconds <= 0.0)
            throw std::invalid_argument("invalid material wetness response band");
        previousUpper = band.upperWetness;
    }
    if (previousUpper != 1.0)
        throw std::invalid_argument("material wetness response bands must end at 1");
    std::copy(bands.begin(), bands.end(), m_bands.begin());
    m_count = bands.size();
}

double PreparedMaterialWetnessCurve::advance(double currentWetness, double targetWetness,
                                             double elapsedSeconds) const {
    validateWetnessResponseInput(currentWetness, targetWetness, elapsedSeconds);
    if (elapsedSeconds == 0.0 || currentWetness == targetWetness) return currentWetness;

    const bool wetting = targetWetness > currentWetness;
    std::size_t index = 0;
    while (index + 1 < m_count &&
           (wetting ? currentWetness >= m_bands[index].upperWetness
                    : currentWetness > m_bands[index].upperWetness))
        ++index;

    double remainingSeconds = elapsedSeconds;
    for (std::size_t visited = 0; visited < m_count; ++visited) {
        const auto& band = m_bands[index];
        const double halfLife = wetting ? band.wettingHalfLifeSeconds : band.dryingHalfLifeSeconds;
        const double boundary = wetting ? band.upperWetness
                                        : (index == 0 ? 0.0 : m_bands[index - 1].upperWetness);
        // A target at the boundary is asymptotic, not a crossing.
        if (wetting ? targetWetness <= boundary : targetWetness >= boundary)
            return advanceValidatedWetness(currentWetness, targetWetness, remainingSeconds, halfLife);

        const double traversal = std::abs(boundary - currentWetness);
        const double residual = std::abs(targetWetness - boundary);
        const double gap = std::abs(targetWetness - currentWetness);
        constexpr double ln2 = 0.69314718055994530942;
        int logExponent = 0;
        double logMantissa;
        if (traversal <= residual) {
            int traversalExponent = 0;
            int residualExponent = 0;
            int ratioAdjustment = 0;
            const double traversalMantissa = std::frexp(traversal, &traversalExponent);
            const double residualMantissa = std::frexp(residual, &residualExponent);
            const double ratioMantissa = std::frexp(traversalMantissa / residualMantissa,
                                                    &ratioAdjustment);
            const int ratioExponent = traversalExponent - residualExponent + ratioAdjustment;
            if (ratioExponent < std::numeric_limits<double>::min_exponent) {
                // At this scale log1p(ratio) equals ratio to far beyond double precision.
                logMantissa = ratioMantissa;
                logExponent = ratioExponent;
            } else {
                const double ratio = std::scalbn(ratioMantissa, ratioExponent);
                logMantissa = std::frexp(std::log1p(ratio), &logExponent);
            }
        } else {
            // Log subtraction avoids overflow and has no near-zero cancellation.
            logMantissa = std::frexp(std::log(gap) - std::log(residual), &logExponent);
        }
        // Scale the product before division so a tiny log ratio does not lose
        // precision or underflow before it is multiplied by a large half-life.
        int halfLifeExponent = 0;
        int adjustment = 0;
        const double halfLifeMantissa = std::frexp(halfLife, &halfLifeExponent);
        const double crossingMantissa = std::frexp((halfLifeMantissa * logMantissa) / ln2,
                                                   &adjustment);
        const int crossingExponent = halfLifeExponent + logExponent + adjustment;
        int remainingExponent = 0;
        const double remainingMantissa = std::frexp(remainingSeconds, &remainingExponent);
        // Compare before materializing the product, which could overflow.
        if (crossingExponent > remainingExponent ||
            (crossingExponent == remainingExponent && crossingMantissa > remainingMantissa))
            return advanceValidatedWetness(currentWetness, targetWetness, remainingSeconds, halfLife);
        const double crossingSeconds = std::scalbn(crossingMantissa, crossingExponent);

        currentWetness = boundary;
        remainingSeconds -= crossingSeconds;
        if (remainingSeconds == 0.0) return currentWetness;
        // Explicit index progress bounds work even when crossing time underflows.
        if (wetting) ++index;
        else --index;
    }
    return currentWetness;
}

SurfaceMaterialRecipe PreparedMaterialWetnessCurve::sample(double wetness) const {
    return m_sampler.sample(wetness);
}

MaterialGeneratePush materialGeneratePush(const SurfaceMaterialRecipe& r, std::uint32_t extent) {
    const auto error = validateMaterialRecipe(r);
    if (!error.empty()) throw std::invalid_argument(error);
    if (extent != 512 && extent != 1024) throw std::invalid_argument("material extent must be 512 or 1024");
    return {extent, r.seed, static_cast<std::uint32_t>(r.family), r.tileMeters, r.grainMeters, r.hue};
}
MaterialBakeFootprint materialBakeFootprint(std::uint32_t extent) noexcept {
    if (extent != 512 && extent != 1024) return {};
    std::uint64_t pixels=0;
    for (std::uint32_t n=extent; n; n/=2) pixels += std::uint64_t(n)*n;
    const std::uint64_t output = pixels * 12; // Three RGBA8 mip chains.
    const std::uint64_t scratch = pixels * 28 + 257 * sizeof(std::uint32_t);
    return {output, scratch, output + scratch};
}
std::uint64_t estimatedMaterialBytes(std::uint32_t extent) noexcept {
    return materialBakeFootprint(extent).outputBytes;
}
} // namespace mgfx::nature
