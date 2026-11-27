#include "mgfx/procedural2B/surfaces/PatternSurfaceAdapter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <stdexcept>
#include <utility>
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"

namespace mgfx::procedural2B::surfaces {
namespace {
using patterns::PatternGenerationError;
using patterns::PatternGenerationFailure;
using patterns::PatternGenerationLimits;
using patterns::PatternGenerationStats;
// v2: shared multi-path grid raster, closed paths, field layer, metallic strokes.
constexpr std::uint32_t kPatternSurfaceVersion = 2u;
constexpr std::size_t kMaxSurfaceSamples = 65'536u;
constexpr std::size_t kMaxPathSamples = 16'384u;

auto fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}
bool range(float v, float lo, float hi) {
    return std::isfinite(v) && v >= lo && v <= hi;
}
bool color(math::vec3 v) {
    return range(v.x, 0.0f, 1.0f) && range(v.y, 0.0f, 1.0f) && range(v.z, 0.0f, 1.0f);
}
bool sameDomain(const math2B::PatternDomain2D& a, const math2B::PatternDomain2D& b) {
    return a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y;
}
void vec(SurfaceBakeKeyBuilder& key, math::vec2 v) { key.scalar(v.x); key.scalar(v.y); }
void vec(SurfaceBakeKeyBuilder& key, math::vec3 v) {
    key.scalar(v.x); key.scalar(v.y); key.scalar(v.z);
}
std::string fingerprint(const std::vector<std::uint8_t>& bytes) {
    return sha256Hex(std::span<const std::uint8_t>(bytes));
}

// Stream explicit little-endian fields; never hash vector storage or padding.
// Supports the full sample cap, unlike the small process-local key builder.
std::string pathsFingerprint(const std::vector<math2B::SampledPath2D>& paths) {
    Sha256Hasher hash;
    const auto integer = [&](std::uint64_t value) {
        std::array<std::uint8_t, 8> bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(value >> (8u * i));
        hash.update(bytes.data(), bytes.size());
    };
    const auto scalar = [&](float value) {
        if (value == 0.0f) value = 0.0f; // Canonicalize -0.0f to +0.0f
        const auto bits = std::bit_cast<std::uint32_t>(value);
        const std::array<std::uint8_t, 4> bytes{
            static_cast<std::uint8_t>(bits), static_cast<std::uint8_t>(bits >> 8u),
            static_cast<std::uint8_t>(bits >> 16u), static_cast<std::uint8_t>(bits >> 24u)};
        hash.update(bytes.data(), bytes.size());
    };
    integer(paths.size());
    for (const auto& path : paths) {
        integer(path.id); integer(path.closed ? 1u : 0u); integer(path.samples.size());
        for (const auto& sample : path.samples) {
            scalar(sample.position.x); scalar(sample.position.y);
            scalar(sample.halfWidth); scalar(sample.arcLength);
        }
    }
    return hash.finalizeHex();
}

void fieldKey(SurfaceBakeKeyBuilder& key, const patterns::WaveInterferenceField& field) {
    key.u32(patterns::kWaveInterferenceAlgorithmVersion);
    vec(key, field.domain.min); vec(key, field.domain.max);
    key.u32(static_cast<std::uint32_t>(field.boundary));
    key.u32(field.termCount);
    for (std::uint32_t i = 0; i < field.termCount; ++i) {
        const auto& t = field.terms[i];
        key.scalar(t.cyclesU); key.scalar(t.cyclesV); key.scalar(t.amplitude); key.scalar(t.phase);
    }
}

void waveParamsKey(SurfaceBakeKeyBuilder& key, const patterns::WaveInterferenceParams& p) {
    key.u32(patterns::kWaveInterferenceAlgorithmVersion);
    vec(key, p.domain.min); vec(key, p.domain.max);
    key.u32(static_cast<std::uint32_t>(p.preset));
    key.u32(p.minMode); key.u32(p.maxMode); key.scalar(p.mixMin); key.scalar(p.detailAmplitude);
    key.u32(p.rippleTerms); key.u32(p.quasiDirections); key.scalar(p.quasiCycles);
    if (p.preset == patterns::WavePreset::GyroidSlice) {
        vec(key, p.gyroidNormal);
        key.scalar(p.gyroidCycles);
        key.scalar(p.gyroidSliceOffset);
    }
}

struct StrokeSegment {
    math::vec2 a{0.0f};
    math::vec2 delta{0.0f};
    float inverseLength2 = 0.0f; // zero for a degenerate (point) segment
    float widthA = 0.0f;
    float widthDelta = 0.0f;
};

// Immutable evaluator state shared by all leaf bake tasks until they drain.
struct PreparedPatternSurface {
    math2B::PatternDomain2D domain;
    PatternSurfaceStyle style;
    FieldBandStyle fieldStyle;
    std::optional<patterns::WaveInterferenceField> field;
    float gradientFloor = 0.0f; // absolute, normalized value per local unit
    float invTwoStrokeSoftness = 0.0f;
    float invTwoBandSoftness = 0.0f;
    std::uint32_t width = 0, height = 0, texelsPerCell = 1, cellShift = 0, cellsX = 0, cellsY = 0;
    std::vector<StrokeSegment> segments;
    std::vector<std::uint32_t> cellStart;    // cellsX*cellsY + 1 prefix offsets
    std::vector<std::uint32_t> cellSegments; // segment indices, ascending per cell
};

float smoothCoverageInv(float distance, float invTwoSoftness) {
    const float u = std::clamp(0.5f - distance * invTwoSoftness, 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

SurfaceTexelSample evaluatePatternSurface(const PreparedPatternSurface& s, math::vec2 uv) {
    const auto point = s.domain.fromUv(uv);
    math::vec3 albedo = s.style.backgroundLinear;
    float roughness = s.style.backgroundRoughness;
    float height = 0.0f;
    if (s.field) {
        const auto wave = s.field->evaluate(point);
        albedo *= 1.0f - s.fieldStyle.antinodeShade * std::min(1.0f, std::abs(wave.value));
        const float slope = std::max(glm::length(wave.gradient), s.gradientFloor);
        const float distance = std::abs(wave.value - s.fieldStyle.level) / slope - s.fieldStyle.halfWidth;
        const float band = s.fieldStyle.opacity * smoothCoverageInv(distance, s.invTwoBandSoftness);
        albedo = glm::mix(albedo, s.fieldStyle.bandLinear, band);
        roughness = std::lerp(roughness, s.fieldStyle.bandRoughness, band);
        height = s.fieldStyle.bandHeight * band;
    }
    float coverage = 0.0f;
    if (!s.segments.empty()) {
        // Cells cover whole texels (power-of-two texelsPerCell); texel-center sample positions
        // never sit on a cell boundary, and binning carries a one-texel safety margin.
        const auto tx = std::min(s.width - 1u, static_cast<std::uint32_t>(std::max(0.0f, uv.x) * static_cast<float>(s.width)));
        const auto ty = std::min(s.height - 1u, static_cast<std::uint32_t>(std::max(0.0f, uv.y) * static_cast<float>(s.height)));
        const std::uint32_t cell = (ty >> s.cellShift) * s.cellsX + (tx >> s.cellShift);
        const float soft = s.style.edgeSoftness;
        float bestDistance = soft;
        for (std::uint32_t i = s.cellStart[cell]; i < s.cellStart[cell + 1u]; ++i) {
            const auto& segment = s.segments[s.cellSegments[i]];
            const auto offset = point - segment.a;
            const float t = std::clamp(glm::dot(offset, segment.delta) * segment.inverseLength2, 0.0f, 1.0f);
            const math::vec2 diff = offset - t * segment.delta;
            const float d2 = glm::dot(diff, diff);
            const float w = segment.widthA + t * segment.widthDelta;
            const float thresh = bestDistance + w;
            if (thresh > 0.0f && d2 < thresh * thresh) {
                bestDistance = std::min(bestDistance, std::sqrt(d2) - w);
                if (bestDistance <= -soft) break; // Coverage saturated at 1.0f
            }
        }
        coverage = smoothCoverageInv(bestDistance, s.invTwoStrokeSoftness);
    }
    SurfaceTexelSample result;
    result.linearAlbedo = glm::mix(albedo, s.style.strokeLinear, coverage);
    result.roughness = std::lerp(roughness, s.style.strokeRoughness, coverage);
    result.height = std::lerp(height, s.style.strokeHeight, coverage);
    result.metallic = s.style.strokeMetallic * coverage;
    return result;
}

struct CellRange { std::uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0; };

// Remaining budget for the surface after a family's generator consumed part.
PatternGenerationLimits remainingAfter(const PatternGenerationLimits& limits, const PatternGenerationStats& used) {
    PatternGenerationLimits remaining = limits;
    remaining.maxWorkUnits = used.workUnits >= limits.maxWorkUnits ? 0u : limits.maxWorkUnits - used.workUnits;
    // Generated path storage is charged again inside the surface admission.
    return remaining;
}

void mergeGeneratorStats(PatternSurfaceBake& bake, const PatternGenerationStats& generated) {
    bake.stats.pathSamples = generated.pathSamples;
    bake.stats.workUnits += generated.workUnits;
    bake.stats.workingBytes = std::max(bake.stats.workingBytes, generated.workingBytes);
}

} // namespace

std::expected<PatternSurfaceBake, PatternGenerationError>
bakePatternSurface(PatternSurfaceInput input, const TextureBakeParams& bake,
                   const PatternGenerationLimits& limits,
                   core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    const auto& style = input.style;
    const auto& bands = input.fieldStyle;
    const bool hasField = input.field.has_value();
    if (input.family.empty() || input.family.size() > 64u || input.semanticSha256.empty() ||
        !input.domain.valid() || (input.strokes.empty() && !hasField) ||
        !color(style.backgroundLinear) || !color(style.strokeLinear) ||
        !range(style.backgroundRoughness, 0.04f, 1.0f) || !range(style.strokeRoughness, 0.04f, 1.0f) ||
        !range(style.strokeHeight, -0.1f, 0.1f) || !range(style.edgeSoftness, 0.000001f, 0.1f) ||
        !range(style.strokeMetallic, 0.0f, 1.0f) ||
        !bake.bakeBaseColor || !range(bake.normalHeightScale, 0.0f, 64.0f) ||
        !range(bake.toksvigStrength, 0.0f, 16.0f) ||
        bake.dimensionPolicy != TextureDimensionPolicy::RequirePowerOfTwo)
        return fail(PatternGenerationFailure::InvalidInput, "invalid bounded pattern surface inputs");
    if (hasField) {
        // A public field value is mutable. Rebuild its derived coefficients and
        // bounds from the same source terms that enter the realization key, so
        // stale or forged derived data cannot change a bake behind a cache hit.
        const auto& field = *input.field;
        if (!sameDomain(field.domain, input.domain) || field.termCount < 1u ||
            field.termCount > patterns::kMaxWaveTerms)
            return fail(PatternGenerationFailure::InvalidInput, "invalid field domain or term count");
        auto canonical = patterns::makeWaveInterferenceField(
            field.domain, field.boundary,
            std::span<const patterns::WaveTerm>(field.terms.data(), field.termCount));
        if (!canonical) return std::unexpected(std::move(canonical.error()));
        input.field = std::move(*canonical);
    }
    if (hasField && (!input.field->domain.valid() || !sameDomain(input.field->domain, input.domain) ||
        input.field->termCount < 1u || input.field->termCount > patterns::kMaxWaveTerms ||
        !std::isfinite(input.field->maxCyclesPerUnit) || !(input.field->maxCyclesPerUnit > 0.0f) ||
        !std::isfinite(input.field->gradientBound) || !(input.field->gradientBound > 0.0f) ||
        !std::isfinite(input.field->amplitudeNorm) || !(input.field->amplitudeNorm > 0.0f) ||
        !color(bands.bandLinear) ||
        !range(bands.bandRoughness, 0.04f, 1.0f) || !range(bands.bandHeight, -0.1f, 0.1f) ||
        !range(bands.level, -1.0f, 1.0f) || !range(bands.halfWidth, 0.000001f, 0.5f) ||
        !range(bands.edgeSoftness, 0.000001f, 0.1f) || !range(bands.opacity, 0.0f, 1.0f) ||
        !range(bands.antinodeShade, 0.0f, 1.0f) || !range(bands.gradientFloor, 0.001f, 1.0f)))
        return fail(PatternGenerationFailure::InvalidInput, "invalid field band layer");
    // A seamless tile is a guarantee: only a periodic field without clamped strokes.
    if (bake.seamlessWrap && (!input.strokes.empty() || !hasField ||
                              input.field->boundary != patterns::WaveBoundary::Periodic))
        return fail(PatternGenerationFailure::InvalidInput, "seamless pattern surface requires a periodic field only");

    std::uint64_t bakeBytes = 0;
    try {
        bakeBytes = estimateTextureBakeWorkingBytes(bake);
    } catch (const GenerationAdmissionError& error) {
        return std::unexpected(PatternGenerationError{PatternGenerationFailure::ScratchLimit, error.what()});
    } catch (const std::invalid_argument& error) {
        return std::unexpected(PatternGenerationError{PatternGenerationFailure::InvalidInput, error.what()});
    }
    const auto span = input.domain.max - input.domain.min;
    const double texelPitch = std::max(static_cast<double>(span.x) / bake.width,
                                       static_cast<double>(span.y) / bake.height);
    const double samplePitch = 0.25 * texelPitch / bake.samplesPerAxis;

    if (hasField) {
        const double wavelength = 1.0 / input.field->maxCyclesPerUnit;
        if (!(wavelength >= 4.0 * texelPitch) || !(2.0 * bands.halfWidth >= texelPitch) ||
            !(bands.halfWidth <= wavelength / 8.0) || !(bands.edgeSoftness >= samplePitch))
            return fail(PatternGenerationFailure::InvalidInput, "field bands are under-resolved or merge for bake");
    }

    // Account for the retained path-vector allocation and each sample-vector
    // capacity, including spare slots. This is modeled payload storage; it does
    // not include allocator metadata, strings, cache owners, task or driver cost.
    std::uint64_t pathBytes = 0;
    const auto chargePathCapacity = [&](std::size_t count, std::size_t elementBytes) {
        if (count > (limits.maxWorkingBytes - pathBytes) / elementBytes) return false;
        pathBytes += static_cast<std::uint64_t>(count) * elementBytes;
        return true;
    };
    if (!chargePathCapacity(input.strokes.capacity(), sizeof(math2B::SampledPath2D)))
        return fail(PatternGenerationFailure::ScratchLimit, "retained path storage exceeds limit");

    // Validate strokes and count segments without allocating.
    std::uint64_t totalSamples = 0, segmentCount = 0;
    for (const auto& path : input.strokes) {
        if (!chargePathCapacity(path.samples.capacity(), sizeof(math2B::PathSample2D)))
            return fail(PatternGenerationFailure::ScratchLimit, "retained path storage exceeds limit");
        const std::size_t n = path.samples.size();
        if (!sameDomain(path.domain, input.domain) || n < 2u || (path.closed && n < 3u) || n > kMaxPathSamples)
            return fail(PatternGenerationFailure::InvalidInput, "invalid stroke path");
        float widest = 0.0f;
        for (const auto& sample : path.samples) {
            if (!std::isfinite(sample.position.x) || !std::isfinite(sample.position.y) ||
                !std::isfinite(sample.halfWidth) || sample.halfWidth < 0.0f)
                return fail(PatternGenerationFailure::InvalidInput, "non-finite stroke sample");
            // The smooth coverage fringe must fit as well as the geometric stroke.
            const double margin = static_cast<double>(sample.halfWidth) + style.edgeSoftness;
            if (sample.position.x - margin < input.domain.min.x || sample.position.x + margin > input.domain.max.x ||
                sample.position.y - margin < input.domain.min.y || sample.position.y + margin > input.domain.max.y)
                return fail(PatternGenerationFailure::InvalidInput, "stroke filter support exceeds domain");
            widest = std::max(widest, sample.halfWidth);
        }
        if (!(2.0 * widest >= texelPitch))
            return fail(PatternGenerationFailure::InvalidInput, "stroke is under-resolved for bake");
        totalSamples += n;
        segmentCount += path.closed ? n : n - 1u;
    }
    if (totalSamples > kMaxSurfaceSamples || totalSamples > limits.maxPathSamples * 4ull)
        return fail(PatternGenerationFailure::OutputLimit, "pattern surface sample limit");
    if (!input.strokes.empty() && !(style.edgeSoftness >= samplePitch))
        return fail(PatternGenerationFailure::InvalidInput, "stroke fringe is under-resolved for bake");

    // Texel-aligned grid: power-of-two cells divide the power-of-two bake.
    const std::uint32_t texelsPerCell = std::min(std::max(4u, std::max(bake.width, bake.height) / 32u),
                                                 std::min(bake.width, bake.height));
    const auto cellShift = static_cast<std::uint32_t>(std::countr_zero(texelsPerCell));
    const std::uint32_t cellsX = bake.width >> cellShift, cellsY = bake.height >> cellShift;
    const double invSpanXToTexel = static_cast<double>(bake.width) / span.x;
    const double invSpanYToTexel = static_cast<double>(bake.height) / span.y;
    const double invTexelsPerCell = 1.0 / static_cast<double>(texelsPerCell);
    const auto cellRange = [&](math::vec2 a, math::vec2 b, float reach) {
        const double lx = (std::min(a.x, b.x) - static_cast<double>(reach) - input.domain.min.x) * invSpanXToTexel - 1.0;
        const double hx = (std::max(a.x, b.x) + static_cast<double>(reach) - input.domain.min.x) * invSpanXToTexel + 1.0;
        const double ly = (std::min(a.y, b.y) - static_cast<double>(reach) - input.domain.min.y) * invSpanYToTexel - 1.0;
        const double hy = (std::max(a.y, b.y) + static_cast<double>(reach) - input.domain.min.y) * invSpanYToTexel + 1.0;
        const auto clampCell = [&](double texel, std::uint32_t cells) {
            const double c = std::floor(texel * invTexelsPerCell);
            return static_cast<std::uint32_t>(std::clamp(c, 0.0, static_cast<double>(cells - 1u)));
        };
        return CellRange{clampCell(lx, cellsX), clampCell(hx, cellsX), clampCell(ly, cellsY), clampCell(hy, cellsY)};
    };
    const auto forEachSegment = [&](auto&& visit) {
        for (const auto& path : input.strokes) {
            const std::size_t n = path.samples.size();
            const std::size_t count = path.closed ? n : n - 1u;
            for (std::size_t i = 0; i < count; ++i) visit(path.samples[i], path.samples[(i + 1u) % n]);
        }
    };
    const std::uint64_t cellCount = static_cast<std::uint64_t>(cellsX) * cellsY;
    const std::uint64_t rangeScratchBytes = segmentCount * sizeof(CellRange);
    if (rangeScratchBytes > limits.maxWorkingBytes - pathBytes)
        return fail(PatternGenerationFailure::ScratchLimit, "combined pattern and bake storage exceeds limit");

    std::vector<CellRange> ranges;
    ranges.reserve(static_cast<std::size_t>(segmentCount));
    std::uint64_t cellReferences = 0;
    forEachSegment([&](const math2B::PathSample2D& a, const math2B::PathSample2D& b) {
        const auto r = cellRange(a.position, b.position, std::max(a.halfWidth, b.halfWidth) + style.edgeSoftness);
        ranges.push_back(r);
        cellReferences += static_cast<std::uint64_t>(r.x1 - r.x0 + 1u) * (r.y1 - r.y0 + 1u);
    });
    if (cellReferences > std::numeric_limits<std::uint32_t>::max())
        return fail(PatternGenerationFailure::OutputLimit, "pattern surface grid references exceed index range");

    // Exact admission: every supersampled texel visits each segment in its cell.
    const std::uint64_t samplesPerTexel = static_cast<std::uint64_t>(bake.samplesPerAxis) * bake.samplesPerAxis;
    std::uint64_t mipTexels = 0;
    for (auto w = bake.width, h = bake.height;; w = std::max(1u, w / 2u), h = std::max(1u, h / 2u)) {
        mipTexels += static_cast<std::uint64_t>(w) * h;
        if (w == 1u && h == 1u) break;
    }
    // Dimensions <= 2048, samples/axis <= 4, references < 2^32, terms <= 16:
    // every product below fits in uint64_t.
    const std::uint64_t strokeVisits = cellReferences * texelsPerCell * texelsPerCell * samplesPerTexel;
    const std::uint64_t fieldEvaluations = hasField
        ? static_cast<std::uint64_t>(bake.width) * bake.height * samplesPerTexel * input.field->termCount : 0u;
    const std::uint64_t work = segmentCount + cellReferences + strokeVisits + fieldEvaluations + mipTexels;
    if (work > limits.maxWorkUnits)
        return fail(PatternGenerationFailure::WorkLimit, "pattern surface work exceeds limit");
    const std::uint64_t gridBytes = segmentCount * sizeof(StrokeSegment) + rangeScratchBytes +
        (cellCount + 1u) * sizeof(std::uint32_t) + cellReferences * sizeof(std::uint32_t);
    if (gridBytes > limits.maxWorkingBytes - pathBytes ||
        bakeBytes > limits.maxWorkingBytes - (pathBytes + gridBytes))
        return fail(PatternGenerationFailure::ScratchLimit, "combined pattern and bake storage exceeds limit");

    PatternSurfaceBake result;
    result.semanticSha256 = input.semanticSha256;
    SurfaceBakeKeyBuilder key;
    key.text("pattern-surface"); key.u32(kPatternSurfaceVersion);
    key.text(input.family); key.text(input.semanticSha256);
    key.text(pathsFingerprint(input.strokes));
    vec(key, input.domain.min); vec(key, input.domain.max);
    vec(key, style.backgroundLinear); vec(key, style.strokeLinear);
    key.scalar(style.backgroundRoughness); key.scalar(style.strokeRoughness);
    key.scalar(style.strokeHeight); key.scalar(style.edgeSoftness); key.scalar(style.strokeMetallic);
    key.boolean(hasField);
    if (hasField) {
        fieldKey(key, *input.field);
        vec(key, bands.bandLinear); key.scalar(bands.bandRoughness); key.scalar(bands.bandHeight);
        key.scalar(bands.level); key.scalar(bands.halfWidth); key.scalar(bands.edgeSoftness);
        key.scalar(bands.opacity); key.scalar(bands.antinodeShade); key.scalar(bands.gradientFloor);
    }
    key.u32(bake.width); key.u32(bake.height); key.u32(bake.samplesPerAxis);
    key.scalar(bake.normalHeightScale); key.scalar(bake.toksvigStrength);
    key.boolean(bake.seamlessWrap); key.boolean(bake.bakeNormalAndOrm);
    key.boolean(bake.bakeBaseColor); key.boolean(bake.bakeNormal); key.boolean(bake.bakeOrm);
    key.boolean(bake.retainEmissiveInBaseColorAlpha);
    key.u32(static_cast<std::uint32_t>(bake.compression));
    key.u32(static_cast<std::uint32_t>(bake.dimensionPolicy));
    auto keyBytes = std::move(key).finish();
    if (!keyBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid pattern realization key");
    result.realizationSha256 = fingerprint(*keyBytes);
    result.stats.pathSamples = static_cast<std::size_t>(totalSamples);
    // Reservation is identical on cache hits: cache retention belongs to host.
    result.stats.workUnits = work;
    result.stats.workingBytes = pathBytes + gridBytes + bakeBytes;
    if (cache) {
        if (auto hit = cache->find(*keyBytes)) {
            result.textures = std::move(*hit);
            result.stats.workUnits = 0u;
            // Range scratch has already been constructed even on this hit.
            result.stats.workingBytes = pathBytes + rangeScratchBytes;
            return result;
        }
    }

    auto prepared = std::make_shared<PreparedPatternSurface>();
    prepared->domain = input.domain;
    prepared->style = style;
    prepared->fieldStyle = bands;
    prepared->field = input.field;
    prepared->gradientFloor = hasField ? bands.gradientFloor * input.field->gradientBound : 0.0f;
    prepared->invTwoStrokeSoftness = 0.5f / style.edgeSoftness;
    prepared->invTwoBandSoftness = hasField ? (0.5f / bands.edgeSoftness) : 0.0f;
    prepared->width = bake.width; prepared->height = bake.height;
    prepared->texelsPerCell = texelsPerCell; prepared->cellShift = cellShift;
    prepared->cellsX = cellsX; prepared->cellsY = cellsY;
    if (segmentCount) {
        prepared->segments.reserve(static_cast<std::size_t>(segmentCount));
        forEachSegment([&](const math2B::PathSample2D& a, const math2B::PathSample2D& b) {
            StrokeSegment segment;
            segment.a = a.position;
            segment.delta = b.position - a.position;
            const float length2 = glm::dot(segment.delta, segment.delta);
            segment.inverseLength2 = length2 > 0.0f ? 1.0f / length2 : 0.0f;
            segment.widthA = a.halfWidth;
            segment.widthDelta = b.halfWidth - a.halfWidth;
            prepared->segments.push_back(segment);
        });
        // Single-pass CSR scatter without a separate cursor array:
        prepared->cellStart.assign(static_cast<std::size_t>(cellCount) + 1u, 0u);
        for (const auto& r : ranges) {
            for (auto cy = r.y0; cy <= r.y1; ++cy)
                for (auto cx = r.x0; cx <= r.x1; ++cx) ++prepared->cellStart[cy * cellsX + cx + 1u];
        }
        for (std::size_t c = 0; c < static_cast<std::size_t>(cellCount); ++c)
            prepared->cellStart[c + 1u] += prepared->cellStart[c];
        prepared->cellSegments.resize(static_cast<std::size_t>(cellReferences));
        for (std::uint32_t s = 0; s < static_cast<std::uint32_t>(ranges.size()); ++s) {
            const auto& r = ranges[s];
            for (auto cy = r.y0; cy <= r.y1; ++cy)
                for (auto cx = r.x0; cx <= r.x1; ++cx)
                    prepared->cellSegments[prepared->cellStart[cy * cellsX + cx]++] = s;
        }
        for (std::size_t c = static_cast<std::size_t>(cellCount); c > 0u; --c) {
            prepared->cellStart[c] = prepared->cellStart[c - 1u];
        }
        prepared->cellStart[0] = 0u;
        std::vector<CellRange>().swap(ranges); // Release CSR build scratch before mip allocation
    }
    input.strokes.clear(); // the prepared segments are the only retained geometry

    const std::shared_ptr<const PreparedPatternSurface> surface = std::move(prepared);
    const SurfaceFieldEvaluator evaluator = [surface](const math::vec2& uv) {
        return evaluatePatternSurface(*surface, uv);
    };
    result.textures = bakeProceduralTextureSet(evaluator, bake, leafWorkers);
    if (cache) cache->insert(std::move(*keyBytes), result.textures);
    return result;
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeEnsoSurface(const patterns::EnsoStrokeParams& p, const SeedTree& seed,
                const PatternSurfaceStyle& style, const TextureBakeParams& bake,
                const PatternGenerationLimits& limits,
                core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    if (p.samples < 3u)
        return fail(PatternGenerationFailure::InvalidInput, "stroke surface needs at least three samples");
    if (p.samples > limits.maxPathSamples || p.samples > kMaxPathSamples)
        return fail(PatternGenerationFailure::OutputLimit, "stroke surface sample limit");
    if (!p.domain.valid() || bake.width == 0u || bake.height == 0u || bake.samplesPerAxis == 0u ||
        !range(style.edgeSoftness, 0.000001f, 0.1f))
        return fail(PatternGenerationFailure::InvalidInput, "invalid stroke surface domain");
    const auto span = p.domain.max - p.domain.min;
    const double texelPitch = std::max(static_cast<double>(span.x) / bake.width,
                                       static_cast<double>(span.y) / bake.height);
    // The middle half of sin(pi*t)'s taper is at least sqrt(1/2). Require that
    // body to span two texels on the coarser domain axis (after subtracting the
    // admitted width interpolation error), an eight-texel inner radius and a
    // one-texel remaining gap. Tips deliberately taper below this width.
    const double bodyWidth = 2.0 * p.halfWidth * (1.0 - p.widthVariation) *
        (p.endpointWidthFraction + (1.0 - p.endpointWidthFraction) * std::numbers::sqrt2_v<double> / 2.0) -
        2.0 * p.maxWidthError;
    const double innerRadius = p.radius * (1.0 - p.radialVariation) - p.maxChordError;
    const double gapClearance = innerRadius * std::sin(static_cast<double>(p.gapRadians) / 2.0) -
        (p.halfWidth * (1.0 + p.widthVariation) + style.edgeSoftness + p.maxChordError + p.maxWidthError);
    if (!(bodyWidth >= 2.0 * texelPitch && innerRadius >= 8.0 * texelPitch && gapClearance >= texelPitch))
        return fail(PatternGenerationFailure::InvalidInput, "stroke body, fringe or gap is under-resolved for bake");

    auto generated = patterns::generateEnsoStroke(p, seed, limits);
    if (!generated) return std::unexpected(std::move(generated.error()));

    SurfaceBakeKeyBuilder semantic;
    semantic.text("enso-stroke"); semantic.u32(patterns::kEnsoStrokeAlgorithmVersion);
    semantic.u64(seed.key()); vec(semantic, p.domain.min); vec(semantic, p.domain.max);
    vec(semantic, p.center); semantic.scalar(p.radius); semantic.scalar(p.halfWidth);
    semantic.scalar(p.startRadians); semantic.scalar(p.gapRadians);
    semantic.scalar(p.radialVariation); semantic.scalar(p.widthVariation);
    semantic.scalar(p.endpointWidthFraction);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid stroke semantic key");

    PatternSurfaceInput input;
    input.family = "enso";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.strokes.push_back(std::move(generated->path));
    input.style = style;
    auto baked = bakePatternSurface(std::move(input), bake, remainingAfter(limits, generated->stats),
                                    leafWorkers, cache);
    if (baked) mergeGeneratorStats(*baked, generated->stats);
    return baked;
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeWaveSurface(const patterns::WaveInterferenceParams& p, const SeedTree& seed,
                const PatternSurfaceStyle& background, const FieldBandStyle& bands,
                const TextureBakeParams& bake, const PatternGenerationLimits& limits,
                core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    auto field = patterns::generateWaveInterference(p, seed);
    if (!field) return std::unexpected(std::move(field.error()));
    SurfaceBakeKeyBuilder semantic;
    semantic.text("wave-interference"); semantic.u64(seed.key());
    waveParamsKey(semantic, p);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid wave semantic key");

    PatternSurfaceInput input;
    input.family = "wave";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.field = *field;
    input.style = background;
    input.fieldStyle = bands;
    return bakePatternSurface(std::move(input), bake, limits, leafWorkers, cache);
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeRosetteSurface(const patterns::PolarRosetteParams& p, const SeedTree& seed,
                   const PatternSurfaceStyle& style,
                   const std::optional<patterns::WaveInterferenceParams>& underlay,
                   const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                   const PatternGenerationLimits& limits,
                   core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    if (underlay && !sameDomain(underlay->domain, p.domain))
        return fail(PatternGenerationFailure::InvalidInput, "underlay domain must match rosette domain");
    auto rosette = patterns::generatePolarRosette(p, seed.child("rosette"), limits);
    if (!rosette) return std::unexpected(std::move(rosette.error()));
    std::optional<patterns::WaveInterferenceField> field;
    if (underlay) {
        auto generated = patterns::generateWaveInterference(*underlay, seed.child("underlay"));
        if (!generated) return std::unexpected(std::move(generated.error()));
        field = *generated;
    }

    SurfaceBakeKeyBuilder semantic;
    semantic.text("polar-rosette"); semantic.u32(patterns::kPolarRosetteAlgorithmVersion);
    semantic.u64(seed.key()); vec(semantic, p.domain.min); vec(semantic, p.domain.max);
    vec(semantic, p.center); semantic.u32(p.ringCount);
    bool anyTipHarmonic = false;
    for (std::uint32_t i = 0; i < p.ringCount; ++i) {
        const auto& ring = p.rings[i];
        semantic.scalar(ring.radius); semantic.u32(ring.petals); semantic.scalar(ring.amplitude);
        semantic.scalar(ring.petalPhase); semantic.scalar(ring.halfWidth); semantic.scalar(ring.widthPulse);
        if (ring.tipHarmonic != 0.0f) anyTipHarmonic = true;
    }
    if (anyTipHarmonic) {
        for (std::uint32_t i = 0; i < p.ringCount; ++i) semantic.scalar(p.rings[i].tipHarmonic);
    }
    semantic.scalar(p.amplitudeJitter); semantic.boolean(p.seededRotation);
    semantic.boolean(underlay.has_value());
    if (underlay) waveParamsKey(semantic, *underlay);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid rosette semantic key");

    PatternSurfaceInput input;
    input.family = "rosette";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.strokes = std::move(rosette->paths);
    input.field = field;
    input.style = style;
    input.fieldStyle = underlayStyle;
    auto baked = bakePatternSurface(std::move(input), bake, remainingAfter(limits, rosette->stats),
                                    leafWorkers, cache);
    if (baked) mergeGeneratorStats(*baked, rosette->stats);
    return baked;
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeHarmonicSurface(const patterns::HarmonicCurvesParams& p, const SeedTree& seed,
                    const PatternSurfaceStyle& style, const TextureBakeParams& bake,
                    const PatternGenerationLimits& limits,
                    core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    auto curves = patterns::generateHarmonicCurves(p, seed, limits);
    if (!curves) return std::unexpected(std::move(curves.error()));

    SurfaceBakeKeyBuilder semantic;
    semantic.text("harmonic-curves"); semantic.u32(patterns::kHarmonicCurvesAlgorithmVersion);
    semantic.u64(seed.key()); vec(semantic, p.domain.min); vec(semantic, p.domain.max);
    semantic.u32(static_cast<std::uint32_t>(p.mode)); vec(semantic, p.center);
    semantic.u32(p.termsPerAxis);
    for (std::uint32_t i = 0; i < p.termsPerAxis; ++i) {
        for (const auto* term : {&p.x[i], &p.y[i]}) {
            semantic.scalar(term->amplitude); semantic.scalar(term->frequency);
            semantic.scalar(term->phase); semantic.scalar(term->damping);
        }
    }
    semantic.scalar(p.duration); semantic.scalar(p.halfWidth); semantic.scalar(p.decayWidth);
    semantic.scalar(p.taperFraction); semantic.u32(p.echoes); semantic.scalar(p.echoScale);
    semantic.scalar(p.phaseJitter); semantic.scalar(p.detuneJitter);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid harmonic semantic key");

    PatternSurfaceInput input;
    input.family = "harmonic";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.strokes = std::move(curves->paths);
    input.style = style;
    auto baked = bakePatternSurface(std::move(input), bake, remainingAfter(limits, curves->stats),
                                    leafWorkers, cache);
    if (baked) mergeGeneratorStats(*baked, curves->stats);
    return baked;
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeFlowSurface(const patterns::FlowLinesParams& p, const SeedTree& seed,
                const PatternSurfaceStyle& style,
                const std::optional<patterns::WaveInterferenceParams>& underlay,
                const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                const PatternGenerationLimits& limits,
                core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    if (underlay && !sameDomain(underlay->domain, p.domain))
        return fail(PatternGenerationFailure::InvalidInput, "underlay domain must match flow domain");
    auto flow = patterns::generateFlowLines(p, seed.child("flow"), limits);
    if (!flow) return std::unexpected(std::move(flow.error()));
    std::optional<patterns::WaveInterferenceField> field;
    if (underlay) {
        auto generated = patterns::generateWaveInterference(*underlay, seed.child("underlay"));
        if (!generated) return std::unexpected(std::move(generated.error()));
        field = *generated;
    }

    SurfaceBakeKeyBuilder semantic;
    semantic.text("flow-lines"); semantic.u32(patterns::kFlowLinesAlgorithmVersion);
    semantic.u64(seed.key()); vec(semantic, p.domain.min); vec(semantic, p.domain.max);
    semantic.u32(static_cast<std::uint32_t>(p.fieldKind));
    semantic.u32(p.seedColumns); semantic.u32(p.seedRows); semantic.scalar(p.seedJitter);
    semantic.scalar(p.stepLength); semantic.u32(p.maxStepsPerLine);
    semantic.u32(p.minSamplesPerLine); semantic.scalar(p.minSpeed);
    semantic.scalar(p.minSeparation); semantic.scalar(p.halfWidth);
    semantic.scalar(p.endpointWidthFraction); semantic.scalar(p.domainPadding);
    semantic.scalar(p.noiseFrequency); semantic.u32(p.noiseOctaves);
    semantic.scalar(p.curlStrength); vec(semantic, p.driftVelocity);
    semantic.u32(p.poleCount); semantic.u32(p.seededPoleCount);
    for (std::uint32_t i = 0; i < p.poleCount && i < patterns::kMaxFlowPoles; ++i) {
        const auto& pole = p.poles[i];
        vec(semantic, pole.center); semantic.scalar(pole.circulation);
        semantic.scalar(pole.radialStrength); semantic.scalar(pole.coreRadius);
    }
    semantic.boolean(underlay.has_value());
    if (underlay) waveParamsKey(semantic, *underlay);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid flow semantic key");

    PatternSurfaceInput input;
    input.family = "flow";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.strokes = std::move(flow->paths);
    input.field = field;
    input.style = style;
    input.fieldStyle = underlayStyle;
    auto baked = bakePatternSurface(std::move(input), bake, remainingAfter(limits, flow->stats),
                                    leafWorkers, cache);
    if (baked) mergeGeneratorStats(*baked, flow->stats);
    return baked;
}

std::expected<PatternSurfaceBake, PatternGenerationError>
bakeStrataSurface(const patterns::StrataContoursParams& p, const SeedTree& seed,
                  const PatternSurfaceStyle& style,
                  const std::optional<patterns::WaveInterferenceParams>& underlay,
                  const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                  const PatternGenerationLimits& limits,
                  core::TaskGraph* leafWorkers, SurfaceBakeCache* cache) {
    if (underlay && !sameDomain(underlay->domain, p.domain))
        return fail(PatternGenerationFailure::InvalidInput, "underlay domain must match strata domain");
    auto strata = patterns::generateStrataContours(p, seed.child("strata"), limits);
    if (!strata) return std::unexpected(std::move(strata.error()));
    std::optional<patterns::WaveInterferenceField> field;
    if (underlay) {
        auto generated = patterns::generateWaveInterference(*underlay, seed.child("underlay"));
        if (!generated) return std::unexpected(std::move(generated.error()));
        field = *generated;
    }

    SurfaceBakeKeyBuilder semantic;
    semantic.text("strata-contours"); semantic.u32(patterns::kStrataContoursAlgorithmVersion);
    semantic.u64(seed.key()); vec(semantic, p.domain.min); vec(semantic, p.domain.max);
    vec(semantic, p.center); vec(semantic, p.tilt);
    semantic.scalar(p.radialWeight); semantic.scalar(p.fbmWeight);
    semantic.scalar(p.baseFrequency); semantic.u32(p.octaves);
    semantic.scalar(p.warpAmplitude); semantic.scalar(p.warpFrequency);
    semantic.u32(p.gridX); semantic.u32(p.gridY);
    semantic.u32(p.levelCount); semantic.scalar(p.minLevel); semantic.scalar(p.maxLevel);
    semantic.u32(p.minSamplesPerContour); semantic.scalar(p.halfWidth);
    semantic.u32(p.majorLineEvery); semantic.scalar(p.majorWidthScale);
    semantic.scalar(p.endpointWidthFraction); semantic.scalar(p.domainPadding);
    semantic.boolean(underlay.has_value());
    if (underlay) waveParamsKey(semantic, *underlay);
    const auto semanticBytes = std::move(semantic).finish();
    if (!semanticBytes) return fail(PatternGenerationFailure::InvalidInput, "invalid strata semantic key");

    PatternSurfaceInput input;
    input.family = "strata";
    input.semanticSha256 = fingerprint(*semanticBytes);
    input.domain = p.domain;
    input.strokes = std::move(strata->paths);
    input.field = field;
    input.style = style;
    input.fieldStyle = underlayStyle;
    auto baked = bakePatternSurface(std::move(input), bake, remainingAfter(limits, strata->stats),
                                    leafWorkers, cache);
    if (baked) mergeGeneratorStats(*baked, strata->stats);
    return baked;
}

} // namespace mgfx::procedural2B::surfaces
