#include "mgfx/scene/StaticMeshPartition.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace mgfx::scene {
namespace {

[[noreturn]] void rejectPartition() {
    throw std::invalid_argument("static mesh partition requires finite indexed triangles within its budgets");
}

class PartitionBuilder {
public:
    PartitionBuilder(const MeshData& source, StaticMeshPartitionLimits limits)
        : m_source(source) {
        if (limits.trianglesPerChunk == 0 || limits.maxTriangles == 0 ||
            limits.maxChunks == 0 || source.indices.empty() ||
            source.indices.size() % 3 != 0 ||
            source.indices.size() > std::numeric_limits<std::uint32_t>::max()) rejectPartition();
        const auto triangles = source.indices.size() / 3;
        if (triangles > limits.maxTriangles) rejectPartition();
        const auto leaves = 1 + (triangles - 1) / limits.trianglesPerChunk;
        if (leaves > limits.maxChunks) rejectPartition();

        m_centroids.reserve(triangles);
        for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
            glm::dvec3 sum(0.0);
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const auto index = source.indices[triangle * 3 + corner];
                if (index >= source.vertices.size()) rejectPartition();
                const auto& position = source.vertices[index].position;
                if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
                    !std::isfinite(position.z)) rejectPartition();
                // Float source positions cannot overflow these double operations.
                sum += glm::dvec3(position);
            }
            m_centroids.push_back(sum / 3.0);
        }
        m_result.sourceTriangleOrdinals.resize(triangles);
        std::iota(m_result.sourceTriangleOrdinals.begin(),
                  m_result.sourceTriangleOrdinals.end(), std::uint32_t{0});
        m_result.indices.reserve(source.indices.size());
        m_result.chunks.reserve(leaves);
        split(0, triangles, leaves);
    }

    [[nodiscard]] StaticMeshPartition take() && { return std::move(m_result); }

private:
    void split(std::size_t first, std::size_t count, std::size_t leaves) {
        auto begin = m_result.sourceTriangleOrdinals.begin() + first;
        if (leaves == 1) {
            // Recover authored local order within each spatial leaf. This keeps
            // nearby source reuse without inventing another cache optimizer.
            std::sort(begin, begin + count);
            appendLeaf(first, count);
            return;
        }
        auto minimum = m_centroids[*begin];
        auto maximum = minimum;
        for (auto it = begin + 1; it != begin + count; ++it) {
            minimum = glm::min(minimum, m_centroids[*it]);
            maximum = glm::max(maximum, m_centroids[*it]);
        }
        const auto extent = maximum - minimum;
        const int axis = extent.y > extent.x && extent.y >= extent.z ? 1
            : extent.z > extent.x && extent.z > extent.y ? 2 : 0;
        const auto leftLeaves = leaves / 2;
        // Proportional triangle allocation keeps every leaf within the requested
        // budget, including non-power-of-two leaf counts; no empty leaves occur.
        const auto leftCount = static_cast<std::size_t>(
            static_cast<std::uint64_t>(count) * leftLeaves / leaves);
        std::nth_element(begin, begin + leftCount, begin + count,
            [this, axis](std::uint32_t a, std::uint32_t b) {
                const double ca = m_centroids[a][axis], cb = m_centroids[b][axis];
                return ca < cb || (ca == cb && a < b);
            });
        split(first, leftCount, leftLeaves);
        split(first + leftCount, count - leftCount, leaves - leftLeaves);
    }

    void appendLeaf(std::size_t first, std::size_t count) {
        const auto firstIndex = m_result.indices.size();
        glm::dvec3 minimum(std::numeric_limits<double>::infinity());
        glm::dvec3 maximum(-std::numeric_limits<double>::infinity());
        for (std::size_t i = first; i < first + count; ++i) {
            const auto triangle = m_result.sourceTriangleOrdinals[i];
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const auto index = m_source.indices[static_cast<std::size_t>(triangle) * 3 + corner];
                m_result.indices.push_back(index);
                const glm::dvec3 position(m_source.vertices[index].position);
                minimum = glm::min(minimum, position);
                maximum = glm::max(maximum, position);
            }
        }
        const math::vec3 center((minimum + maximum) * 0.5);
        double radiusSquared = 0.0;
        for (std::size_t i = firstIndex; i < m_result.indices.size(); ++i) {
            const glm::dvec3 delta = glm::dvec3(
                m_source.vertices[m_result.indices[i]].position) - glm::dvec3(center);
            radiusSquared = std::max(radiusSquared, glm::dot(delta, delta));
        }
        // Measure from the final float center, then round outward. Double guard
        // covers distance/sqrt arithmetic; nextafter covers float narrowing and
        // grants a positive conservative radius even to coincident vertices.
        const double radius = std::sqrt(radiusSquared) *
            (1.0 + 16.0 * std::numeric_limits<double>::epsilon());
        if (!std::isfinite(radius) || radius > std::numeric_limits<float>::max()) rejectPartition();
        const float outwardRadius = std::nextafter(static_cast<float>(radius),
            std::numeric_limits<float>::infinity());
        if (!std::isfinite(center.x) || !std::isfinite(center.y) ||
            !std::isfinite(center.z) || !std::isfinite(outwardRadius)) rejectPartition();
        m_result.chunks.push_back({static_cast<std::uint32_t>(firstIndex),
            static_cast<std::uint32_t>(count * 3), {center, outwardRadius}});
    }

    const MeshData& m_source;
    std::vector<glm::dvec3> m_centroids;
    StaticMeshPartition m_result;
};

} // namespace

StaticMeshPartition partitionStaticMesh(const MeshData& source, StaticMeshPartitionLimits limits) {
    return PartitionBuilder(source, limits).take();
}

} // namespace mgfx::scene
