#include "mgfx/procedural2B/geometry/TubeSweeper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mgfx/procedural2B/core/SceneCompiler.h"

namespace mgfx::procedural2B::geometry {
namespace {

bool strictSweep(const TubeSweepParams& params) {
    return params.admissionCompiler && params.admissionCompiler->admissionPolicy().strict;
}

void validateSweepInput(const TubeSweepParams& p, float arcStart, float arcEnd) {
    if (!strictSweep(p)) return;
    const auto finite = [](float v) { return std::isfinite(v); };
    if (p.radialSegments < 3u || p.radialSegments > 64u ||
        p.splineSubdivisions < 1u || p.splineSubdivisions > 32u ||
        !finite(p.maxChordError) || p.maxChordError < 0 ||
        !finite(p.radiusScale) || p.radiusScale <= 0 ||
        !finite(p.minRadius) || p.minRadius <= 0 ||
        !finite(p.rootFlareScale) || p.rootFlareScale < 0 ||
        !finite(p.rootFlareFalloff) || p.rootFlareFalloff < 0 ||
        !finite(p.fluteAmplitude) || p.fluteAmplitude < 0 || p.fluteAmplitude > 1 ||
        !finite(p.bambooInternodeLength) || p.bambooInternodeLength < 0 ||
        !finite(p.bambooNodeRidgeScale) || p.bambooNodeRidgeScale < 0 ||
        !finite(p.uvCircumferenceRepeats) || !finite(p.uvLengthPerMeter) ||
        !finite(arcStart) || !finite(arcEnd) ||
        !finite(p.baseVertexColor.x) || !finite(p.baseVertexColor.y) ||
        !finite(p.baseVertexColor.z) || !finite(p.baseVertexColor.w))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid strict tube sweep parameters");
}

std::size_t checkedAdd(std::size_t a, std::size_t b) {
    if (b > std::numeric_limits<std::size_t>::max() - a)
        throw std::length_error("swept tube count overflow");
    return a + b;
}
std::size_t checkedMultiply(std::size_t a, std::size_t b) {
    if (b && a > std::numeric_limits<std::size_t>::max() / b)
        throw std::length_error("swept tube count overflow");
    return a * b;
}

void checkSweepCapacity(const scene::MeshData& dst, std::size_t rings,
                        const TubeSweepParams& params) {
    if (rings < 2u) return;
    const auto radial = static_cast<std::size_t>(std::clamp(params.radialSegments, 3u, 64u));
    const std::size_t caps = static_cast<std::size_t>(params.capStart) +
                             static_cast<std::size_t>(params.capEnd);
    const auto vertices = checkedAdd(dst.vertices.size(),
        checkedAdd(checkedMultiply(rings, radial + 1u), caps));
    const auto indices = checkedAdd(dst.indices.size(),
        checkedAdd(checkedMultiply(checkedMultiply(rings - 1u, radial), 6u),
                   checkedMultiply(checkedMultiply(caps, radial), 3u)));
    if (rings > std::numeric_limits<std::uint32_t>::max() ||
        vertices > std::numeric_limits<std::uint32_t>::max() ||
        indices > std::numeric_limits<std::uint32_t>::max() ||
        vertices > dst.vertices.max_size() || indices > dst.indices.max_size())
        throw std::length_error("swept tube exceeds mesh index or allocation limits");
    if (params.admissionCompiler) params.admissionCompiler->checkMeshCapacity(vertices, indices);
}

// Admission is for vector payload, including the old buffer while reserve
// constructs its replacement. std::vector may grant more than requested; check
// its reported capacity immediately, but allocator overhead/over-grant cannot
// be bounded before allocation by this public std::vector-based interface.
void reserveSweepStorage(scene::MeshData& dst, std::size_t needVertices,
                         std::size_t needIndices, const TubeSweepParams& params) {
    const auto grown = [](std::size_t need, std::size_t current, std::size_t ceiling) {
        if (need <= current) return current;
        const auto doubled = current > ceiling / 2u ? ceiling : current * 2u;
        return std::max(need, doubled);
    };
    std::size_t vertexCeiling = std::min<std::size_t>(
        dst.vertices.max_size(), std::numeric_limits<std::uint32_t>::max());
    std::size_t indexCeiling = std::min<std::size_t>(
        dst.indices.max_size(), std::numeric_limits<std::uint32_t>::max());
    std::size_t byteAllowance = std::numeric_limits<std::size_t>::max();
    const bool strict = strictSweep(params);
    if (strict) {
        const auto& policy = params.admissionCompiler->admissionPolicy();
        const auto& used = params.admissionCompiler->constructionCost();
        if (used.vertices > policy.maxVertices ||
            used.uniqueTriangles > policy.maxUniqueTriangles ||
            used.geometryBytes > policy.maxGeometryBytes)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                "swept tube compiler allowance exhausted");
        vertexCeiling = std::min(vertexCeiling, policy.maxVertices - used.vertices);
        const auto triangles = policy.maxUniqueTriangles - used.uniqueTriangles;
        // Saturate before multiplying: the mesh's index limit may be smaller.
        if (triangles <= indexCeiling / 3u)
            indexCeiling = triangles * 3u;
        byteAllowance = policy.maxGeometryBytes - used.geometryBytes;
    } else if (params.admissionCompiler) {
        // Legacy compiler-backed sweeps use policy counts only as spare-growth
        // hints. Needed sizes remain admissible even above those hints.
        const auto& policy = params.admissionCompiler->admissionPolicy();
        vertexCeiling = std::min(vertexCeiling, policy.maxVertices);
        if (policy.maxUniqueTriangles <= indexCeiling / 3u)
            indexCeiling = policy.maxUniqueTriangles * 3u;
    }
    const auto capacitiesFit = [&](std::size_t vertices, std::size_t indices) {
        if (vertices > vertexCeiling || indices > indexCeiling) return false;
        if (vertices > byteAllowance / sizeof(scene::Vertex)) return false;
        const auto remaining = byteAllowance - vertices * sizeof(scene::Vertex);
        return indices <= remaining / sizeof(std::uint32_t);
    };
    if (strict && !capacitiesFit(dst.vertices.capacity(), dst.indices.capacity()))
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
            "existing swept mesh capacity exceeds allowance");

    auto targetVertices = grown(needVertices, dst.vertices.capacity(), vertexCeiling);
    auto targetIndices = grown(needIndices, dst.indices.capacity(), indexCeiling);
    bool indicesFirst = false;
    const auto orderFits = [&](std::size_t vertices, std::size_t indices, bool indexFirst) {
        if (!capacitiesFit(vertices, indices)) return false;
        const auto oldVertexBytes = checkedMultiply(dst.vertices.capacity(), sizeof(scene::Vertex));
        const auto oldIndexBytes = checkedMultiply(dst.indices.capacity(), sizeof(std::uint32_t));
        const auto vertexBytes = checkedMultiply(vertices, sizeof(scene::Vertex));
        const auto indexBytes = checkedMultiply(indices, sizeof(std::uint32_t));
        const auto fitsThree = [&](std::size_t a, std::size_t b, std::size_t c) {
            return a <= byteAllowance && b <= byteAllowance - a &&
                   c <= byteAllowance - a - b;
        };
        const bool growVertices = vertices > dst.vertices.capacity();
        const bool growIndices = indices > dst.indices.capacity();
        if (indexFirst) {
            return (!growIndices || fitsThree(oldVertexBytes, oldIndexBytes, indexBytes)) &&
                   (!growVertices || fitsThree(oldVertexBytes, indexBytes, vertexBytes));
        }
        return (!growVertices || fitsThree(oldVertexBytes, oldIndexBytes, vertexBytes)) &&
               (!growIndices || fitsThree(vertexBytes, oldIndexBytes, indexBytes));
    };
    if (strict) {
        if (!orderFits(targetVertices, targetIndices, false)) {
            if (orderFits(targetVertices, targetIndices, true)) {
                indicesFirst = true;
            } else {
                // Retain geometric growth when it fits; exact-needed growth is
                // preferable to rejecting a mesh solely for spare capacity.
                targetVertices = std::max(needVertices, dst.vertices.capacity());
                targetIndices = std::max(needIndices, dst.indices.capacity());
                if (!orderFits(targetVertices, targetIndices, false)) {
                    if (!orderFits(targetVertices, targetIndices, true))
                        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                            "swept tube reservation peak exceeds allowance");
                    indicesFirst = true;
                }
            }
        }
    }
    const auto reserve = [&](bool vertices) {
        const auto current = vertices ? dst.vertices.capacity() : dst.indices.capacity();
        const auto target = vertices ? targetVertices : targetIndices;
        if (target <= current) return;
        if (strict) {
            // Recheck using actual capacities after the preceding reservation.
            const auto currentBytes = checkedAdd(
                checkedMultiply(dst.vertices.capacity(), sizeof(scene::Vertex)),
                checkedMultiply(dst.indices.capacity(), sizeof(std::uint32_t)));
            const auto newBytes = checkedMultiply(target,
                vertices ? sizeof(scene::Vertex) : sizeof(std::uint32_t));
            if (currentBytes > byteAllowance || newBytes > byteAllowance - currentBytes)
                throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                    "swept tube reservation peak exceeds allowance");
        }
        if (vertices) dst.vertices.reserve(target);
        else dst.indices.reserve(target);
        if (strict && !capacitiesFit(dst.vertices.capacity(), dst.indices.capacity()))
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                "swept tube allocated capacity exceeds allowance");
    };
    reserve(!indicesFirst);
    reserve(indicesFirst);
}

} // namespace

void appendSweptSpline(
    scene::MeshData& dst,
    const math2B::ParallelTransportSpline& spline,
    const TubeSweepParams& params,
    float normalizedArcStart,
    float normalizedArcEnd) {
    validateSweepInput(params, normalizedArcStart, normalizedArcEnd);
    const auto& originalSamples = spline.samples();
    if (originalSamples.size() < 2u) return;
    if (strictSweep(params) || params.sampleBambooNodes) {
        const auto finiteVector = [](const math::vec3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        float previousArc = -1.0f;
        for (const auto& frame : originalSamples) {
            if (!finiteVector(frame.position) || !finiteVector(frame.tangent) ||
                !finiteVector(frame.normal) || !finiteVector(frame.binormal) ||
                !std::isfinite(frame.radius) || frame.radius < 0 ||
                !std::isfinite(frame.arcLength) || frame.arcLength < previousArc ||
                !std::isfinite(frame.normalizedArcLength) || frame.normalizedArcLength < 0 ||
                frame.normalizedArcLength > 1 ||
                std::abs(glm::dot(frame.tangent, frame.tangent) - 1.0f) > 0.002f ||
                std::abs(glm::dot(frame.normal, frame.normal) - 1.0f) > 0.002f ||
                std::abs(glm::dot(frame.binormal, frame.binormal) - 1.0f) > 0.002f ||
                std::abs(glm::dot(frame.tangent, frame.normal)) > 0.002f ||
                std::abs(glm::dot(frame.tangent, frame.binormal)) > 0.002f ||
                std::abs(glm::dot(frame.normal, frame.binormal)) > 0.002f)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput,
                    "non-finite or non-orthonormal strict tube frame");
            previousArc = frame.arcLength;
        }
    }

    // Centerline chord-error sampling alone can place no rings at a narrow
    // radius feature on an otherwise straight segment. Add each bamboo node
    // peak and Gaussian shoulders in arc length, while retaining every
    // original frame. Interpolation follows the already-bounded polyline; it
    // does not claim a more accurate underlying curve or exact arc length.
    std::vector<math2B::BishopFrameSample> axialSamples;
    if (params.sampleBambooNodes) {
        if (!std::isfinite(params.bambooInternodeLength) || params.bambooInternodeLength <= 1.0e-3f ||
            params.maxAxialSamples < 2u || params.maxAxialSamples > 65536u ||
            !std::isfinite(spline.totalLength()) || spline.totalLength() <= 1.0e-7f)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid bamboo axial sampling limits");
        const double length = spline.totalLength();
        const double spacing = params.bambooInternodeLength;
        constexpr double shoulder = 0.018708286933869708; // sqrt(0.00035), the Gaussian e^-1 width
        // A node just beyond the endpoint can still have visible shoulders.
        const double count = std::floor((length + 2.0 * shoulder) / spacing) + 1.0;
        // Establish a bounded upper bound before any auxiliary allocation or
        // sweep mesh reservation. Some node samples coincide with endpoints;
        // the estimate intentionally includes those duplicates.
        if (!std::isfinite(count) || count > static_cast<double>(params.maxAxialSamples / 5u) ||
            originalSamples.size() > params.maxAxialSamples - static_cast<std::size_t>(count) * 5u)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "bamboo axial sample allowance exhausted");
        const auto nodeCount = static_cast<std::size_t>(count);
        const auto upperRings = originalSamples.size() + nodeCount * 5u;
        checkSweepCapacity(dst, upperRings, params);
        std::vector<float> distances;
        distances.reserve(upperRings);
        for (const auto& frame : originalSamples) distances.push_back(frame.arcLength);
        for (std::size_t node = 0; node < nodeCount; ++node) {
            const double center = static_cast<double>(node) * spacing;
            for (const double offset : {-2.0 * shoulder, -shoulder, 0.0, shoulder, 2.0 * shoulder}) {
                const double s = center + offset;
                if (s > 0.0 && s < length) distances.push_back(static_cast<float>(s));
            }
        }
        std::sort(distances.begin(), distances.end());
        // Coalesce exactly coincident binary32 distances, keeping both true
        // endpoints and every distinct peak even on very short spans.
        distances.erase(std::unique(distances.begin(), distances.end()), distances.end());
        axialSamples.reserve(distances.size());
        for (const float distance : distances)
            axialSamples.push_back(spline.sampleNormalized(distance / spline.totalLength()));
    }
    const auto& samples = axialSamples.empty() ? originalSamples : axialSamples;
    checkSweepCapacity(dst, samples.size(), params);

    const std::uint32_t radSegs = std::clamp(params.radialSegments, 3u, 64u);
    const std::uint32_t ringStride = radSegs + 1u; // seam vertex for clean wraparound U
    const auto ringCount = static_cast<std::uint32_t>(samples.size());
    const auto baseVertex = static_cast<std::uint32_t>(dst.vertices.size());

    const std::size_t caps = static_cast<std::size_t>(params.capStart) + static_cast<std::size_t>(params.capEnd);
    const std::size_t needVerts = dst.vertices.size() + samples.size() * ringStride + caps;
    const std::size_t needIndices =
        dst.indices.size() + (samples.size() - 1u) * radSegs * 6u + caps * radSegs * 3u;
    reserveSweepStorage(dst, needVerts, needIndices, params);

    // Every axial ring uses the same radial angles. Keep their exact formulas
    // and strict seam convention, but evaluate direction trigonometry once per column.
    const bool rootFlare = params.rootFlareScale > 0.0f;
    const bool bambooRidges = params.bambooInternodeLength > 1.0e-3f;
    struct RadialSample {
        float uFrac;
        float fluteLobe;
        float cosine;
        float sine;
    };
    std::array<RadialSample, 65> radialSamples; // clamped 64 segments plus seam
    for (std::uint32_t j = 0; j <= radSegs; ++j) {
        const float uFrac = static_cast<float>(j) / static_cast<float>(radSegs);
        const float theta = uFrac * 2.0f * std::numbers::pi_v<float>;
        // Duplicate the actual first direction: sin(2*pi) leaves a small crack.
        const bool closeSeam = strictSweep(params) && j == radSegs;
        float lobe = 1.0f;
        if (rootFlare && params.fluteLobeCount >= 2u && params.fluteAmplitude > 0.0f) {
            lobe += params.fluteAmplitude *
                    std::cos(static_cast<float>(params.fluteLobeCount) * (closeSeam ? 0.0f : theta));
        }
        radialSamples[j] = {uFrac, lobe,
            closeSeam ? 1.0f : std::cos(theta),
            closeSeam ? 0.0f : std::sin(theta)};
    }

    for (std::uint32_t r = 0; r < ringCount; ++r) {
        const auto& frame = samples[r];
        const float sGlobalNorm = glm::mix(normalizedArcStart, normalizedArcEnd, frame.normalizedArcLength);
        const float vCoord = params.stampNormalizedArcLengthInUvY
            ? sGlobalNorm
            : (frame.arcLength * params.uvLengthPerMeter);

        // Axial envelopes are constant around a ring; only the cached flute
        // lobe varies by column. Retain the original multiplication order below.
        const float flareEnv = rootFlare ? std::exp(-sGlobalNorm * params.rootFlareFalloff) : 0.0f;
        float bambooScale = 1.0f;
        if (bambooRidges) {
            const float phase = frame.arcLength / params.bambooInternodeLength;
            const float distToNode = std::abs(phase - std::round(phase)) * params.bambooInternodeLength;
            const float nodeProfile = std::exp(-(distToNode * distToNode) / (0.00035f));
            bambooScale = 1.0f + params.bambooNodeRidgeScale * nodeProfile;
        }

        for (std::uint32_t j = 0; j <= radSegs; ++j) {
            const auto& radial = radialSamples[j];
            const float c = radial.cosine;
            const float sn = radial.sine;

            const math::vec3 rawRadial = frame.normal * c + frame.binormal * sn;
            const math::vec3 radialDir = (glm::dot(rawRadial, rawRadial) > 1.0e-8f)
                ? glm::normalize(rawRadial)
                : math::vec3(0.0f, 1.0f, 0.0f);
            math::vec3 rawCircum = -frame.normal * sn + frame.binormal * c;
            rawCircum -= radialDir * glm::dot(rawCircum, radialDir);
            if (glm::dot(rawCircum, rawCircum) <= 1.0e-8f) {
                const math::vec3 fallback = (std::abs(radialDir.y) < 0.9f)
                    ? math::vec3(0.0f, 1.0f, 0.0f)
                    : math::vec3(1.0f, 0.0f, 0.0f);
                rawCircum = glm::cross(fallback, radialDir);
            }
            const math::vec3 circumTangent = glm::normalize(rawCircum);
            float radiusScale = params.radiusScale;
            if (rootFlare) radiusScale *= (1.0f + params.rootFlareScale * flareEnv * radial.fluteLobe);
            if (bambooRidges) radiusScale *= bambooScale;
            const float radius = std::max(
                params.minRadius,
                frame.radius * radiusScale);

            scene::Vertex vert{};
            vert.position = frame.position + radialDir * radius;
            vert.normal = radialDir;
            vert.uv = {radial.uFrac * params.uvCircumferenceRepeats, vCoord};
            vert.color = params.baseVertexColor;
            vert.tangent = {circumTangent.x, circumTangent.y, circumTangent.z, 1.0f};
            dst.vertices.push_back(vert);
        }
    }

    if (strictSweep(params)) {
        // Derive shading frames from the realized surface, including taper,
        // root flare and sampled bamboo ridges. A radial-only normal describes
        // a constant-radius cylinder and gives incorrect highlights on these
        // shapes. The existing finite radial frame remains the degenerate
        // fallback; this does not weld junctions or certify self-intersections.
        for (std::uint32_t r = 0; r < ringCount; ++r) {
            const auto previous = r == 0u ? r : r - 1u;
            const auto next = r + 1u == ringCount ? r : r + 1u;
            for (std::uint32_t j = 0; j <= radSegs; ++j) {
                const auto column = j == radSegs ? 0u : j;
                const auto left = column == 0u ? radSegs - 1u : column - 1u;
                const auto right = column + 1u == radSegs ? 0u : column + 1u;
                auto& vertex = dst.vertices[baseVertex + r * ringStride + j];
                const glm::dvec3 along = glm::dvec3(dst.vertices[baseVertex + next * ringStride + column].position) -
                    glm::dvec3(dst.vertices[baseVertex + previous * ringStride + column].position);
                const glm::dvec3 around = glm::dvec3(dst.vertices[baseVertex + r * ringStride + right].position) -
                    glm::dvec3(dst.vertices[baseVertex + r * ringStride + left].position);
                const auto normal = glm::cross(around, along);
                const double length = glm::length(normal);
                if (std::isfinite(length) && length > 1.0e-15) {
                    vertex.normal = math::vec3(normal / length);
                    const auto tangent = around - glm::dvec3(vertex.normal) *
                        glm::dot(glm::dvec3(vertex.normal), around);
                    const double tangentLength = glm::length(tangent);
                    if (std::isfinite(tangentLength) && tangentLength > 1.0e-15) {
                        const math::vec3 t(tangent / tangentLength);
                        vertex.tangent = {t.x, t.y, t.z, 1.0f};
                    }
                }
            }
        }
    }

    // Emit CCW side quads:
    // Note: in ParallelTransportSpline, binormal = cross(tangent, normal), so (normal, binormal, tangent) is right-handed!
    // On the cylinder p(theta, s) = c(s) + R * (normal cos theta + binormal sin theta):
    //   dp/dtheta = R * (-normal sin theta + binormal cos theta) = R * circumTangent
    //   dp/ds     = tangent
    //   cross(dp/dtheta, dp/ds) = R * cross(circumTangent, tangent):
    //     at theta=0: circumTangent = binormal = cross(tangent, normal)
    //     cross(binormal, tangent) = normal = outward radialDir!
    // Therefore CCW triangle (v00 -> v01(theta+) -> v11(s+)) has outward normal +radialDir!
    for (std::uint32_t r = 0; r + 1u < ringCount; ++r) {
        const std::uint32_t row0 = baseVertex + r * ringStride;
        const std::uint32_t row1 = baseVertex + (r + 1u) * ringStride;
        for (std::uint32_t j = 0; j < radSegs; ++j) {
            const std::uint32_t i00 = row0 + j;
            const std::uint32_t i01 = row0 + j + 1u;
            const std::uint32_t i10 = row1 + j;
            const std::uint32_t i11 = row1 + j + 1u;

            dst.indices.push_back(i00);
            dst.indices.push_back(i01);
            dst.indices.push_back(i11);

            dst.indices.push_back(i00);
            dst.indices.push_back(i11);
            dst.indices.push_back(i10);
        }
    }

    auto makeOrthogonalTangent = [](const math::vec3& nrm, math::vec3 candidate) -> math::vec4 {
        const math::vec3 n = (glm::dot(nrm, nrm) > 1.0e-8f)
            ? glm::normalize(nrm)
            : math::vec3(0.0f, 1.0f, 0.0f);
        candidate -= n * glm::dot(candidate, n);
        if (glm::dot(candidate, candidate) <= 1.0e-8f) {
            const math::vec3 axis = (std::abs(n.y) < 0.9f)
                ? math::vec3(0.0f, 1.0f, 0.0f)
                : math::vec3(1.0f, 0.0f, 0.0f);
            candidate = glm::cross(axis, n);
        }
        const math::vec3 t = glm::normalize(candidate);
        return {t.x, t.y, t.z, 1.0f};
    };

    // Optional start/end fan caps:
    if (params.capStart) {
        const auto& f0 = samples.front();
        const auto centerIdx = static_cast<std::uint32_t>(dst.vertices.size());
        scene::Vertex cv{};
        cv.position = f0.position;
        cv.normal = (glm::dot(f0.tangent, f0.tangent) > 1.0e-8f)
            ? -glm::normalize(f0.tangent)
            : math::vec3(0.0f, -1.0f, 0.0f);
        cv.uv = {0.5f, params.stampNormalizedArcLengthInUvY ? normalizedArcStart : 0.0f};
        cv.color = params.baseVertexColor;
        cv.tangent = makeOrthogonalTangent(cv.normal, f0.normal);
        dst.vertices.push_back(cv);

        for (std::uint32_t j = 0; j < radSegs; ++j) {
            dst.indices.push_back(centerIdx);
            dst.indices.push_back(baseVertex + j + 1u);
            dst.indices.push_back(baseVertex + j);
        }
    }

    if (params.capEnd) {
        const auto& f1 = samples.back();
        const auto centerIdx = static_cast<std::uint32_t>(dst.vertices.size());
        const float rEnd = std::max(params.minRadius, f1.radius * params.radiusScale);
        scene::Vertex cv{};
        const math::vec3 n1 = (glm::dot(f1.tangent, f1.tangent) > 1.0e-8f)
            ? glm::normalize(f1.tangent)
            : math::vec3(0.0f, 1.0f, 0.0f);
        // Tapered rounded dome tip protruding slightly by 0.45 * rEnd:
        cv.position = f1.position + n1 * (0.45f * rEnd);
        cv.normal = n1;
        cv.uv = {0.5f, params.stampNormalizedArcLengthInUvY ? normalizedArcEnd : (f1.arcLength * params.uvLengthPerMeter)};
        cv.color = params.baseVertexColor;
        cv.tangent = makeOrthogonalTangent(cv.normal, f1.normal);
        dst.vertices.push_back(cv);

        const std::uint32_t lastRow = baseVertex + (ringCount - 1u) * ringStride;
        for (std::uint32_t j = 0; j < radSegs; ++j) {
            dst.indices.push_back(centerIdx);
            dst.indices.push_back(lastRow + j);
            dst.indices.push_back(lastRow + j + 1u);
        }
    }
}

scene::MeshData sweepSplineTube(
    const math2B::ParallelTransportSpline& spline,
    const TubeSweepParams& params) {
    scene::MeshData mesh{};
    mesh.name = params.name;
    appendSweptSpline(mesh, spline, params, 0.0f, 1.0f);
    return mesh;
}

scene::MeshData sweepPatternGraph(
    const math2B::PatternGraph& graph,
    const TubeSweepParams& params) {
    if ((params.centerlineMode != math2B::SplineCenterlineMode::CatmullRom &&
         params.centerlineMode != math2B::SplineCenterlineMode::Polyline) ||
        (params.centerlineMode == math2B::SplineCenterlineMode::Polyline && params.maxChordError > 0.0f))
        throw std::invalid_argument("unsupported tube centerline mode or adaptive polyline");
    scene::MeshData mesh{};
    mesh.name = params.name;
    if (graph.nodes.empty() || graph.edges.empty()) return mesh;
    if (params.admissionCompiler && params.admissionCompiler->admissionPolicy().strict) {
        const auto& limit = params.admissionCompiler->admissionPolicy();
        // Chain extraction allocates node/edge adjacency before any sweep.
        // Conservative domain limits bound that temporary representation too.
        if (graph.nodes.size() > limit.maxVertices || graph.edges.size() > limit.maxUniqueTriangles)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                "swept graph exceeds temporary topology allowance");
    }

    // 1. Sweep trunk-first extracted chains:
    const auto chains = graph.extractSweptChains();
    std::vector<std::uint64_t> coveredDirected;
    coveredDirected.reserve(graph.edges.size());

    TubeSweepParams branchParams = params;
    branchParams.rootFlareScale = 0.0f;
    branchParams.capStart = false;

    for (const auto& chain : chains) {
        if (chain.size() < 2u) continue;
        std::vector<math2B::ParallelTransportSpline::ControlPoint> pts;
        pts.reserve(chain.size());
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const std::uint32_t ni = chain[k];
            if (k + 1u < chain.size()) {
                const std::uint64_t key =
                    (static_cast<std::uint64_t>(ni) << 32u) | chain[k + 1u];
                coveredDirected.push_back(key);
            }
            if (!pts.empty() &&
                glm::length(graph.nodes[ni].position - pts.back().position) < 1.0e-4f) {
                continue;
            }
            pts.push_back({
                .position = graph.nodes[ni].position,
                .radius = graph.nodes[ni].radius,
            });
        }
        if (pts.size() < 2u) continue;

        const std::uint32_t sub = (chain.size() <= 3u)
            ? std::min(2u, params.splineSubdivisions)
            : params.splineSubdivisions;
        // Only apply root flare on true root chains!
        const TubeSweepParams& chainParams =
            (graph.nodes[chain.front()].kind == math2B::PatternNodeKind::Root)
                ? params
                : branchParams;
        // Bound the spline's sample allocation before constructing it. The
        // spline may deduplicate points, so this is a conservative upper bound.
        const auto rings = checkedAdd(checkedMultiply(pts.size() - 1u,
            static_cast<std::size_t>(std::clamp(sub, 1u, 32u))), 1u);
        if (params.maxChordError == 0.0f) {
            checkSweepCapacity(mesh, rings, chainParams);
        } else if (params.admissionCompiler &&
                   params.maxAdaptiveSamples > params.admissionCompiler->admissionPolicy().maxGeometryBytes /
                                               sizeof(math2B::BishopFrameSample)) {
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "adaptive spline scratch allowance exceeded");
        }
        const math2B::ParallelTransportSpline spline(std::move(pts), sub, {0,0,1},
                                                      params.maxChordError, params.maxAdaptiveSamples,
                                                      params.centerlineMode);
        const float s0 = graph.nodes[chain.front()].normalizedArcLength;
        const float s1 = graph.nodes[chain.back()].normalizedArcLength;

        appendSweptSpline(mesh, spline, chainParams, s0, s1);
    }

    std::sort(coveredDirected.begin(), coveredDirected.end());

    // 2. Sweep any anastomosis bridges or non-tree edges not part of tree chains:
    TubeSweepParams bridgeParams = params;
    bridgeParams.rootFlareScale = 0.0f;
    bridgeParams.splineSubdivisions = 1u;
    bridgeParams.capStart = false;
    bridgeParams.capEnd = false;

    for (const auto& e : graph.edges) {
        if (e.from >= graph.nodes.size() || e.to >= graph.nodes.size()) continue;
        const std::uint64_t fwd = (static_cast<std::uint64_t>(e.from) << 32u) | e.to;
        const std::uint64_t rev = (static_cast<std::uint64_t>(e.to) << 32u) | e.from;
        if (std::binary_search(coveredDirected.begin(), coveredDirected.end(), fwd) ||
            std::binary_search(coveredDirected.begin(), coveredDirected.end(), rev)) {
            continue;
        }
        if (glm::length(graph.nodes[e.to].position - graph.nodes[e.from].position) < 1.0e-4f) {
            continue;
        }

        std::vector<math2B::ParallelTransportSpline::ControlPoint> pts = {
            {.position = graph.nodes[e.from].position, .radius = e.radiusFrom},
            {.position = graph.nodes[e.to].position, .radius = e.radiusTo},
        };
        const math2B::ParallelTransportSpline spline(std::move(pts), 1u, {0, 0, 1}, 0.0f,
                                                     4096u, params.centerlineMode);
        appendSweptSpline(mesh, spline, bridgeParams,
                          graph.nodes[e.from].normalizedArcLength,
                          graph.nodes[e.to].normalizedArcLength);
    }

    return mesh;
}

} // namespace mgfx::procedural2B::geometry
