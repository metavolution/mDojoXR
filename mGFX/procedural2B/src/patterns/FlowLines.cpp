#include "mgfx/procedural2B/patterns/FlowLines.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardSampleLimit = 16'384u;
constexpr std::uint32_t kGridRes = 64u;
constexpr double kPi = std::numbers::pi_v<double>;

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

bool finiteIn(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

struct ResolvedFlowField {
    FlowFieldKind kind = FlowFieldKind::CurlNoise;
    float noiseFrequency = 1.65f;
    std::uint32_t noiseOctaves = 3u;
    std::uint32_t noiseSeed = 0x2B04u;
    math::vec2 phaseOffset{0.0f};
    float curlScale = 1.65f; // curlStrength * noiseFrequency
    math::vec2 driftVelocity{0.0f};
    std::uint32_t poleCount = 0u;
    std::array<FlowPole, kMaxFlowPoles> poles{};
    std::array<float, kMaxFlowPoles> coreRadiusSq{};

    [[nodiscard]] math::vec2 velocity(math::vec2 p) const noexcept {
        math::vec2 v = driftVelocity;
        if (kind == FlowFieldKind::CurlNoise) {
            const math::vec2 q = p * noiseFrequency + phaseOffset;
            const math2B::ScalarSample2D psi = math2B::fbm2D(q, noiseOctaves, noiseSeed);
            // Stream-function curl: (dPsi/dy, -dPsi/dx), chain-ruled by noiseFrequency.
            v += curlScale * math::vec2(psi.gradient.y, -psi.gradient.x);
        } else {
            for (std::uint32_t i = 0; i < poleCount; ++i) {
                const auto& pole = poles[i];
                const math::vec2 d = p - pole.center;
                const float r2 = glm::dot(d, d) + coreRadiusSq[i];
                const float invR2 = 1.0f / r2;
                const math::vec2 swirl{-d.y, d.x};
                v += (pole.radialStrength * d + pole.circulation * swirl) * invR2;
            }
        }
        return v;
    }
};

struct OccupancyNode {
    math::vec2 position{0.0f};
    std::int32_t next = -1;
};

} // namespace

std::expected<FlowLines, PatternGenerationError>
generateFlowLines(const FlowLinesParams& p, const SeedTree& seed,
                  const PatternGenerationLimits& limits) {
    if ((p.fieldKind != FlowFieldKind::CurlNoise && p.fieldKind != FlowFieldKind::VortexDipole) ||
        !p.domain.valid() || p.seedColumns < 1u || p.seedRows < 1u ||
        static_cast<std::uint64_t>(p.seedColumns) * p.seedRows > kMaxFlowStreamlines ||
        !finiteIn(p.seedJitter, 0.0f, 1.0f) ||
        !finiteIn(p.stepLength, 1.0e-4f, 0.5f) ||
        p.maxStepsPerLine < 4u || p.maxStepsPerLine > 512u ||
        p.minSamplesPerLine < 3u || p.minSamplesPerLine > p.maxStepsPerLine + 1u ||
        !finiteIn(p.minSpeed, 1.0e-5f, 10.0f) ||
        !finiteIn(p.minSeparation, 0.0f, 1.0f) ||
        !finiteIn(p.halfWidth, 1.0e-6f, 0.25f) ||
        !finiteIn(p.endpointWidthFraction, 0.0f, 1.0f) ||
        !finiteIn(p.domainPadding, 0.0f, 0.25f) ||
        !finiteIn(p.driftVelocity.x, -10.0f, 10.0f) ||
        !finiteIn(p.driftVelocity.y, -10.0f, 10.0f)) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid flow line parameters");
    }

    const math::vec2 span = p.domain.max - p.domain.min;
    const float margin = p.halfWidth + p.domainPadding + 1.0e-4f;
    if (span.x <= 2.0f * (margin + p.stepLength) || span.y <= 2.0f * (margin + p.stepLength)) {
        return fail(PatternGenerationFailure::InvalidInput, "flow domain too small for stroke margin");
    }

    ResolvedFlowField field{};
    field.kind = p.fieldKind;
    field.driftVelocity = p.driftVelocity;
    std::uint64_t evalCostPerStep = 2u;
    if (p.fieldKind == FlowFieldKind::CurlNoise) {
        if (!finiteIn(p.noiseFrequency, 0.05f, 32.0f) ||
            p.noiseOctaves < 1u || p.noiseOctaves > 6u ||
            !finiteIn(p.curlStrength, 0.0f, 16.0f) ||
            (p.curlStrength == 0.0f && glm::length(p.driftVelocity) < p.minSpeed)) {
            return fail(PatternGenerationFailure::InvalidInput, "invalid curl flow parameters");
        }
        field.noiseFrequency = p.noiseFrequency;
        field.noiseOctaves = p.noiseOctaves;
        field.curlScale = p.curlStrength * p.noiseFrequency;
        auto rng = seed.child("flow/curl").stream();
        field.noiseSeed = static_cast<std::uint32_t>(seed.child("flow/noise-seed").key() & 0xFFFFFFFFu);
        field.phaseOffset = {rng.range(-8.0f, 8.0f), rng.range(-8.0f, 8.0f)};
        evalCostPerStep = 2u * p.noiseOctaves;
    } else {
        if (p.poleCount > kMaxFlowPoles ||
            (p.poleCount == 0u && (p.seededPoleCount < 1u || p.seededPoleCount > kMaxFlowPoles))) {
            return fail(PatternGenerationFailure::InvalidInput, "invalid vortex pole count");
        }
        if (p.poleCount > 0u) {
            field.poleCount = p.poleCount;
            for (std::uint32_t i = 0; i < p.poleCount; ++i) {
                const auto& pole = p.poles[i];
                if (!std::isfinite(pole.center.x) || !std::isfinite(pole.center.y) ||
                    !finiteIn(pole.circulation, -20.0f, 20.0f) ||
                    !finiteIn(pole.radialStrength, -20.0f, 20.0f) ||
                    !finiteIn(pole.coreRadius, 0.02f, 4.0f)) {
                    return fail(PatternGenerationFailure::InvalidInput, "invalid vortex pole");
                }
                field.poles[i] = pole;
                field.coreRadiusSq[i] = pole.coreRadius * pole.coreRadius;
            }
        } else {
            field.poleCount = p.seededPoleCount;
            auto rng = seed.child("flow/poles").stream();
            for (std::uint32_t i = 0; i < field.poleCount; ++i) {
                const float sign = (i % 2u == 0u) ? 1.0f : -1.0f;
                FlowPole pole{};
                pole.center = {
                    glm::mix(p.domain.min.x + 0.2f * span.x, p.domain.max.x - 0.2f * span.x, rng.nextFloat01()),
                    glm::mix(p.domain.min.y + 0.2f * span.y, p.domain.max.y - 0.2f * span.y, rng.nextFloat01())};
                pole.circulation = sign * rng.range(0.35f, 0.85f);
                pole.radialStrength = rng.range(-0.12f, 0.12f);
                pole.coreRadius = rng.range(0.14f, 0.26f);
                field.poles[i] = pole;
                field.coreRadiusSq[i] = pole.coreRadius * pole.coreRadius;
            }
        }
        evalCostPerStep = 2u * field.poleCount;
    }

    const std::uint64_t seedCount = static_cast<std::uint64_t>(p.seedColumns) * p.seedRows;
    const std::uint64_t maxSamplesPerLine = static_cast<std::uint64_t>(p.maxStepsPerLine) + 1u;
    const std::uint64_t maxSamples = seedCount * maxSamplesPerLine;
    if (maxSamples > kHardSampleLimit || maxSamples > limits.maxPathSamples) {
        return fail(PatternGenerationFailure::OutputLimit, "flow line sample budget exceeds limit");
    }
    const std::uint64_t maxWork = seedCount * p.maxStepsPerLine * (evalCostPerStep + 9u);
    if (maxWork > limits.maxWorkUnits) {
        return fail(PatternGenerationFailure::WorkLimit, "flow line work budget exceeds limit");
    }
    constexpr std::size_t kCellCount = static_cast<std::size_t>(kGridRes) * kGridRes;
    const std::uint64_t gridOverheadBytes =
        kCellCount * sizeof(std::int32_t) +
        (p.minSeparation > 0.0f ? maxSamples * sizeof(OccupancyNode) : 0ull) +
        maxSamplesPerLine * sizeof(math::vec2);
    const std::uint64_t pathBytes = maxSamples * sizeof(math2B::PathSample2D) +
        seedCount * sizeof(math2B::SampledPath2D);
    if (pathBytes + gridOverheadBytes > limits.maxWorkingBytes) {
        return fail(PatternGenerationFailure::ScratchLimit, "flow line working storage exceeds limit");
    }

    const math::vec2 safeMin = p.domain.min + math::vec2(margin);
    const math::vec2 safeMax = p.domain.max - math::vec2(margin);
    const math::vec2 safeSpan = safeMax - safeMin;
    const math::vec2 invSpan = math::vec2(static_cast<float>(kGridRes)) / span;

    // Flat intrusive spatial hash over accepted streamlines (zero per-bucket std::vector headers):
    std::array<std::int32_t, kCellCount> cellHead{};
    cellHead.fill(-1);
    std::vector<OccupancyNode> occupancyNodes;
    if (p.minSeparation > 0.0f) {
        occupancyNodes.reserve(static_cast<std::size_t>(maxSamples));
    }

    const auto cellCoord = [&](float v, float lo, float inv) -> std::int32_t {
        const float c = std::floor((v - lo) * inv);
        return std::clamp(static_cast<std::int32_t>(c), 0, static_cast<std::int32_t>(kGridRes) - 1);
    };
    const std::int32_t cellRadius = p.minSeparation > 0.0f
        ? static_cast<std::int32_t>(std::clamp(std::ceil(
              p.minSeparation * std::max(invSpan.x, invSpan.y)), 1.0f,
              static_cast<float>(kGridRes - 1u)))
        : 0;
    const float minSep2 = p.minSeparation * p.minSeparation;
    const std::uint32_t selfSkipSamples = p.minSeparation > 0.0f
        ? static_cast<std::uint32_t>(std::ceil(p.minSeparation / p.stepLength)) + 2u
        : 2u;

    std::vector<math::vec2> rawPoints;
    rawPoints.reserve(static_cast<std::size_t>(maxSamplesPerLine));

    bool workExhausted = false;
    const auto chargeNeighborWork = [&](std::uint64_t& workCounter) -> bool {
        if (workCounter >= limits.maxWorkUnits) {
            workExhausted = true;
            return false;
        }
        ++workCounter;
        return true;
    };
    const auto tooClose = [&](math::vec2 pos, std::uint32_t sampleIdx,
                              std::uint64_t& workCounter) -> bool {
        if (!(p.minSeparation > 0.0f)) return false;
        // 1. Check self-loop proximity against non-adjacent earlier samples on this candidate line (including start):
        if (sampleIdx > selfSkipSamples) {
            const std::uint32_t limitIdx = sampleIdx - selfSkipSamples;
            for (std::uint32_t prev = 0u; prev < limitIdx; ++prev) {
                if (!chargeNeighborWork(workCounter)) return true;
                const math::vec2 d = pos - rawPoints[prev];
                if (glm::dot(d, d) < minSep2) return true;
            }
        }
        // 2. Check spatial hash of previously accepted streamlines:
        const std::int32_t cx = cellCoord(pos.x, p.domain.min.x, invSpan.x);
        const std::int32_t cy = cellCoord(pos.y, p.domain.min.y, invSpan.y);
        const std::int32_t x0 = std::max(0, cx - cellRadius);
        const std::int32_t x1 = std::min(static_cast<std::int32_t>(kGridRes) - 1, cx + cellRadius);
        const std::int32_t y0 = std::max(0, cy - cellRadius);
        const std::int32_t y1 = std::min(static_cast<std::int32_t>(kGridRes) - 1, cy + cellRadius);
        for (std::int32_t y = y0; y <= y1; ++y) {
            const std::size_t rowBase = static_cast<std::size_t>(y) * kGridRes;
            for (std::int32_t x = x0; x <= x1; ++x) {
                if (!chargeNeighborWork(workCounter)) return true;
                for (std::int32_t idx = cellHead[rowBase + static_cast<std::size_t>(x)];
                     idx >= 0;
                     idx = occupancyNodes[static_cast<std::size_t>(idx)].next) {
                    if (!chargeNeighborWork(workCounter)) return true;
                    const math::vec2 d = pos - occupancyNodes[static_cast<std::size_t>(idx)].position;
                    if (glm::dot(d, d) < minSep2) return true;
                }
            }
        }
        return false;
    };

    const auto recordSample = [&](math::vec2 pos) {
        if (!(p.minSeparation > 0.0f)) return;
        const std::int32_t cx = cellCoord(pos.x, p.domain.min.x, invSpan.x);
        const std::int32_t cy = cellCoord(pos.y, p.domain.min.y, invSpan.y);
        const std::size_t bucket = static_cast<std::size_t>(cy) * kGridRes + static_cast<std::size_t>(cx);
        const auto nodeIdx = static_cast<std::int32_t>(occupancyNodes.size());
        occupancyNodes.push_back(OccupancyNode{pos, cellHead[bucket]});
        cellHead[bucket] = nodeIdx;
    };

    FlowLines result{};
    result.paths.reserve(static_cast<std::size_t>(seedCount));
    std::size_t totalSamples = 0u;
    std::uint64_t totalWork = 0u;

    auto seedRng = seed.child("flow/seeds").stream();

    for (std::uint32_t row = 0; row < p.seedRows; ++row) {
        for (std::uint32_t col = 0; col < p.seedColumns; ++col) {
            const std::uint32_t lineIndex = row * p.seedColumns + col;
            const float jx = 0.5f + p.seedJitter * (seedRng.nextFloat01() - 0.5f);
            const float jy = 0.5f + p.seedJitter * (seedRng.nextFloat01() - 0.5f);
            const math::vec2 start{
                safeMin.x + safeSpan.x * ((static_cast<float>(col) + jx) / static_cast<float>(p.seedColumns)),
                safeMin.y + safeSpan.y * ((static_cast<float>(row) + jy) / static_cast<float>(p.seedRows))};

            rawPoints.clear();
            const bool startBlocked = tooClose(start, 0u, totalWork);
            if (workExhausted || totalWork > limits.maxWorkUnits) {
                return fail(PatternGenerationFailure::WorkLimit, "flow line work budget exceeds limit");
            }
            if (startBlocked) continue;

            rawPoints.push_back(start);
            math::vec2 curr = start;

            for (std::uint32_t step = 0; step < p.maxStepsPerLine; ++step) {
                totalWork += evalCostPerStep;
                if (totalWork > limits.maxWorkUnits) {
                    return fail(PatternGenerationFailure::WorkLimit, "flow line work budget exceeds limit");
                }
                const math::vec2 v1 = field.velocity(curr);
                const float s1 = glm::length(v1);
                if (!std::isfinite(s1) || s1 < p.minSpeed) break;
                const math::vec2 dir1 = v1 / s1;
                const math::vec2 mid = curr + (0.5f * p.stepLength) * dir1;
                const math::vec2 v2 = field.velocity(mid);
                const float s2 = glm::length(v2);
                if (!std::isfinite(s2) || s2 < p.minSpeed) break;
                const math::vec2 dir2 = v2 / s2;
                // Reject sharp >120-degree reversals at stagnation saddles.
                if (glm::dot(dir1, dir2) < -0.5f) break;
                const math::vec2 next = curr + p.stepLength * dir2;
                if (!std::isfinite(next.x) || !std::isfinite(next.y) ||
                    next.x < safeMin.x || next.x > safeMax.x ||
                    next.y < safeMin.y || next.y > safeMax.y) {
                    break;
                }
                const auto sampleIdx = static_cast<std::uint32_t>(rawPoints.size());
                const bool blocked = tooClose(next, sampleIdx, totalWork);
                if (workExhausted || totalWork > limits.maxWorkUnits) {
                    return fail(PatternGenerationFailure::WorkLimit, "flow line work budget exceeds limit");
                }
                if (blocked) break;
                rawPoints.push_back(next);
                curr = next;
            }

            if (rawPoints.size() < p.minSamplesPerLine) continue;

            // Commit accepted streamline samples to occupancy grid (rejected short lines leave no phantom ghosts):
            for (const math::vec2& pt : rawPoints) {
                recordSample(pt);
            }

            math2B::SampledPath2D path{};
            path.domain = p.domain;
            path.id = seed.indexed("flow/path", lineIndex).key();
            path.closed = false;
            path.samples.reserve(rawPoints.size());

            const std::size_t n = rawPoints.size();
            const double invLast = 1.0 / static_cast<double>(n - 1u);
            const double taperSpan = 1.0 - static_cast<double>(p.endpointWidthFraction);
            double arc = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const double t = static_cast<double>(i) * invLast;
                const double env = static_cast<double>(p.endpointWidthFraction) +
                                   taperSpan * std::sin(kPi * t);
                const float w = static_cast<float>(static_cast<double>(p.halfWidth) * env);
                if (i > 0u) {
                    const math::vec2 d = rawPoints[i] - rawPoints[i - 1u];
                    arc += std::hypot(static_cast<double>(d.x), static_cast<double>(d.y));
                }
                path.samples.push_back(math2B::PathSample2D{
                    .position = rawPoints[i],
                    .halfWidth = w,
                    .arcLength = static_cast<float>(arc),
                });
            }
            totalSamples += path.samples.size();
            result.paths.push_back(std::move(path));
        }
    }

    if (result.paths.empty()) {
        return fail(PatternGenerationFailure::InvalidInput, "flow field produced no valid streamlines");
    }

    // Include reserved capacity, including the still-live candidate and
    // occupancy pool, rather than only the accepted elements.
    std::uint64_t actualBytes =
        result.paths.capacity() * sizeof(math2B::SampledPath2D) +
        kCellCount * sizeof(std::int32_t) +
        occupancyNodes.capacity() * sizeof(OccupancyNode) +
        rawPoints.capacity() * sizeof(math::vec2);
    for (const auto& path : result.paths)
        actualBytes += path.samples.capacity() * sizeof(math2B::PathSample2D);
    if (actualBytes > limits.maxWorkingBytes)
        return fail(PatternGenerationFailure::ScratchLimit, "flow line reserved storage exceeds limit");
    result.stats = {totalSamples, std::max<std::uint64_t>(totalWork, totalSamples), actualBytes};
    return result;
}

} // namespace mgfx::procedural2B::patterns
