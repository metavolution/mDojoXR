#pragma once

#include "mgfx/nature/ProceduralMaterial.h"
#include "mgfx/MaterialLibrary.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace mgfx::vk { class Context; class Image; }
namespace mgfx::nature {

struct SurfaceMaterialImages {
    std::shared_ptr<const vk::Image> albedo, normalMean, mrao;
};

// Cold preparation outside frame recording. maxPayloadBytes admits the sum
// returned by materialBakeFootprint, not allocation alignment or driver data.
// Context must outlive the returned images. The caller must externally
// synchronize native graphics-queue access and call before frame work; this
// call waits for the graphics queue to retire.
// A terminally uncertain native retirement follows the backend cold-command
// policy (process termination), rather than freeing possibly in-use resources.
std::shared_ptr<const SurfaceMaterialImages> bakeMaterial(
    vk::Context& context, const SurfaceMaterialRecipe& recipe, std::uint32_t extent,
    std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024);

// Cold batch with the same context lifetime, queue synchronization and
// retirement requirements as bakeMaterial. Returns completed images in recipe
// order, or throws without returning a partial batch. An empty span returns an
// empty vector without validating the extent, budget or device.
// The budget admits one outputBytes per recipe plus one shared scratchBytes
// from materialBakeFootprint; it excludes allocation alignment and driver data.
std::vector<std::shared_ptr<const SurfaceMaterialImages>> bakeMaterials(
    vk::Context& context, std::span<const SurfaceMaterialRecipe> recipes, std::uint32_t extent,
    std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024);
std::array<MaterialImageBinding, 3> materialBindings(const SurfaceMaterialImages& images);

// Runtime procedural material regeneration without a queue stall.
//
// Bounded asynchronous owner: at most ONE bake in flight plus ONE latest
// desired recipe. request() replaces any not-yet-submitted desire (rapid
// parameter edits coalesce); requestIfChanged() also skips identical desires.
// poll() harvests a completed bake (fence) and, by default, submits the newest
// desire. The caller may defer new submissions while continuing to harvest;
// one in-flight bake and one latest pending desire remain the bounds. If a
// submit fails, the completed generation is retained for the next poll before
// retrying work.
// The pipeline, descriptor set, scratch buffer, command buffer and fence are
// created once here, so a
// regeneration costs one fenced submit plus three output images (recycled
// when their previous owners have retired).
//
// Publication stays with the caller and the MaterialLibrary: hand a returned
// Generation to updateMaterialImageBindings(); the library's desired state and
// frozen frame snapshots retain the previous images until frame retirement.
// The active material therefore stays drawable while a candidate bakes, and a
// failed/rejected candidate never replaces it.
//
// Not thread-safe: one owner thread, typically between Engine::runFrame calls.
// GPU work still runs on the graphics queue (async for the CPU, not free for
// the GPU): ~chain of 10 compute dispatches + copies per 512^2 generation.
// Memory includes fixed scratch, active and candidate triplets, generations
// retired by the library, and up to maxPooledImageTriplets retained entries.
// Pool entries can share owners with the library, so these counts are not an
// additive VRAM cap. On submit failure, at most one completed candidate is
// retained for the next poll.
struct MaterialBakerConfig {
    std::uint32_t extent = 512;   // 512 or 1024.
    std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024;
    // Maximum retired SurfaceMaterialImages triplets retained for reuse once
    // all external shared_ptr owners (desired state + frozen frame snapshots)
    // have released them. Pool bookkeeping is reserved during construction;
    // zero disables retention. Images themselves are still acquired on demand.
    std::size_t maxPooledImageTriplets = 8;
};

class MaterialBaker {
public:
    using Config = MaterialBakerConfig;
    enum class SubmissionPolicy { Allow, Defer };
    struct Generation {
        std::uint64_t revision = 0;            // From a request method.
        SurfaceMaterialRecipe recipe{};
        std::shared_ptr<const SurfaceMaterialImages> images; // GPU-complete.
        bool superseded = false;               // A newer request exists.
    };
    struct Status {
        std::uint64_t requestedRevision = 0;   // Latest accepted revision.
        std::uint64_t inFlightRevision = 0;    // 0 when idle.
        std::uint64_t completedRevision = 0;   // Last harvested revision.
        std::uint64_t submittedBakes = 0, completedBakes = 0, coalescedRequests = 0;
        std::uint64_t recycledImageTriplets = 0; // Pool acquisitions, including failed attempts.
        double lastLatencySeconds = 0.0;       // Host submit -> observed completion.
        std::uint64_t unchangedRequests = 0;  // requestIfChanged() calls with no new desire.
    };

    // Cold: validates device limits for the extent and creates fixed resources.
    // Context must outlive the baker and every returned image.
    explicit MaterialBaker(vk::Context& context, const Config& config = {});
    // Waits for an in-flight bake (unknown retirement terminates, never frees
    // possibly in-use memory), then destroys the fixed resources.
    ~MaterialBaker();
    MaterialBaker(const MaterialBaker&) = delete;
    MaterialBaker& operator=(const MaterialBaker&) = delete;

    // Validates eagerly (std::invalid_argument) and records a new desire even
    // if the recipe is unchanged. Throws std::overflow_error if no nonzero
    // revision remains.
    std::uint64_t request(const SurfaceMaterialRecipe& recipe);
    // Returns the latest accepted revision without creating new desired work
    // when the recipe equals the latest accepted request. Otherwise behaves
    // like request(); equality applies while pending, in flight, or completed.
    // This does not return/replay a Generation or cache historical recipes;
    // callers retain completed images and use request() to force a fresh bake.
    std::uint64_t requestIfChanged(const SurfaceMaterialRecipe& recipe);
    // Harvest completions and, when allowed, submit the latest pending desire.
    // The caller owns the submission budget: Defer does not start a bake, wait
    // for or cancel in-flight work, and leaves the latest desire pending.
    // Both policies return each completed generation once, including superseded
    // ones (progressive feedback during continuous edits). On submit failure,
    // retain the desire and any generation just harvested; the next poll
    // returns that generation before submitting more work.
    // Once native retirement is settled, failed candidate images may also be
    // retained within the configured pool limit for a later attempt. This does
    // not imply device-loss recovery or completed/publication-ready contents.
    // Native failures throw vk::VulkanError; preparation/allocation errors propagate.
    std::optional<Generation> poll(SubmissionPolicy policy = SubmissionPolicy::Allow);
    // Retain an unmodified triplet from this baker's poll() or a completed
    // bakeMaterial() with the same Context and extent. All GPU reads must have
    // retired or remain represented by retained image owners until retirement.
    // Reuse waits for exclusive ownership of the wrapper AND all three child
    // images, including MaterialLibrary desired state and frozen frame slots,
    // then overwrites their contents. Native completion is not checked here;
    // arbitrary assembled triplets are not supported inputs.
    // No pool-bookkeeping allocation or exception after material publication.
    // Null/incompatible triplets are ignored. A full pool may ignore a redundant
    // triplet to preserve immediately reusable same-sampler entries; otherwise
    // it evicts an entry.
    void recycle(std::shared_ptr<const SurfaceMaterialImages> images) noexcept;
    // Blocking: waits for the in-flight bake; the next poll() returns it.
    void drain();
    [[nodiscard]] Status status() const noexcept;
    [[nodiscard]] bool idle() const noexcept {
        const auto s = status();
        return s.inFlightRevision == 0 && s.completedRevision == s.requestedRevision;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace mgfx::nature
