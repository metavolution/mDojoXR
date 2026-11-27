#pragma once

// Retained mesh LOD chains for ordinary draws ("LODGroup" without an ECS).
//
// Layer: app (vk::Mesh + Drawable). Owns nothing global: the caller keeps the
// MeshLodGroup (shared immutable levels) and one MeshLodAcceptance per set of
// placements. Selection math lives in scene/MeshLodSelection.h, generation in
// scene/MeshSimplify.h. No per-instance GPU LOD, no geomorphing, no new pass.
//
// Ownership: each level is an immutable shared vk::Mesh. tryDrawMesh leases
// the selected level through queue acceptance and GPU completion, so a level
// switch never frees geometry that earlier frames still read.
// The selected level is used by every route (main, reflection, shadow).

#include "mgfx/Drawable.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/scene/MeshLodSelection.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Mesh.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace mgfx {

struct MeshLodLevel {
    std::shared_ptr<const vk::Mesh> mesh;
    std::uint32_t triangles = 0;
    // Approximate geometric error relative to the level-0 bounding radius.
    // Absent for caller-authored levels without an estimate; an explicit zero
    // is a known estimate, including the generated source level.
    std::optional<float> relativeError = std::nullopt;
};

struct MeshLodBuildOptions {
    // Target triangle fraction of level 0 for each generated level, descending.
    std::vector<float> triangleRatios{0.5f, 0.25f, 0.125f};
    // Finite, nonnegative per-collapse error cap (fraction of radius); generation stops early.
    float maxRelativeError = 0.08f;
    // A level is kept only if it has < minimumReduction x its predecessor's
    // triangles; otherwise chain generation stops (no useless duplicates).
    float minimumReduction = 0.85f;
    bool lockBorders = false;
};

class MeshLodGroup {
public:
    static constexpr std::size_t kMaxLevels = 8;

    // Cold: simplifies once (CPU), compacts each level's vertices and uploads
    // through the ordinary owning vk::Mesh constructor. Level 0 is the source.
    // All source positions must be finite, including for a base-only chain;
    // invalid positions or build options are rejected before mesh creation.
    [[nodiscard]] static MeshLodGroup build(vk::Context& context,
                                            std::span<const vk::Vertex> vertices,
                                            std::span<const std::uint32_t> indices,
                                            const MeshLodBuildOptions& options = {});
    [[nodiscard]] static MeshLodGroup build(vk::Context& context,
                                            const scene::MeshData& mesh,
                                            const MeshLodBuildOptions& options = {});
    // Caller-authored chain (e.g. procedural trees at different depths),
    // finest first. Missing error estimates are allowed; present estimates must
    // be finite and nonnegative. Throws on empty/null/oversized/invalid chains.
    [[nodiscard]] static MeshLodGroup fromLevels(std::vector<MeshLodLevel> levels);

    [[nodiscard]] std::span<const MeshLodLevel> levels() const noexcept { return m_levels; }
    [[nodiscard]] std::size_t levelCount() const noexcept { return m_levels.size(); }
    // Conservative local bounds merged over every level.
    [[nodiscard]] const math::BoundingSphere& bounds() const noexcept { return m_bounds; }
    // relativeError of levels 1..N, for scene::screenHeightsForPixelError.
    // Returns empty if any coarse estimate is absent, or there are no coarse
    // levels. Inspect levels() to distinguish these cases; entries are never
    // skipped because their indices identify the corresponding mesh levels.
    [[nodiscard]] std::vector<float> coarseLevelErrors() const;
    // Derive a screen-relative-height policy (Unity LODGroup semantics) from
    // this chain's coarseLevelErrors() for a target pixel-error budget.
    // Missing coarse estimates produce an empty policy (level 0 only), as do
    // invalid projection arguments or a chain with no coarse levels.
    [[nodiscard]] std::vector<float> screenHeightTransitions(
        float pixelError = 1.0f, float viewportHeightPixels = 1080.0f,
        float minHeight = 0.002f, float maxHeight = 4.0f) const;

private:
    std::vector<MeshLodLevel> m_levels;
    math::BoundingSphere m_bounds{};
};

// Host-owned accepted-level memory for a fixed number of placements.
// Recording proposes candidates; one bounded FrameLoop submit commit per frame
// publishes them on queue acceptance and discards them on rejection, so the
// hysteresis baseline only ever reflects geometry that was actually submitted.
// Capacity is allocated once; commit performs no heap allocation.
class MeshLodAcceptance {
public:
    explicit MeshLodAcceptance(std::size_t placements);

    [[nodiscard]] std::size_t size() const noexcept { return m_state->accepted.size(); }
    [[nodiscard]] std::optional<std::size_t> accepted(std::size_t placement) const noexcept;
    // Low-level proposal: the caller must ensure its draw cannot be rolled back
    // independently of the submit callback, and arm the callback before recording.
    void propose(std::size_t placement, std::size_t level) noexcept;
    // False when the FrameLoop callback channel is full: the caller must then
    // reject the recording (proposals are already discarded).
    [[nodiscard]] bool commitOnSubmit(vk::FrameLoop& loop);

private:
    static constexpr std::uint8_t kNone = 0xFF;
    struct State {
        std::vector<std::uint8_t> accepted, proposed;
    };
    std::shared_ptr<State> m_state;
};

// Select a candidate level without drawing (e.g. for custom batching or tint).
[[nodiscard]] std::size_t selectMeshLodLevel(const MeshLodGroup& group,
                                             const MeshLodAcceptance& acceptance,
                                             std::size_t placement,
                                             const scene::MeshLodPolicy& policy,
                                             const math::mat4& model,
                                             const FrameViews& views) noexcept;
[[nodiscard]] std::size_t selectMeshLodLevel(const MeshLodGroup& group,
                                             const MeshLodAcceptance& acceptance,
                                             std::size_t placement,
                                             const scene::MeshLodScreenPolicy& policy,
                                             const math::mat4& model,
                                             const FrameViews& views) noexcept;

// Draw a previously selected level without selecting again. Returns nullopt
// for an invalid level, an active rollback-capable draw transaction, or failed
// draw admission; only an admitted draw proposes its level. As with drawMeshLod,
// an out-of-range placement can be drawn but is not tracked by acceptance.
// Arm commitOnSubmit before recording LOD draws to settle proposals on failure.
std::optional<std::size_t> drawMeshLodLevel(Drawable& draw, const MeshLodGroup& group,
                                            MeshLodAcceptance& acceptance, std::size_t placement,
                                            std::size_t level, MaterialHandle material,
                                            const math::mat4& model,
                                            const math::vec4& tint = math::vec4(1.0f));

// Select (distance policy) and draw one placement; proposes the selection.
// Returns nullopt if a draw transaction is active or draw admission failed.
std::optional<std::size_t> drawMeshLod(Drawable& draw, const MeshLodGroup& group,
                                       MeshLodAcceptance& acceptance, std::size_t placement,
                                       const scene::MeshLodPolicy& policy,
                                       MaterialHandle material, const math::mat4& model,
                                       const math::vec4& tint = math::vec4(1.0f));
// Screen-relative-height policy overload (Unity LODGroup semantics).
std::optional<std::size_t> drawMeshLod(Drawable& draw, const MeshLodGroup& group,
                                       MeshLodAcceptance& acceptance, std::size_t placement,
                                       const scene::MeshLodScreenPolicy& policy,
                                       MaterialHandle material, const math::mat4& model,
                                       const math::vec4& tint = math::vec4(1.0f));

} // namespace mgfx
