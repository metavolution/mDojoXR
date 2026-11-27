#include "render/procedural2A/Room03mPresentation.h"
#include "render/procedural2A/Room03mRecipes.h"
#include "render/procedural2A/Room03mSharedFrames.h"
#include "mgfx/Engine.h"
#include "mgfx/scene/SceneDraw.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mdojo {
namespace {
std::uint32_t replayItems(const mgfx::scene::SceneHandle& handle) {
    if (handle.failedTextureDecodes || !handle.staticInstanceBuffer ||
        handle.staticOpaqueBatches.empty())
        throw std::runtime_error("Room03m requires complete opaque static adoption");
    for (const auto& object : handle.objects)
        if (!object.staticBatched || object.windSway || object.hasSkinning || object.translucent)
            throw std::runtime_error("Room03m contains an unsupported native object");
    std::uint64_t items = 0;
    for (const auto& batch : handle.staticOpaqueBatches) {
        if (batch.windSway || !batch.instanceCount || batch.meshIndex >= handle.meshes.size() ||
            !handle.meshes[batch.meshIndex] || batch.materialIndex >= handle.materials.size())
            throw std::runtime_error("Room03m invalid native batch");
        items += std::max(std::size_t(1), batch.chunkBounds.size());
    }
    if (items > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("Room03m native replay count overflow");
    return static_cast<std::uint32_t>(items);
}

struct SharedReplayCounts {
    std::uint32_t maxItems = 0;
    std::uint32_t maxBatches = 0;
    std::uint32_t residentBatches = 0;
};

SharedReplayCounts validateSharedReplay(const mgfx::scene::SceneHandle& handle,
                                       std::size_t frameCount,
                                       std::uint32_t remainingItems) {
    // These checks establish addressable CPU replay facts, not GPU completion.
    if (!frameCount || handle.meshes.size() != 1 || !handle.meshes[0] ||
        !handle.textures || handle.textures->size() != frameCount ||
        handle.materials.size() != frameCount || handle.objects.size() != frameCount ||
        handle.staticOpaqueBatches.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("Room03m invalid shared frame adoption");
    for (const auto& texture : *handle.textures)
        if (!texture) throw std::runtime_error("Room03m invalid shared frame adoption");
    (void)replayItems(handle);

    SharedReplayCounts counts;
    counts.residentBatches = static_cast<std::uint32_t>(handle.staticOpaqueBatches.size());
    std::size_t covered = 0;
    for (std::size_t i = 0; i < frameCount; ++i) {
        const auto& object = handle.objects[i];
        if (object.sourceObjectIndex != i || object.meshIndex != 0 ||
            object.materialIndex != i || !object.staticBatched || object.windSway ||
            object.hasSkinning || object.translucent ||
            !mgfx::scene::detail::hasBasicSceneObjectInputs(handle, object))
            throw std::runtime_error("Room03m invalid shared frame replay");
        const auto batches = mgfx::scene::detail::individualStaticReplayBatches(handle, object);
        if (batches.empty()) throw std::runtime_error("Room03m invalid shared frame replay");
        // Each retained range belongs to exactly one frame; all resident
        // batches must be accounted for before the private candidate is published.
        for (std::size_t j = 0; j < i; ++j) {
            const auto& previous = handle.objects[j];
            if (object.firstStaticBatch < previous.firstStaticBatch + previous.staticBatchCount &&
                previous.firstStaticBatch < object.firstStaticBatch + object.staticBatchCount)
                throw std::runtime_error("Room03m overlapping shared frame replay");
        }
        covered += batches.size();
        std::uint32_t items = 0;
        for (const auto& batch : batches) {
            if (batch.meshIndex != 0 || batch.materialIndex != i || batch.windSway ||
                batch.instanceCount != 1)
                throw std::runtime_error("Room03m invalid shared frame replay");
            const auto cost = std::max(std::size_t(1), batch.chunkBounds.size());
            if (cost > remainingItems - items)
                throw std::runtime_error("Room03m active native replay budget exceeded");
            items += static_cast<std::uint32_t>(cost);
        }
        counts.maxItems = std::max(counts.maxItems, items);
        counts.maxBatches = std::max(counts.maxBatches,
                                     static_cast<std::uint32_t>(batches.size()));
    }
    if (covered != handle.staticOpaqueBatches.size())
        throw std::runtime_error("Room03m incomplete shared frame replay");
    return counts;
}
} // namespace

Room03mPresentation::Room03mPresentation(mgfx::Engine& engine, const DojoVisualConfig& visual,
                                       std::string_view uri)
    : m_visual(visual) {
    // One admitted selection supplies both generation parameters and provenance.
    const auto prepared = prepareRoom03mRecipe(uri);
    const auto& recipe = prepared.recipe;
    const auto limits = room03mLimits(recipe);
    auto candidate = mgfx::proc2a::compileDigitalDojo(recipe, limits);
    if (!candidate)
        throw std::invalid_argument("Room03m preparation rejected: " + candidate.error().message);
    if (candidate->codeFrames.empty())
        throw std::runtime_error("Room03m code-rain sequence is empty");
    const bool sharedFrames = recipe.rain.columnFlow != mgfx::proc2a::CodeRainColumnFlow::Uniform;
    const auto frameCount = candidate->codeFrames.size();
    std::optional<mgfx::scene::Scene> sharedScene;
    if (sharedFrames)
        sharedScene.emplace(prepareRoom03mSharedFrames(candidate->codeFrames, recipe.rain.frameCount));
    m_report = std::move(candidate->report);
    m_layout = std::move(candidate->layout);
    m_framesPerSecond = candidate->framesPerSecond;

    m_architecture = engine.adopt(std::move(candidate->architecture));
    const auto architectureItems = replayItems(m_architecture);
    // Native replay counts actual adopted chunks, which CPU preflight cannot fix in advance.
    if (architectureItems > limits.drawCommands)
        throw std::runtime_error("Room03m active native replay budget exceeded");
    const auto remainingItems = limits.drawCommands - architectureItems;
    std::uint32_t maxCodeItems = 0;
    SharedReplayCounts sharedCounts;
    if (sharedFrames) {
        m_sharedCodeFrames.emplace(engine.adopt(*sharedScene));
        sharedCounts = validateSharedReplay(*m_sharedCodeFrames, frameCount, remainingItems);
        maxCodeItems = sharedCounts.maxItems;
        m_sharedFrameCount = frameCount;
    } else {
        m_codeFrames.reserve(candidate->codeFrames.size());
        for (auto& frame : candidate->codeFrames) {
            m_codeFrames.push_back(engine.adopt(std::move(frame)));
            const auto frameItems = replayItems(m_codeFrames.back());
            if (frameItems > remainingItems)
                throw std::runtime_error("Room03m active native replay budget exceeded");
            maxCodeItems = std::max(maxCodeItems, frameItems);
        }
    }
    m_replayItems = architectureItems + maxCodeItems;

    auto& f = m_facts;
    const auto& r = m_report;
    f.uri = prepared.canonicalUri;
    f.recipeSha256 = r.recipeSha256; f.modulesSha256 = r.modulesSha256;
    f.budgetSha256 = r.budgetSha256; f.layoutSha256 = r.layoutSha256;
    f.outputSha256 = r.outputSha256; f.animationSha256 = r.animationSha256;
    f.textureSha256 = r.textureSha256;
    f.uniqueTriangles = r.uniqueTriangles; f.expandedTriangles = r.expandedTriangles;
    f.instances = r.instances; f.materials = r.materials;
    f.textureBytes = r.textureBytes; f.transientBytes = r.transientBytes; f.work = r.work;
    f.codeFrameCount = static_cast<std::uint32_t>(frameCount);
    f.framesPerSecond = m_framesPerSecond;
    f.architectureBatches = static_cast<std::uint32_t>(m_architecture.staticOpaqueBatches.size());
    std::uint64_t residentCodeMeshes = 0;
    for (const auto& frame : m_codeFrames) {
        const auto count = static_cast<std::uint32_t>(frame.staticOpaqueBatches.size());
        f.maxCodeBatches = std::max(f.maxCodeBatches, count);
        f.residentCodeBatches += count;
        for (const auto& mesh : frame.meshes)
            if (mesh) ++residentCodeMeshes;
    }
    if (sharedFrames) {
        f.maxCodeBatches = sharedCounts.maxBatches;
        f.residentCodeBatches = sharedCounts.residentBatches;
        // Shared adoption already established that its sole mesh is live.
        residentCodeMeshes = m_sharedCodeFrames->meshes.size();
    }
    // Count adopted owners, never infer residency from recipe/CPU triangle facts.
    // Check the route's shape before exposing a generation-v2 attribution.
    if (!residentCodeMeshes || residentCodeMeshes > std::numeric_limits<std::uint32_t>::max() ||
        residentCodeMeshes != (sharedFrames ? std::size_t(1) : frameCount))
        throw std::runtime_error("Room03m native code residency mismatch");
    f.codeResidency = Room03mCodeResidency{
        sharedFrames ? Room03mCodeReplayMode::SharedPanelScene
                     : Room03mCodeReplayMode::SeparateFrameScenes,
        static_cast<std::uint32_t>(residentCodeMeshes)};
    f.activeReplayItems = m_replayItems; f.replayItemLimit = limits.drawCommands;

    m_room.summary.sourcePath = prepared.canonicalUri;
    m_visual.hexGlow = m_visual.ledBars = m_visual.starfield = m_visual.animated = false;
    m_visual.starCount = m_visual.nebulaCount = 0;
    // Generated-content hashes live in Room03mFacts. No SceneStyle override was
    // applied; its separate publication identity still needs a valid empty seal.
    m_style = makeDojoStylePublicationIdentity({}, 0);

    m_architectureDraws = std::make_unique<mgfx::scene::StaticSceneDrawCache>(m_architecture, true);
    m_codeDraws.reserve(m_codeFrames.size());
    for (const auto& frame : m_codeFrames)
        m_codeDraws.push_back(std::make_unique<mgfx::scene::StaticSceneDrawCache>(frame, true));
}

SceneAdoptionFacts Room03mPresentation::sceneAdoptionFacts() const {
    SceneAdoptionFacts result;
    result.requestedRoom = result.effectiveRoom = "room03m";
    result.requestedProceduralUri = m_facts.uri;
    result.roomAdopted = true;
    result.room03m = m_facts;
    return result;
}

Room01sVisualIdentity Room03mPresentation::visualIdentity() const noexcept {
    Room01sVisualIdentity result;
    result.floorUnlit = true;
    return result; // successor animation/floor identity belongs to Room03mFacts
}

void Room03mPresentation::draw(mgfx::Drawable& draw, float seconds,
                             const mgfx::math::mat4& world) const {
    draw.drawStaticScene(*m_architectureDraws, world);
    if (m_sharedCodeFrames) {
        const auto frame = room03mCodeFrame(seconds, m_framesPerSecond, m_sharedFrameCount);
        if (!mgfx::scene::drawSceneObject(draw, *m_sharedCodeFrames, frame, world))
            throw std::runtime_error("Room03m shared frame replay unavailable");
        return;
    }
    const auto frame = room03mCodeFrame(seconds, m_framesPerSecond, m_codeDraws.size());
    draw.drawStaticScene(*m_codeDraws[frame], world);
}
} // namespace mdojo
