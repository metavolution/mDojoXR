#include "mgfx/procedural2B/geometry/InstancingPacker.h"

#include <cmath>
#include <algorithm>
#include <bit>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_map>

namespace mgfx::procedural2B::geometry {

void appendMeshTransformed(
    scene::MeshData& dst,
    const scene::MeshData& src,
    const math::mat4& transform,
    const math::vec4& colorTint) {
    if (src.vertices.empty() || src.indices.empty()) return;

    // Indices use a 32-bit mesh-local ABI. Reject before narrowing, addition,
    // allocation or mutation; self-append would invalidate the source range.
    if (&dst == &src)
        throw std::invalid_argument("appendMeshTransformed: source aliases destination");
    const auto maxIndexableVertices = static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max());
    if (dst.vertices.size() > maxIndexableVertices ||
        src.vertices.size() > maxIndexableVertices - dst.vertices.size() ||
        dst.indices.size() > maxIndexableVertices ||
        src.indices.size() > maxIndexableVertices - dst.indices.size() ||
        src.vertices.size() > dst.vertices.max_size() - dst.vertices.size() ||
        src.indices.size() > dst.indices.max_size() - dst.indices.size())
        throw std::length_error("appendMeshTransformed: mesh count exceeds limits");
    for (const auto index : src.indices)
        if (index >= src.vertices.size())
            throw std::invalid_argument("appendMeshTransformed: source index out of range");

    const auto base = static_cast<std::uint32_t>(dst.vertices.size());
    const math::mat3 linearMat(transform);
    const float det = glm::determinant(linearMat);
    const math::mat3 normalMat = (std::abs(det) > 1.0e-10f)
        ? glm::transpose(glm::inverse(linearMat))
        : math::mat3(1.0f);
    const bool flipWinding = (det < 0.0f);

    dst.vertices.reserve(dst.vertices.size() + src.vertices.size());
    for (const auto& sv : src.vertices) {
        scene::Vertex dv = sv;
        dv.position = math::vec3(transform * math::vec4(sv.position, 1.0f));
        const math::vec3 n = normalMat * sv.normal;
        const float nLen = glm::length(n);
        dv.normal = (nLen > 1.0e-6f) ? (n / nLen) : math::vec3(0.0f, 1.0f, 0.0f);

        const math::vec3 t = linearMat * math::vec3(sv.tangent);
        const float tLen = glm::length(t);
        const math::vec3 tUnit = (tLen > 1.0e-6f) ? (t / tLen) : math::vec3(1.0f, 0.0f, 0.0f);
        dv.tangent = {tUnit.x, tUnit.y, tUnit.z, flipWinding ? -sv.tangent.w : sv.tangent.w};
        dv.color = sv.color * colorTint;
        dst.vertices.push_back(dv);
    }

    dst.indices.reserve(dst.indices.size() + src.indices.size());
    if (!flipWinding) {
        for (const std::uint32_t idx : src.indices) {
            dst.indices.push_back(base + idx);
        }
    } else {
        for (std::size_t i = 0; i + 2u < src.indices.size(); i += 3u) {
            dst.indices.push_back(base + src.indices[i]);
            dst.indices.push_back(base + src.indices[i + 2u]);
            dst.indices.push_back(base + src.indices[i + 1u]);
        }
    }
}

void SpatialInstancePacker::clear() noexcept {
    m_transforms.clear();
    m_tints.clear();
}

void SpatialInstancePacker::addInstance(const math::mat4& transform,
                                        const math::vec4& colorTint) {
    m_transforms.push_back(transform);
    m_tints.push_back(colorTint);
}

std::uint32_t SpatialInstancePacker::emitIntoCompiler(
    SceneCompiler& compiler,
    const std::string& baseName,
    scene::MeshIndex mesh,
    scene::MaterialIndex material,
    float zoneCellMeters,
    bool castShadows,
    bool windSway,
    InstanceOrdering ordering) const {
    if (m_transforms.empty()) return 0u;
    const bool canonical = ordering == InstanceOrdering::Canonical ||
        (ordering == InstanceOrdering::Auto && compiler.admissionPolicy().strict);
    if (canonical && (mesh < 0 || material < 0))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid instance mesh or material");
    if (mesh == scene::kInvalidIndex || material == scene::kInvalidIndex) return 0u;

    if (canonical) {
        // Use explicit IEEE-754 bits as a total ordering, including signed zero.
        // A transform and its tint always move together.
        auto lessInstance = [&](std::size_t a, std::size_t b) {
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) {
                const auto x = std::bit_cast<std::uint32_t>(m_transforms[a][c][r]);
                const auto y = std::bit_cast<std::uint32_t>(m_transforms[b][c][r]);
                if (x != y) return x < y;
            }
            for (int i = 0; i < 4; ++i) {
                const auto x = std::bit_cast<std::uint32_t>(m_tints[a][i]);
                const auto y = std::bit_cast<std::uint32_t>(m_tints[b][i]);
                if (x != y) return x < y;
            }
            return false;
        };
        std::map<std::pair<std::int32_t, std::int32_t>, std::vector<std::size_t>> zones;
        if (!std::isfinite(zoneCellMeters))
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite instance zone size");
        const bool single = zoneCellMeters <= 0.0f || m_transforms.size() <= 8u;
        for (std::size_t i = 0; i < m_transforms.size(); ++i) {
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                if (!std::isfinite(m_transforms[i][c][r]))
                    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite instance transform");
            for (int c = 0; c < 4; ++c)
                if (!std::isfinite(m_tints[i][c]))
                    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "non-finite instance tint");
            std::int32_t x = 0, z = 0;
            if (!single) {
                const double gx = std::floor(static_cast<double>(m_transforms[i][3][0]) / zoneCellMeters);
                const double gz = std::floor(static_cast<double>(m_transforms[i][3][2]) / zoneCellMeters);
                constexpr double low = static_cast<double>(std::numeric_limits<std::int32_t>::min());
                constexpr double high = static_cast<double>(std::numeric_limits<std::int32_t>::max());
                if (gx < low || gx > high || gz < low || gz > high)
                    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "instance zone coordinate out of range");
                x = static_cast<std::int32_t>(gx);
                z = static_cast<std::int32_t>(gz);
            }
            zones[{x, z}].push_back(i);
        }
        std::uint32_t emitted = 0;
        for (auto& [key, indices] : zones) {
            std::sort(indices.begin(), indices.end(), lessInstance);
            std::vector<math::mat4> transforms;
            std::vector<math::vec4> tints;
            transforms.reserve(indices.size());
            tints.reserve(indices.size());
            for (const auto index : indices) {
                transforms.push_back(m_transforms[index]);
                tints.push_back(m_tints[index]);
            }
            const std::string name = single ? baseName : baseName + "_zone" +
                std::to_string(key.first) + "_" + std::to_string(key.second);
            (void)compiler.addInstancedObject(name, mesh, material, std::move(transforms),
                                              std::move(tints), castShadows, windSway);
            ++emitted;
        }
        return emitted;
    }

    if (zoneCellMeters <= 0.0f || m_transforms.size() <= 8u) {
        (void)compiler.addInstancedObject(
            baseName, mesh, material, m_transforms, m_tints, castShadows, windSway);
        return 1u;
    }

    struct ZoneBucket {
        std::vector<math::mat4> transforms;
        std::vector<math::vec4> tints;
    };
    std::unordered_map<std::uint64_t, ZoneBucket> buckets;
    const float invCell = 1.0f / zoneCellMeters;

    for (std::size_t i = 0; i < m_transforms.size(); ++i) {
        const math::vec3 pos = math::vec3(m_transforms[i][3]);
        const auto gx = static_cast<std::int32_t>(std::floor(pos.x * invCell));
        const auto gz = static_cast<std::int32_t>(std::floor(pos.z * invCell));
        const std::uint64_t key =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(gx)) << 32u) |
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(gz));
        auto& b = buckets[key];
        b.transforms.push_back(m_transforms[i]);
        b.tints.push_back(m_tints[i]);
    }

    std::uint32_t emitted = 0u;
    for (auto& [key, bucket] : buckets) {
        (void)compiler.addInstancedObject(
            baseName + "_zone" + std::to_string(emitted),
            mesh, material,
            std::move(bucket.transforms),
            std::move(bucket.tints),
            castShadows, windSway);
        ++emitted;
    }
    return emitted;
}

} // namespace mgfx::procedural2B::geometry
