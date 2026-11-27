#include "mgfx/MeshLodGroup.h"

#include "mgfx/MeshDataLimits.h"
#include "mgfx/scene/MeshSimplify.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace mgfx {

MeshLodGroup MeshLodGroup::build(vk::Context& context, std::span<const vk::Vertex> vertices,
                                 std::span<const std::uint32_t> indices,
                                 const MeshLodBuildOptions& options) {
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0)
        throw std::invalid_argument("MeshLodGroup::build: empty or non-triangle mesh");
    if (!std::isfinite(options.minimumReduction) || options.minimumReduction <= 0.0f ||
        options.minimumReduction > 1.0f)
        throw std::invalid_argument("MeshLodGroup::build: invalid minimumReduction");
    float previousRatio = 1.0f;
    for (float ratio : options.triangleRatios)
        if (!std::isfinite(ratio) || ratio <= 0.0f || ratio >= previousRatio)
            throw std::invalid_argument("MeshLodGroup::build: ratios must descend within (0,1)");
        else previousRatio = ratio;
    if (!std::isfinite(options.maxRelativeError) || options.maxRelativeError < 0.0f)
        throw std::invalid_argument("MeshLodGroup::build: invalid maxRelativeError");
    if (!meshElementCountFits(vertices.size(), sizeof(vk::Vertex)) ||
        !meshElementCountFits(indices.size(), sizeof(std::uint32_t)))
        throw std::length_error("Mesh: element count exceeds uint32 or host byte limits");
    // The source must be valid even for a base-only chain, before allocation or upload.
    for (const auto& vertex : vertices)
        if (!std::isfinite(vertex.position.x) || !std::isfinite(vertex.position.y) ||
            !std::isfinite(vertex.position.z))
            throw std::invalid_argument("MeshLodGroup::build: non-finite vertex position");

    std::vector<MeshLodLevel> levels;
    levels.push_back({std::make_shared<const vk::Mesh>(
                          context, vertices.data(), vertices.size(), indices.data(), indices.size()),
                      static_cast<std::uint32_t>(indices.size() / 3), 0.0f});
    const float* positions = &vertices.front().position.x;
    std::uint32_t previousTriangles = levels.front().triangles;
    for (float ratio : options.triangleRatios) {
        if (levels.size() >= kMaxLevels) break;
        scene::MeshSimplifyOptions simplify;
        simplify.targetTriangleRatio = ratio;
        simplify.maxRelativeError = options.maxRelativeError;
        simplify.lockBorders = options.lockBorders;
        // Always simplify from the source: errors stay relative to level 0
        // and do not compound through intermediate levels.
        auto reduced = scene::simplifyMeshIndices(positions, vertices.size(), sizeof(vk::Vertex),
                                                  indices, simplify);
        if (reduced.triangles == 0 ||
            double(reduced.triangles) >= double(previousTriangles) * double(options.minimumReduction))
            break; // Error cap reached: further levels cannot be distinct.
        const auto oldOfNew = scene::compactIndexedVertices(reduced.indices, vertices.size());
        std::vector<vk::Vertex> compact;
        compact.reserve(oldOfNew.size());
        for (std::uint32_t old : oldOfNew) compact.push_back(vertices[old]);
        levels.push_back({std::make_shared<const vk::Mesh>(context, compact, reduced.indices),
                          reduced.triangles, reduced.relativeError});
        previousTriangles = reduced.triangles;
    }
    return fromLevels(std::move(levels));
}

MeshLodGroup MeshLodGroup::build(vk::Context& context, const scene::MeshData& mesh,
                                 const MeshLodBuildOptions& options) {
    return build(context, std::span<const vk::Vertex>(mesh.vertices),
                 std::span<const std::uint32_t>(mesh.indices.data(), mesh.indices.size()), options);
}

MeshLodGroup MeshLodGroup::fromLevels(std::vector<MeshLodLevel> levels) {
    if (levels.empty() || levels.size() > kMaxLevels)
        throw std::invalid_argument("MeshLodGroup: level count must be in [1, kMaxLevels]");
    MeshLodGroup group;
    group.m_bounds = levels.front().mesh ? levels.front().mesh->bounds() : math::BoundingSphere{};
    for (auto& level : levels) {
        if (!level.mesh) throw std::invalid_argument("MeshLodGroup: null level mesh");
        if (level.triangles == 0) level.triangles = level.mesh->indexCount() / 3U;
        if (level.relativeError &&
            (!std::isfinite(*level.relativeError) || *level.relativeError < 0.0f))
            throw std::invalid_argument("MeshLodGroup: invalid level error");
        group.m_bounds = math::mergeBoundingSpheres(group.m_bounds, level.mesh->bounds());
    }
    group.m_levels = std::move(levels);
    return group;
}

std::vector<float> MeshLodGroup::coarseLevelErrors() const {
    // A missing entry cannot be omitted: later errors would name the wrong LOD.
    for (std::size_t i = 1; i < m_levels.size(); ++i)
        if (!m_levels[i].relativeError) return {};
    std::vector<float> errors;
    for (std::size_t i = 1; i < m_levels.size(); ++i) errors.push_back(*m_levels[i].relativeError);
    return errors;
}

std::vector<float> MeshLodGroup::screenHeightTransitions(
    float pixelError, float viewportHeightPixels, float minHeight, float maxHeight) const {
    // Level construction enforces kMaxLevels, so scratch stays bounded on the stack.
    std::array<float, kMaxLevels - 1> errors{};
    std::size_t count = 0;
    for (std::size_t i = 1; i < m_levels.size(); ++i) {
        if (!m_levels[i].relativeError) return {};
        errors[count++] = *m_levels[i].relativeError;
    }
    return scene::screenHeightsForPixelError(std::span<const float>(errors.data(), count),
                                            pixelError, viewportHeightPixels, minHeight, maxHeight);
}

MeshLodAcceptance::MeshLodAcceptance(std::size_t placements)
    : m_state(std::make_shared<State>()) {
    m_state->accepted.assign(placements, kNone);
    m_state->proposed.assign(placements, kNone);
}

std::optional<std::size_t> MeshLodAcceptance::accepted(std::size_t placement) const noexcept {
    if (placement >= m_state->accepted.size() || m_state->accepted[placement] == kNone)
        return std::nullopt;
    return m_state->accepted[placement];
}

void MeshLodAcceptance::propose(std::size_t placement, std::size_t level) noexcept {
    if (placement < m_state->proposed.size() && level < kNone)
        m_state->proposed[placement] = static_cast<std::uint8_t>(level);
}

bool MeshLodAcceptance::commitOnSubmit(vk::FrameLoop& loop) {
    // 16-byte capture fits the inline slot; the shared state outlives the
    // deferred callback even if this owner is destroyed first.
    return loop.enqueueSubmitCommit([state = m_state](bool success) noexcept {
        if (success) std::copy(state->proposed.begin(), state->proposed.end(), state->accepted.begin());
        else std::copy(state->accepted.begin(), state->accepted.end(), state->proposed.begin());
    });
}

std::optional<std::size_t> drawMeshLodLevel(Drawable& draw, const MeshLodGroup& group,
                                            MeshLodAcceptance& acceptance, std::size_t placement,
                                            std::size_t level, MaterialHandle material,
                                            const math::mat4& model, const math::vec4& tint) {
    if (level >= group.levelCount()) return std::nullopt;
    // LOD proposals have no draw-list rollback; refuse before retaining geometry.
    if (draw.drawTransactionActive()) return std::nullopt;
    if (!draw.tryDrawMesh(group.levels()[level].mesh, material, model, tint)) return std::nullopt;
    acceptance.propose(placement, level);
    return level;
}

namespace {
template <class Select>
std::size_t selectLevelImpl(const MeshLodGroup& group, const MeshLodAcceptance& acceptance,
                            std::size_t placement, std::size_t transitions, Select&& select,
                            const math::mat4& model, const FrameViews& views) noexcept {
    if (group.levelCount() == 0) return 0;
    auto previous = acceptance.accepted(placement);
    if (previous) previous = std::min(*previous, transitions);
    const auto worldBounds = math::transformBoundingSphere(group.bounds(), model);
    return std::min(select(worldBounds, views, previous), group.levelCount() - 1U);
}

template <class Select>
std::optional<std::size_t> drawSelected(Drawable& draw, const MeshLodGroup& group,
                                        MeshLodAcceptance& acceptance, std::size_t placement,
                                        std::size_t transitions, Select&& select,
                                        MaterialHandle material, const math::mat4& model,
                                        const math::vec4& tint) {
    if (group.levelCount() == 0) return std::nullopt;
    const std::size_t level = selectLevelImpl(
        group, acceptance, placement, transitions, std::forward<Select>(select), model, draw.frameViews());
    return drawMeshLodLevel(draw, group, acceptance, placement, level, material, model, tint);
}
} // namespace

std::size_t selectMeshLodLevel(const MeshLodGroup& group, const MeshLodAcceptance& acceptance,
                               std::size_t placement, const scene::MeshLodPolicy& policy,
                               const math::mat4& model, const FrameViews& views) noexcept {
    return selectLevelImpl(group, acceptance, placement, policy.coarsenDistances.size(),
        [&](const math::BoundingSphere& b, const FrameViews& v, std::optional<std::size_t> p) {
            return scene::selectMeshLod(policy, b, v, p);
        }, model, views);
}

std::size_t selectMeshLodLevel(const MeshLodGroup& group, const MeshLodAcceptance& acceptance,
                               std::size_t placement, const scene::MeshLodScreenPolicy& policy,
                               const math::mat4& model, const FrameViews& views) noexcept {
    return selectLevelImpl(group, acceptance, placement, policy.coarsenScreenHeights.size(),
        [&](const math::BoundingSphere& b, const FrameViews& v, std::optional<std::size_t> p) {
            return scene::selectMeshLodByScreenHeight(policy, b, v, p);
        }, model, views);
}

std::optional<std::size_t> drawMeshLod(Drawable& draw, const MeshLodGroup& group,
                                       MeshLodAcceptance& acceptance, std::size_t placement,
                                       const scene::MeshLodPolicy& policy,
                                       MaterialHandle material, const math::mat4& model,
                                       const math::vec4& tint) {
    return drawSelected(draw, group, acceptance, placement, policy.coarsenDistances.size(),
        [&](const math::BoundingSphere& b, const FrameViews& v, std::optional<std::size_t> p) {
            return scene::selectMeshLod(policy, b, v, p);
        }, material, model, tint);
}

std::optional<std::size_t> drawMeshLod(Drawable& draw, const MeshLodGroup& group,
                                       MeshLodAcceptance& acceptance, std::size_t placement,
                                       const scene::MeshLodScreenPolicy& policy,
                                       MaterialHandle material, const math::mat4& model,
                                       const math::vec4& tint) {
    return drawSelected(draw, group, acceptance, placement, policy.coarsenScreenHeights.size(),
        [&](const math::BoundingSphere& b, const FrameViews& v, std::optional<std::size_t> p) {
            return scene::selectMeshLodByScreenHeight(policy, b, v, p);
        }, material, model, tint);
}

} // namespace mgfx
