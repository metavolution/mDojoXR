#include "mgfx/procedural2B/patterns/StrataContours.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <type_traits>
#include <utility>

#include "mgfx/procedural2B/math/ScalarField2D.h"

namespace mgfx::procedural2B::patterns {
namespace {

constexpr std::size_t kHardSampleLimit = 16'384u;
constexpr double kPi = std::numbers::pi_v<double>;
constexpr std::uint32_t kNoVertex = std::numeric_limits<std::uint32_t>::max();

std::unexpected<PatternGenerationError> fail(PatternGenerationFailure reason, const char* message) {
    return std::unexpected(PatternGenerationError{reason, message});
}

bool finiteIn(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

} // namespace

float StrataField::evaluateValue(math::vec2 point) const noexcept {
    const math::vec2 rel = point - center;
    math::vec2 warped = point;
    if (warpAmplitude > 0.0f) {
        const math::vec2 qw = rel * warpFrequency + warpOffset;
        const float ux = math2B::fbmValue2D(qw + math::vec2(1.7f, 9.2f), 2u, warpSeedX);
        const float vy = math2B::fbmValue2D(qw + math::vec2(8.3f, 2.8f), 2u, warpSeedY);
        warped += warpAmplitude * math::vec2(ux, vy);
    }

    const math::vec2 d = warped - center;
    const float tiltVal = glm::dot(tilt, d);
    const float r2 = glm::dot(d, d) * invRadius2;
    const float radVal = radialWeight * (r2 - 0.5f);
    const float fbmVal = fbmWeight * math2B::fbmValue2D(d * baseFrequency + baseOffset, octaves, baseSeed);
    return std::clamp((tiltVal + radVal + fbmVal) * amplitudeNorm, -1.0f, 1.0f);
}

WaveSample StrataField::evaluate(math::vec2 point) const noexcept {
    const math::vec2 rel = point - center;

    // 1. Evaluate 2D domain-warp displacement w(p) = p + A_w * (u(q_w), v(q_w))
    //    and its exact 2x2 Jacobian J_w(p) = I + A_w * f_w * [grad u; grad v].
    math::vec2 warped = point;
    math::vec2 gradWx{1.0f, 0.0f};
    math::vec2 gradWy{0.0f, 1.0f};
    if (warpAmplitude > 0.0f) {
        const math::vec2 qw = rel * warpFrequency + warpOffset;
        const math2B::ScalarSample2D u =
            math2B::fbm2D(qw + math::vec2(1.7f, 9.2f), 2u, warpSeedX);
        const math2B::ScalarSample2D v =
            math2B::fbm2D(qw + math::vec2(8.3f, 2.8f), 2u, warpSeedY);
        warped += warpAmplitude * math::vec2(u.value, v.value);
        const float wf = warpAmplitude * warpFrequency;
        gradWx += wf * u.gradient;
        gradWy += wf * v.gradient;
    }

    // 2. Evaluate base potential b(w) and its gradient grad_w b(w):
    const math::vec2 d = warped - center;
    const float tiltVal = glm::dot(tilt, d);
    const math::vec2 tiltGrad = tilt;

    const float r2 = glm::dot(d, d) * invRadius2;
    const float radVal = radialWeight * (r2 - 0.5f);
    const math::vec2 radGrad = (2.0f * radialWeight * invRadius2) * d;

    const math2B::ScalarSample2D n =
        math2B::fbm2D(d * baseFrequency + baseOffset, octaves, baseSeed);
    const float fbmVal = fbmWeight * n.value;
    const math::vec2 fbmGrad = (fbmWeight * baseFrequency) * n.gradient;

    const float rawValue = tiltVal + radVal + fbmVal;
    const math::vec2 gradW = tiltGrad + radGrad + fbmGrad;

    // 3. Chain rule: grad_p F(p) = J_w(p)^T * grad_w b(w)
    const math::vec2 gradP = gradW.x * gradWx + gradW.y * gradWy;

    return WaveSample{
        .value = std::clamp(rawValue * amplitudeNorm, -1.0f, 1.0f),
        .gradient = gradP * amplitudeNorm,
    };
}

std::expected<StrataField, PatternGenerationError>
makeStrataField(const StrataContoursParams& p, const SeedTree& seed) {
    if (!p.domain.valid() || !std::isfinite(p.center.x) || !std::isfinite(p.center.y) ||
        !finiteIn(p.tilt.x, -4.0f, 4.0f) || !finiteIn(p.tilt.y, -4.0f, 4.0f) ||
        !finiteIn(p.radialWeight, -4.0f, 4.0f) ||
        !finiteIn(p.fbmWeight, 0.0f, 4.0f) ||
        !finiteIn(p.baseFrequency, 0.1f, 16.0f) ||
        p.octaves < 1u || p.octaves > 6u ||
        !finiteIn(p.warpAmplitude, 0.0f, 2.0f) ||
        !finiteIn(p.warpFrequency, 0.1f, 16.0f)) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid strata field parameters");
    }

    const math::vec2 span = p.domain.max - p.domain.min;
    const float rNorm = std::max(0.25f, 0.5f * std::min(span.x, span.y));
    const float invRadius2 = 1.0f / (rNorm * rNorm);
    // Bound worst-case warped corner excursion around p.center so values remain smoothly in [-1, 1]:
    const float maxDx =
        std::max(std::abs(p.domain.min.x - p.center.x), std::abs(p.domain.max.x - p.center.x)) + p.warpAmplitude;
    const float maxDy =
        std::max(std::abs(p.domain.min.y - p.center.y), std::abs(p.domain.max.y - p.center.y)) + p.warpAmplitude;
    const float maxRel2 = maxDx * maxDx + maxDy * maxDy;
    const float maxRadialTerm = std::max(0.5f, std::abs(maxRel2 * invRadius2 - 0.5f));
    const float totalAmp =
        std::abs(p.tilt.x) * maxDx + std::abs(p.tilt.y) * maxDy +
        std::abs(p.radialWeight) * maxRadialTerm + p.fbmWeight * 0.85f;
    if (!(totalAmp > 1.0e-3f) || !std::isfinite(totalAmp)) {
        return fail(PatternGenerationFailure::InvalidInput, "strata field has zero amplitude");
    }

    StrataField field{};
    field.domain = p.domain;
    field.center = p.center;
    field.tilt = p.tilt;
    field.radialWeight = p.radialWeight;
    field.fbmWeight = p.fbmWeight;
    field.baseFrequency = p.baseFrequency;
    field.octaves = p.octaves;
    field.warpAmplitude = p.warpAmplitude;
    field.warpFrequency = p.warpFrequency;
    field.baseSeed = static_cast<std::uint32_t>(seed.child("strata/base-seed").key() & 0xFFFFFFFFu);
    field.warpSeedX = static_cast<std::uint32_t>(seed.child("strata/warp-x").key() & 0xFFFFFFFFu);
    field.warpSeedY = static_cast<std::uint32_t>(seed.child("strata/warp-y").key() & 0xFFFFFFFFu);

    auto rng = seed.child("strata/offsets").stream();
    field.baseOffset = {rng.range(-6.0f, 6.0f), rng.range(-6.0f, 6.0f)};
    field.warpOffset = {rng.range(-6.0f, 6.0f), rng.range(-6.0f, 6.0f)};

    field.invRadius2 = invRadius2;
    field.amplitudeNorm = 1.0f / totalAmp;

    const float highestOctaveFreq =
        p.baseFrequency * std::pow(2.0f, static_cast<float>(p.octaves - 1u));
    const float warpStretch = 1.0f + 1.5f * p.warpAmplitude * p.warpFrequency;
    field.maxCyclesPerUnit = std::max(0.25f, highestOctaveFreq * warpStretch * 0.5f);
    const float maxRelDist = std::sqrt(maxRel2);
    field.gradientBound = std::max(
        0.25f,
        (glm::length(p.tilt) + 2.0f * std::abs(p.radialWeight) * maxRelDist * invRadius2 +
         p.fbmWeight * p.baseFrequency * 2.2f) *
            warpStretch * field.amplitudeNorm);
    return field;
}

std::expected<StrataContours, PatternGenerationError>
generateStrataContours(const StrataContoursParams& p, const SeedTree& seed,
                       const PatternGenerationLimits& limits) {
    auto fieldOrErr = makeStrataField(p, seed);
    if (!fieldOrErr) return std::unexpected(std::move(fieldOrErr.error()));

    if (p.gridX < 8u || p.gridX > 128u || p.gridY < 8u || p.gridY > 128u ||
        p.levelCount < 1u || p.levelCount > kMaxStrataLevels ||
        !finiteIn(p.minLevel, -0.95f, 0.95f) || !finiteIn(p.maxLevel, -0.95f, 0.95f) ||
        p.minLevel > p.maxLevel ||
        p.minSamplesPerContour < 3u || p.minSamplesPerContour > 256u ||
        !finiteIn(p.halfWidth, 1.0e-6f, 0.2f) ||
        p.majorLineEvery < 1u || p.majorLineEvery > 32u ||
        !finiteIn(p.majorWidthScale, 1.0f, 2.5f) ||
        !finiteIn(p.endpointWidthFraction, 0.0f, 1.0f) ||
        !finiteIn(p.domainPadding, 0.0f, 0.25f)) {
        return fail(PatternGenerationFailure::InvalidInput, "invalid strata contour parameters");
    }

    const float maxHalfWidth = p.halfWidth * p.majorWidthScale;
    const float margin = maxHalfWidth + p.domainPadding + 1.0e-4f;
    const math::vec2 span = p.domain.max - p.domain.min;
    if (span.x <= 2.0f * margin + 0.05f || span.y <= 2.0f * margin + 0.05f) {
        return fail(PatternGenerationFailure::InvalidInput, "strata domain too small for contour margin");
    }

    const std::uint64_t gridVertices =
        static_cast<std::uint64_t>(p.gridX + 1u) * (p.gridY + 1u);
    const std::uint64_t gridCells = static_cast<std::uint64_t>(p.gridX) * p.gridY;
    const std::uint64_t totalEdges =
        static_cast<std::uint64_t>(p.gridX) * (p.gridY + 1u) +
        static_cast<std::uint64_t>(p.gridX + 1u) * p.gridY;

    struct ContourVertex {
        math::vec2 pos{0.0f};
        std::array<std::uint32_t, 2> neighbors{kNoVertex, kNoVertex};
        std::uint8_t degree = 0u;
    };

    // Worst-case work admission before allocating the scalar lattice:
    const std::uint64_t evalWork = gridVertices * (p.octaves + 4u) + gridCells * p.levelCount * 4u;
    if (evalWork > limits.maxWorkUnits) {
        return fail(PatternGenerationFailure::WorkLimit, "strata contour work exceeds limit");
    }
    // One vertex per grid edge per level, visited at most once; cleaning
    // cannot increase the sample count. Each retained path consumes at least
    // minSamplesPerContour samples.
    // All counts are bounded by the validated 128x128 grid and hard sample
    // ceiling, so the following products and sum fit uint64_t and size_t.
    const std::size_t edgeCapacity = static_cast<std::size_t>(totalEdges);
    const std::size_t sampleCapacity = std::min({
        limits.maxPathSamples, kHardSampleLimit,
        static_cast<std::size_t>(totalEdges * p.levelCount)});
    const std::size_t pathCapacity = sampleCapacity / p.minSamplesPerContour;
    const std::uint64_t storageEnvelope =
        gridVertices * sizeof(float) +
        static_cast<std::uint64_t>(p.gridX + p.gridY + 2u) * sizeof(float) +
        totalEdges * (2u * sizeof(std::uint32_t) + sizeof(ContourVertex) +
                      sizeof(std::uint8_t) + 2u * sizeof(math::vec2)) +
        static_cast<std::uint64_t>(pathCapacity) * sizeof(math2B::SampledPath2D) +
        static_cast<std::uint64_t>(sampleCapacity) * sizeof(math2B::PathSample2D);
    if (storageEnvelope > limits.maxWorkingBytes) {
        return fail(PatternGenerationFailure::ScratchLimit, "strata contour lattice exceeds working bytes");
    }

    // Vectors are reserved once, before writing their contents, so the normal
    // construction path has no old/new payload overlap. Account actual
    // capacities as well: reserve is permitted to grant more than requested.
    // Such implementation-selected excess cannot be bounded before reserve;
    // reject it immediately if it takes the live payload above the limit.
    std::uint64_t liveBytes = 0u;
    const auto reserveStorage = [&](auto& buffer, std::size_t count) -> bool {
        using Element = typename std::decay_t<decltype(buffer)>::value_type;
        if (count <= buffer.capacity()) return true;
        if (count > (limits.maxWorkingBytes - liveBytes) / sizeof(Element)) return false;
        buffer.reserve(count);
        const std::uint64_t capacity = buffer.capacity();
        if (capacity > (limits.maxWorkingBytes - liveBytes) / sizeof(Element)) return false;
        liveBytes += capacity * sizeof(Element);
        return true;
    };
    static_assert(std::is_nothrow_move_constructible_v<math2B::SampledPath2D>);

    const StrataField& field = *fieldOrErr;
    const math::vec2 safeMin = p.domain.min + math::vec2(margin);
    const math::vec2 safeMax = p.domain.max - math::vec2(margin);

    const std::uint32_t stride = p.gridX + 1u;
    std::vector<float> xCoords;
    std::vector<float> yCoords;
    std::vector<float> values;
    std::vector<std::uint32_t> edgeToVertex;
    std::vector<std::uint32_t> edgeStamp;
    std::vector<ContourVertex> verts;
    std::vector<std::uint8_t> visited;
    std::vector<math::vec2> chain;
    std::vector<math::vec2> clean;
    StrataContours result{};
    if (!reserveStorage(xCoords, p.gridX + 1u) ||
        !reserveStorage(yCoords, p.gridY + 1u) ||
        !reserveStorage(values, static_cast<std::size_t>(gridVertices)) ||
        !reserveStorage(edgeToVertex, edgeCapacity) ||
        !reserveStorage(edgeStamp, edgeCapacity) ||
        !reserveStorage(verts, edgeCapacity) ||
        !reserveStorage(visited, edgeCapacity) ||
        !reserveStorage(chain, edgeCapacity) ||
        !reserveStorage(clean, edgeCapacity) ||
        !reserveStorage(result.paths, pathCapacity)) {
        return fail(PatternGenerationFailure::ScratchLimit, "strata contour lattice exceeds working bytes");
    }
    xCoords.resize(p.gridX + 1u);
    yCoords.resize(p.gridY + 1u);
    for (std::uint32_t ix = 0; ix <= p.gridX; ++ix) {
        const float tx = static_cast<float>(ix) / static_cast<float>(p.gridX);
        xCoords[ix] = glm::mix(safeMin.x, safeMax.x, tx);
    }
    for (std::uint32_t iy = 0; iy <= p.gridY; ++iy) {
        const float ty = static_cast<float>(iy) / static_cast<float>(p.gridY);
        yCoords[iy] = glm::mix(safeMin.y, safeMax.y, ty);
    }

    values.resize(static_cast<std::size_t>(gridVertices));
    for (std::uint32_t iy = 0; iy <= p.gridY; ++iy) {
        const float y = yCoords[iy];
        const std::size_t rowOffset = static_cast<std::size_t>(iy) * stride;
        for (std::uint32_t ix = 0; ix <= p.gridX; ++ix) {
            values[rowOffset + ix] = field.evaluateValue({xCoords[ix], y});
        }
    }

    const std::uint32_t horizEdgeCount = p.gridX * (p.gridY + 1u);
    edgeToVertex.assign(edgeCapacity, kNoVertex);
    edgeStamp.assign(edgeCapacity, 0u);

    result.field = field;
    std::size_t totalEmittedSamples = 0u;

    for (std::uint32_t levelIdx = 0; levelIdx < p.levelCount; ++levelIdx) {
        const std::uint32_t stamp = levelIdx + 1u;
        const float level = (p.levelCount == 1u)
            ? 0.5f * (p.minLevel + p.maxLevel)
            : glm::mix(p.minLevel, p.maxLevel,
                       static_cast<float>(levelIdx) / static_cast<float>(p.levelCount - 1u));
        const float levelHalfWidth =
            (levelIdx % p.majorLineEvery == 0u) ? (p.halfWidth * p.majorWidthScale) : p.halfWidth;

        verts.clear();

        const auto getEdgeVertex = [&](std::uint32_t edgeId, std::size_t ia, std::size_t ib) -> std::uint32_t {
            if (edgeStamp[edgeId] == stamp) return edgeToVertex[edgeId];
            const float va = values[ia];
            const float vb = values[ib];
            const float denom = vb - va;
            const float t = (std::abs(denom) > 1.0e-6f)
                ? std::clamp((level - va) / denom, 0.0f, 1.0f)
                : 0.5f;
            const math::vec2 posA{xCoords[ia % stride], yCoords[ia / stride]};
            const math::vec2 posB{xCoords[ib % stride], yCoords[ib / stride]};
            const math::vec2 pos = glm::mix(posA, posB, t);
            const auto vIdx = static_cast<std::uint32_t>(verts.size());
            verts.push_back(ContourVertex{pos, {kNoVertex, kNoVertex}, 0u});
            edgeStamp[edgeId] = stamp;
            edgeToVertex[edgeId] = vIdx;
            return vIdx;
        };

        const auto connectVertices = [&](std::uint32_t u, std::uint32_t v) {
            if (u == v) return;
            if (verts[u].degree < 2u && verts[v].degree < 2u) {
                verts[u].neighbors[verts[u].degree++] = v;
                verts[v].neighbors[verts[v].degree++] = u;
            }
        };

        for (std::uint32_t iy = 0; iy < p.gridY; ++iy) {
            for (std::uint32_t ix = 0; ix < p.gridX; ++ix) {
                const std::size_t i00 = static_cast<std::size_t>(iy) * stride + ix;
                const std::size_t i10 = i00 + 1u;
                const std::size_t i01 = i00 + stride;
                const std::size_t i11 = i01 + 1u;

                const float v00 = values[i00];
                const float v10 = values[i10];
                const float v11 = values[i11];
                const float v01 = values[i01];

                std::uint32_t mask = 0u;
                if (v00 >= level) mask |= 1u;
                if (v10 >= level) mask |= 2u;
                if (v11 >= level) mask |= 4u;
                if (v01 >= level) mask |= 8u;
                if (mask == 0u || mask == 15u) continue;

                const std::uint32_t eBottom = iy * p.gridX + ix;
                const std::uint32_t eRight = horizEdgeCount + iy * stride + (ix + 1u);
                const std::uint32_t eTop = (iy + 1u) * p.gridX + ix;
                const std::uint32_t eLeft = horizEdgeCount + iy * stride + ix;

                switch (mask) {
                case 1u:
                case 14u:
                    connectVertices(getEdgeVertex(eLeft, i00, i01), getEdgeVertex(eBottom, i00, i10));
                    break;
                case 2u:
                case 13u:
                    connectVertices(getEdgeVertex(eBottom, i00, i10), getEdgeVertex(eRight, i10, i11));
                    break;
                case 3u:
                case 12u:
                    connectVertices(getEdgeVertex(eLeft, i00, i01), getEdgeVertex(eRight, i10, i11));
                    break;
                case 4u:
                case 11u:
                    connectVertices(getEdgeVertex(eRight, i10, i11), getEdgeVertex(eTop, i01, i11));
                    break;
                case 6u:
                case 9u:
                    connectVertices(getEdgeVertex(eBottom, i00, i10), getEdgeVertex(eTop, i01, i11));
                    break;
                case 7u:
                case 8u:
                    connectVertices(getEdgeVertex(eLeft, i00, i01), getEdgeVertex(eTop, i01, i11));
                    break;
                case 5u: {
                    const float centerVal = 0.25f * (v00 + v10 + v11 + v01);
                    const std::uint32_t vB = getEdgeVertex(eBottom, i00, i10);
                    const std::uint32_t vR = getEdgeVertex(eRight, i10, i11);
                    const std::uint32_t vT = getEdgeVertex(eTop, i01, i11);
                    const std::uint32_t vL = getEdgeVertex(eLeft, i00, i01);
                    if (centerVal >= level) {
                        connectVertices(vL, vT);
                        connectVertices(vB, vR);
                    } else {
                        connectVertices(vL, vB);
                        connectVertices(vR, vT);
                    }
                    break;
                }
                case 10u: {
                    const float centerVal = 0.25f * (v00 + v10 + v11 + v01);
                    const std::uint32_t vB = getEdgeVertex(eBottom, i00, i10);
                    const std::uint32_t vR = getEdgeVertex(eRight, i10, i11);
                    const std::uint32_t vT = getEdgeVertex(eTop, i01, i11);
                    const std::uint32_t vL = getEdgeVertex(eLeft, i00, i01);
                    if (centerVal >= level) {
                        connectVertices(vL, vB);
                        connectVertices(vR, vT);
                    } else {
                        connectVertices(vL, vT);
                        connectVertices(vB, vR);
                    }
                    break;
                }
                default:
                    break;
                }
            }
        }

        if (verts.empty()) continue;

        visited.assign(verts.size(), 0u);

        enum class EmitResult { Ok, OutputLimit, ScratchLimit };
        const auto emitChain = [&](bool closedLoop, std::uint32_t contourOrdinal) -> EmitResult {
            // Deduplicate near-coincident points from corner crossings.
            clean.clear();
            for (const auto& pt : chain) {
                if (clean.empty()) {
                    clean.push_back(pt);
                } else {
                    const math::vec2 d = pt - clean.back();
                    if (glm::dot(d, d) > 1.0e-8f) clean.push_back(pt);
                }
            }
            if (closedLoop && clean.size() >= 2u) {
                const math::vec2 d = clean.front() - clean.back();
                if (glm::dot(d, d) <= 1.0e-8f) clean.pop_back();
            }
            if (clean.size() < p.minSamplesPerContour) return EmitResult::Ok;
            if (totalEmittedSamples + clean.size() > limits.maxPathSamples ||
                totalEmittedSamples + clean.size() > kHardSampleLimit) {
                return EmitResult::OutputLimit;
            }

            math2B::SampledPath2D path{};
            path.domain = p.domain;
            path.id = seed.indexed("strata/level", levelIdx)
                          .indexed("contour", contourOrdinal)
                          .key();
            path.closed = closedLoop;
            if (!reserveStorage(path.samples, clean.size())) return EmitResult::ScratchLimit;

            const std::size_t n = clean.size();
            const double invLast = 1.0 / static_cast<double>(n - 1u);
            const double taperSpan = 1.0 - static_cast<double>(p.endpointWidthFraction);
            double arc = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                float w = levelHalfWidth;
                if (!closedLoop) {
                    const double t = static_cast<double>(i) * invLast;
                    const double env = static_cast<double>(p.endpointWidthFraction) +
                                       taperSpan * std::sin(kPi * t);
                    w = static_cast<float>(static_cast<double>(levelHalfWidth) * env);
                }
                if (i > 0u) {
                    const math::vec2 d = clean[i] - clean[i - 1u];
                    arc += std::hypot(static_cast<double>(d.x), static_cast<double>(d.y));
                }
                path.samples.push_back(math2B::PathSample2D{
                    .position = clean[i],
                    .halfWidth = w,
                    .arcLength = static_cast<float>(arc),
                });
            }
            totalEmittedSamples += path.samples.size();
            result.paths.push_back(std::move(path));
            return EmitResult::Ok;
        };

        std::uint32_t contourOrdinal = 0u;
        // Pass A: walk open contours starting at degree-1 boundary endpoints.
        for (std::uint32_t start = 0; start < verts.size(); ++start) {
            if (visited[start] || verts[start].degree != 1u) continue;
            chain.clear();
            std::uint32_t curr = start;
            std::uint32_t prev = kNoVertex;
            while (curr != kNoVertex && !visited[curr]) {
                visited[curr] = 1u;
                chain.push_back(verts[curr].pos);
                std::uint32_t next = kNoVertex;
                for (std::uint8_t k = 0; k < verts[curr].degree; ++k) {
                    const std::uint32_t nb = verts[curr].neighbors[k];
                    if (nb != prev && !visited[nb]) {
                        next = nb;
                        break;
                    }
                }
                prev = curr;
                curr = next;
            }
            const auto emitted = emitChain(false, contourOrdinal++);
            if (emitted == EmitResult::OutputLimit) {
                return fail(PatternGenerationFailure::OutputLimit, "strata contour sample limit exceeded");
            }
            if (emitted == EmitResult::ScratchLimit)
                return fail(PatternGenerationFailure::ScratchLimit, "strata contour working storage exceeded limit");
        }

        // Pass B: walk remaining unvisited degree-2 closed contour loops.
        for (std::uint32_t start = 0; start < verts.size(); ++start) {
            if (visited[start] || verts[start].degree < 2u) continue;
            chain.clear();
            std::uint32_t curr = start;
            std::uint32_t prev = kNoVertex;
            while (curr != kNoVertex && !visited[curr]) {
                visited[curr] = 1u;
                chain.push_back(verts[curr].pos);
                std::uint32_t next = kNoVertex;
                for (std::uint8_t k = 0; k < verts[curr].degree; ++k) {
                    const std::uint32_t nb = verts[curr].neighbors[k];
                    if (nb != prev && !visited[nb]) {
                        next = nb;
                        break;
                    }
                }
                prev = curr;
                curr = next;
            }
            const auto emitted = emitChain(true, contourOrdinal++);
            if (emitted == EmitResult::OutputLimit) {
                return fail(PatternGenerationFailure::OutputLimit, "strata contour sample limit exceeded");
            }
            if (emitted == EmitResult::ScratchLimit)
                return fail(PatternGenerationFailure::ScratchLimit, "strata contour working storage exceeded limit");
        }
    }

    if (result.paths.empty()) {
        return fail(PatternGenerationFailure::InvalidInput, "strata field produced no iso-contours in range");
    }

    result.stats = {
        totalEmittedSamples,
        evalWork + totalEmittedSamples,
        liveBytes,
    };
    return result;
}

} // namespace mgfx::procedural2B::patterns
