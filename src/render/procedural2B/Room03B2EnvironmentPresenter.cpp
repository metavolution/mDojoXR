#include "render/procedural2B/Room03B2EnvironmentPresenter.h"
#include "app/Room04b1RecipeGrammar.h"
#include "app/Room05cRecipeGrammar.h"
#include "app/Proc2BRoomPolicy.h"
#include "app/Room04b2RecipeGrammar.h"
#include "app/Room04b3RecipeGrammar.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/core/GenerationPolicy.h"
#include "mgfx/procedural2B/core/ReplayPartition.h"
#include "mgfx/procedural2B/core/ReplayUploadBudget.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/worlds/ArchiveStarfieldWall.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneImageResidency.h"
#include "mgfx/scene/SceneReplayItemCount.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Mesh.h"
#include "render/DojoStylePublicationIdentity.h"
#include "render/procedural2B/Room03B2Composition.h"
#include "render/procedural2B/Room03B2ReplayAdmission.h"
#include "render/procedural2B/Room03BSceneCompaction.h"

namespace mdojo {
namespace {

void addCount(std::size_t& total, std::size_t value) {
    if (value > std::numeric_limits<std::size_t>::max() - total)
        throw std::overflow_error("Room03B2 replay item count overflow");
    total += value;
}

struct LivingSlice {
    mgfx::scene::SceneHandle handle;
    mgfx::procedural2B::LivingPhaseChannel channel;
};

// StaticSceneDrawCache borrows staticHandle; keep this object at a stable
// address and declare the cache after the handle so it is destroyed first.
struct DomainOwner {
    mgfx::scene::SceneHandle staticHandle;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> staticDraws;
    std::optional<mgfx::scene::SceneHandle> dynamicHandle;
    std::vector<LivingSlice> living;
    std::optional<std::size_t> starfieldLayer;
    DomainOwner() = default;
    DomainOwner(const DomainOwner&) = delete;
    DomainOwner& operator=(const DomainOwner&) = delete;
};

// All handles are still alive when this runs, so Buffer object addresses are
// stable identity tokens even when several meshes share the same owner.
std::size_t retainedBufferRequestedBytes(const std::vector<std::unique_ptr<DomainOwner>>& domains) {
    std::unordered_set<const mgfx::vk::Buffer*> seen;
    std::size_t total = 0;
    const auto count = [&](const std::shared_ptr<mgfx::vk::Buffer>& buffer) {
        if (!buffer || !seen.insert(buffer.get()).second) return;
        const auto bytes = buffer->size();
        if (bytes > std::numeric_limits<std::size_t>::max() ||
            static_cast<std::size_t>(bytes) > std::numeric_limits<std::size_t>::max() - total)
            throw std::overflow_error("Room03B2 retained buffer byte count overflow");
        total += static_cast<std::size_t>(bytes);
    };
    const auto inspect = [&](const mgfx::scene::SceneHandle& handle) {
        for (const auto& mesh : handle.meshes) {
            if (!mesh) continue;
            count(mesh->vertexBufferOwner());
            count(mesh->indexBufferOwner());
        }
        count(handle.staticInstanceBuffer);
        const auto requireOwnedReplayMesh = [&](std::size_t index) {
            if (index >= handle.meshes.size() || !handle.meshes[index] ||
                handle.meshes[index]->chunks().empty()) return;
            const auto& mesh = *handle.meshes[index];
            if (!mesh.vertexBufferOwner() || !mesh.indexBufferOwner())
                throw std::runtime_error("Room03B2 replay mesh has unaccounted buffer ownership");
        };
        for (const auto& batch : handle.staticOpaqueBatches)
            if (batch.instanceCount) requireOwnedReplayMesh(batch.meshIndex);
        for (const auto& object : handle.objects)
            if (!object.staticBatched) requireOwnedReplayMesh(object.meshIndex);
    };
    for (const auto& domain : domains) {
        inspect(domain->staticHandle);
        if (domain->dynamicHandle) inspect(*domain->dynamicHandle);
        for (const auto& slice : domain->living) inspect(slice.handle);
    }
    return total;
}

void requireDecoded(const mgfx::scene::SceneHandle& handle, const std::string& domain) {
    if (handle.failedTextureDecodes != 0u)
        throw std::runtime_error("Room03B2 texture decode failure in domain " + domain);
}

void requireStaticReplayBacking(const mgfx::scene::SceneHandle& handle,
                                const std::string& domain, bool required) {
    if (required && !handle.staticOpaqueBatches.empty() && !handle.staticInstanceBuffer)
        throw std::runtime_error("Room03B2 required domain has no native static instance buffer: " + domain);
}

// The Flow domain consists of exactly two rigid, uninstanced source objects.
// Adoption may merge them into one or more static batches, so source-object
// ranges alone cannot establish that both instances reached the replay buffer.
void requireAdoptedFlowPlacements(const mgfx::scene::Scene& source,
                                  const mgfx::scene::SceneHandle& handle,
                                  mgfx::procedural2B::worlds::WorldPreset preset) {
    using mgfx::procedural2B::worlds::WorldPreset;
    const bool bridge = preset == WorldPreset::FlowBridge;
    if ((!bridge && preset != WorldPreset::FlowSanctuary) || source.objects.size() != 2 || handle.objects.size() != 2 ||
        source.objects[0].name != (bridge ? "flow_bridge_left" : "flow_sanctuary_left") ||
        source.objects[1].name != (bridge ? "flow_bridge_right" : "flow_sanctuary_right") ||
        !handle.staticInstanceBuffer || handle.staticOpaqueBatches.empty())
        throw std::runtime_error("Flow room requires two adopted Flow placements");
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& input = source.objects[i];
        const auto& adopted = handle.objects[i];
        if (!input.instanceTransforms.empty() || !input.instanceAttributes.empty() ||
            !adopted.staticBatched || adopted.sourceObjectIndex != i ||
            input.mesh < 0 || input.material < 0 ||
            adopted.meshIndex != static_cast<std::size_t>(input.mesh) ||
            adopted.materialIndex != static_cast<std::size_t>(input.material) ||
            adopted.transform != input.transform)
            throw std::runtime_error("Flow room Flow placement was not retained by native adoption");
    }
    const auto& first = handle.objects.front();
    if (first.meshIndex >= handle.meshes.size() || !handle.meshes[first.meshIndex] ||
        handle.meshes[first.meshIndex]->chunks().empty() ||
        handle.objects[1].meshIndex != first.meshIndex ||
        handle.objects[1].materialIndex != first.materialIndex)
        throw std::runtime_error("Flow room Flow placements lack their shared native mesh");
    std::size_t instances = 0;
    for (const auto& batch : handle.staticOpaqueBatches) {
        if (batch.meshIndex != first.meshIndex || batch.materialIndex != first.materialIndex ||
            batch.instanceCount > 2 - instances)
            throw std::runtime_error("Flow room Flow static batch does not match its placements");
        instances += batch.instanceCount;
    }
    if (instances != 2)
        throw std::runtime_error("Flow room requires two replayable Flow instances");
}

class Room03B2EnvironmentPresenter final : public IEnvironmentPresenter {
public:
    Room03B2EnvironmentPresenter(mgfx::Engine& engine, const std::string& uri,
                                 const DojoVisualConfig& visual,
                                 const DojoSceneProfile& profile)
        : m_visual(visual), m_styleIdentity(makeDojoStylePublicationIdentity({}, 0)) {
        m_visual.hexGlow = false;
        m_visual.ledBars = false;
        m_visual.starfield = false;
        m_visual.animated = false;
        m_visual.starCount = 0;
        m_visual.nebulaCount = 0;

        const bool unlit = engine.config().texturedUnlitMaterials &&
                           engine.config().inlineUnlitMaterials;
        auto compiled = procedural2B::compileRoom03B2Composition(uri, profile, unlit);
        m_facts = compiled.facts;
        m_facts.replayItems = 0;
        m_facts.staticBatches = 0;
        m_facts.dynamicBatches = 0;
        m_facts.livingGroups = 0;
        m_recipe = compiled.effective;
        m_roomAsset.summary.sourcePath = m_facts.uri;
        const auto& policy = compiled.composition.plan.policy;
        m_facts.replayItemLimit = policy.maxReplayItems;
        mgfx::procedural2B::ReplayUploadBudget uploadBudget(policy);
        mgfx::scene::SceneImageResidency imageResidency(uploadBudget.textureByteLimit());
        m_facts.nativeTextureByteLimit = imageResidency.byteLimit();
        const auto countImages = [&](const mgfx::scene::SceneHandle& handle) {
            m_facts.nativeTextureBytes = imageResidency.admit(handle);
        };
        m_domains.reserve(compiled.composition.domains.size());
        for (std::size_t domainIdx = 0; domainIdx < compiled.composition.domains.size(); ++domainIdx) {
            const auto& domain = compiled.composition.domains[domainIdx];
            const auto descriptor = std::find_if(compiled.composition.plan.domains.begin(),
                compiled.composition.plan.domains.end(), [&](const auto& candidate) {
                    return candidate.id == domain.id && candidate.kind == domain.kind;
                });
            if (descriptor == compiled.composition.plan.domains.end())
                throw std::runtime_error("Room03B2 adopted domain is absent from the prepared plan");
            const std::size_t replayBeforeDomain = m_facts.replayItems;
            const auto& scene = domain.world.scene;
            auto partition = mgfx::procedural2B::partitionReplay(domain.world, &policy);
            constexpr auto kOptPolicy = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
            const bool allowSpatialTuning =
                domain.kind != mgfx::procedural2B::worlds::DomainKind::FlowInserts;
            mgfx::scene::applySpatialOptimizationToPartition(
                partition, allowSpatialTuning, kOptPolicy);
            if (partition.livingGroups.size() > policy.maxLivingGroups - m_facts.livingGroups)
                throw std::runtime_error("Room03B2 living group allowance exceeded");
            // All logical upload costs for this domain are admitted before
            // creating any of its native handles; no whole-world staging.
            uploadBudget.admitPartition(partition);
            // These limits depend only on immutable channel/recipe values.
            // Refuse the whole domain before uploading its static/dynamic parts.
            for (const auto& group : partition.livingGroups) {
                const auto& channel = group.channel;
                const double base = std::max({channel.baseEmissive.x, channel.baseEmissive.y,
                                              channel.baseEmissive.z});
                const double amplitude = static_cast<double>(channel.pulseAmplitude) * m_recipe.intensity;
                if (amplitude < 0.0 || amplitude > std::numeric_limits<float>::max() ||
                    (base > 0.0 && 1.0 + amplitude / base > std::numeric_limits<float>::max()))
                    throw std::invalid_argument("Room03B2 living modulation exceeds representable range");
            }
            // partitionReplay has checked every object reference before these
            // indexed reads. A validation receipt alone cannot authorize reads
            // from the mutable Scene containers. Facts describe referenced content.
            for (const auto& object : scene.objects) {
                const auto& mesh = scene.meshes[static_cast<std::size_t>(object.mesh)];
                const auto& material = scene.materials[static_cast<std::size_t>(object.material)];
                auto& caps = m_roomAsset.visualCapabilities;
                caps.hasVertexUVs |= mesh.sourceHasUv0 || mesh.preparedHasUv0;
                caps.hasVertexColors |= mesh.sourceHasColors;
                caps.hasPBRMetallicRoughness |= !material.unlit;
                caps.hasBaseColorTexture |= material.baseColor != mgfx::scene::kNoTexture;
                caps.hasMetallicRoughnessTexture |= material.metallicRoughness != mgfx::scene::kNoTexture;
                caps.hasNormalTexture |= material.normal != mgfx::scene::kNoTexture;
                caps.hasEmissiveTexture |= material.emissive != mgfx::scene::kNoTexture;
                caps.hasUnlit |= material.unlit;
            }
            m_lights.insert(m_lights.end(), scene.lights.begin(), scene.lights.end());
            if (scene.atmosphereAuthored && !m_atmosphere) m_atmosphere = scene.atmosphere;
            auto owner = std::make_unique<DomainOwner>();
            if (compiled.composition.plan.intent.preset ==
                    mgfx::procedural2B::worlds::WorldPreset::ArchiveCyanGrid &&
                domain.kind == mgfx::procedural2B::worlds::DomainKind::Sky)
                owner->starfieldLayer = mgfx::procedural2B::worlds::archiveStarfieldLayer(domain.id);
            // Allocate the known living container before this domain's first
            // native adoption. Handles themselves remain privately constructed.
            owner->living.reserve(partition.livingGroups.size());
            if (!partition.staticScene.objects.empty()) {
                owner->staticHandle = engine.adopt(partition.staticScene);
                countImages(owner->staticHandle);
                requireDecoded(owner->staticHandle, domain.id);
                if (allowSpatialTuning) {
                    const std::size_t remainingDomains =
                        compiled.composition.domains.size() - 1u - domainIdx;
                    const std::size_t dynamicEstimate =
                        partition.dynamicScene.objects.empty() ? 0u : 24u;
                    const std::size_t reserve =
                        dynamicEstimate + partition.livingGroups.size() * 4u + remainingDomains * 40u;
                    mgfx::scene::applySpatialStaticReplayBudget(
                        owner->staticHandle, m_facts.replayItems, reserve,
                        policy.maxReplayItems,
                        [](const mgfx::scene::SceneHandle& handle) {
                            return mgfx::scene::countSceneReplayItems(handle);
                        },
                        kOptPolicy);
                }
                owner->staticDraws.emplace(owner->staticHandle, true);
                requireStaticReplayBacking(owner->staticHandle, domain.id, descriptor->required);
                addCount(m_facts.staticBatches, owner->staticHandle.staticOpaqueBatches.size());
                procedural2B::admitRoom03B2ReplayIncrement(
                    policy, m_facts.replayItems, m_facts.livingGroups,
                    mgfx::scene::countSceneReplayItems(owner->staticHandle), false, domain.id, "static");
            }
            if (!partition.dynamicScene.objects.empty()) {
                owner->dynamicHandle.emplace(engine.adopt(partition.dynamicScene));
                countImages(*owner->dynamicHandle);
                requireDecoded(*owner->dynamicHandle, domain.id);
                requireStaticReplayBacking(*owner->dynamicHandle, domain.id, descriptor->required);
                for (const auto& batch : owner->dynamicHandle->staticOpaqueBatches) {
                    if (batch.meshIndex < owner->dynamicHandle->meshes.size() &&
                        batch.materialIndex < owner->dynamicHandle->materials.size() &&
                        owner->dynamicHandle->meshes[batch.meshIndex] && batch.instanceCount)
                        addCount(m_facts.dynamicBatches, 1);
                }
                for (const auto& object : owner->dynamicHandle->objects) {
                    if (!object.staticBatched && object.meshIndex < owner->dynamicHandle->meshes.size() &&
                        owner->dynamicHandle->meshes[object.meshIndex] &&
                        !owner->dynamicHandle->meshes[object.meshIndex]->chunks().empty())
                        addCount(m_facts.dynamicBatches, 1);
                }
                procedural2B::admitRoom03B2ReplayIncrement(
                    policy, m_facts.replayItems, m_facts.livingGroups,
                    mgfx::scene::countSceneReplayItems(*owner->dynamicHandle), false, domain.id, "dynamic");
            }
            for (const auto& group : partition.livingGroups) {
                LivingSlice slice{engine.adopt(group.scene), group.channel};
                countImages(slice.handle);
                requireDecoded(slice.handle, domain.id);
                requireStaticReplayBacking(slice.handle, domain.id, descriptor->required);
                procedural2B::admitRoom03B2ReplayIncrement(
                    policy, m_facts.replayItems, m_facts.livingGroups,
                    mgfx::scene::countSceneReplayItems(slice.handle), true, domain.id, "living",
                    owner->living.size());
                owner->living.push_back(std::move(slice));
            }
            if (descriptor->required && m_facts.replayItems == replayBeforeDomain)
                throw std::runtime_error("Room03B2 required domain has no native replayable content: " + domain.id);
            if (domain.kind == mgfx::procedural2B::worlds::DomainKind::FlowInserts) {
                if (!partition.dynamicScene.objects.empty() || !partition.livingGroups.empty() ||
                    !owner->staticDraws)
                    throw std::runtime_error("Flow room Flow placements must use static replay");
                requireAdoptedFlowPlacements(partition.staticScene, owner->staticHandle,
                    compiled.composition.plan.intent.preset);
            }
            if (domain.kind == mgfx::procedural2B::worlds::DomainKind::Court) m_court = owner.get();
            if (domain.kind == mgfx::procedural2B::worlds::DomainKind::Architecture) m_architecture = owner.get();
            m_domains.push_back(std::move(owner));
        }
        mgfx::procedural2B::admitGenerationReplay(policy, m_facts.replayItems, m_facts.livingGroups);
        if (m_facts.replayItems == 0)
            throw std::runtime_error("Room03B2 contains no replayable geometry");
        const auto uploads = uploadBudget.summary();
        m_facts.logicalReplayUploads = {
            uploads.geometryBytes, uploads.textureBytes, uploads.instanceBytes,
            uploads.maxAdoptionStagingBytes, uploads.geometryByteLimit, uploads.textureByteLimit,
            uploads.instanceByteLimit, uploads.stagingByteLimit};
        m_facts.nativeRetainedBufferRequestedBytes = retainedBufferRequestedBytes(m_domains);
        if (uploads.instanceBytes > std::numeric_limits<std::size_t>::max() - uploads.geometryBytes ||
            m_facts.nativeRetainedBufferRequestedBytes > uploads.geometryBytes + uploads.instanceBytes)
            throw std::runtime_error("Room03B2 retained buffer requests exceed logical upload accounting");
        m_roomAsset.valid = true;
    }

    void draw(mgfx::Drawable& draw, float /* sourceTime */,
              const mgfx::math::mat4& worldFromAuthored) const override {
        const mgfx::procedural2B::surfaces::LivingPresentationControls livingControls{
            .animate = m_recipe.animate,
            .breathing = m_recipe.breathing,
            .pulse = m_recipe.pulse,
            .speed = m_recipe.speed,
            .intensity = m_recipe.intensity,
            .pulsePath = m_recipe.pulsePath == room03b2::PulsePath::PingPong
                ? mgfx::procedural2B::surfaces::LivingPulsePath::PingPong
                : mgfx::procedural2B::surfaces::LivingPulsePath::Loop,
        };
        for (const auto& domain : m_domains) {
            if (!domain->staticDraws) continue;
            auto worldFromDomain = worldFromAuthored;
            if (domain->starfieldLayer) {
                const auto offset = mgfx::procedural2B::worlds::evaluateArchiveStarfieldOffset(
                    *domain->starfieldLayer, draw.precisePresentationTimeSeconds());
                worldFromDomain = glm::translate(worldFromAuthored, offset);
            }
            draw.drawStaticScene(*domain->staticDraws, worldFromDomain);
        }
        for (const auto& domain : m_domains) {
            if (domain->dynamicHandle)
                mgfx::scene::drawSceneHandle(draw, *domain->dynamicHandle, worldFromAuthored);
        }
        for (const auto& domain : m_domains) {
            for (const auto& slice : domain->living) {
                const auto animation = mgfx::procedural2B::surfaces::evaluateLivingPresentation(
                    slice.channel, draw.precisePresentationTimeSeconds(), livingControls);
                mgfx::scene::drawSceneHandle(draw, slice.handle, worldFromAuthored,
                    mgfx::math::vec4(1.0f), animation.emissiveScale, true, animation.arcLengthPulse);
            }
        }
    }

    [[nodiscard]] const LoadedAsset& roomAsset() const noexcept override { return m_roomAsset; }
    [[nodiscard]] SceneAdoptionFacts sceneAdoptionFacts() const override {
        SceneAdoptionFacts result{};
        const auto* descriptor = findProc2BModernRoomByUri(m_facts.requestedUri);
        if (!descriptor) throw std::runtime_error("adopted Proc2B room has no product descriptor");
        result.requestedRoom = descriptor->workloadId;
        result.effectiveRoom = descriptor->workloadId;
        result.requestedProceduralUri = m_facts.requestedUri;
        result.roomAdopted = m_roomAsset.valid;
        result.room03b2 = m_facts;
        if (m_architecture && !m_architecture->staticHandle.meshes.empty()) {
            const auto& room = m_architecture->staticHandle;
            result.roomTextureSampling = room.textureSampling;
            result.roomMaterialTextures = room.materialTextureAssignments;
            result.roomTextureContent = room.textureContent;
        }
        if (m_court && !m_court->staticHandle.meshes.empty()) {
            const auto& deck = m_court->staticHandle;
            result.deckTextureSampling = deck.textureSampling;
            result.deckMaterialTextures = deck.materialTextureAssignments;
            result.deckTextureContent = deck.textureContent;
        }
        return result;
    }
    [[nodiscard]] const DojoVisualConfig& visualConfig() const noexcept override { return m_visual; }
    [[nodiscard]] Room01sVisualIdentity visualIdentity() const noexcept override { return {}; }
    [[nodiscard]] const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept override { return m_styleIdentity; }
    [[nodiscard]] std::uint32_t transmissiveCrystalCount() const noexcept override { return 0; }
    [[nodiscard]] const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept override { return m_lights; }
    [[nodiscard]] const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept override { return m_atmosphere; }
    [[nodiscard]] std::optional<mgfx::pbr::Weather> proceduralWeather() const noexcept override {
        mgfx::pbr::Weather weather{};
        weather.windSpeed = m_recipe.animate ? std::clamp(m_recipe.wind, 0.0f, 1.0f) * mgfx::math::kMaxAdmittedWindSpeed : 0.0f;
        return weather;
    }

private:
    LoadedAsset m_roomAsset{};
    DojoVisualConfig m_visual{};
    DojoStylePublicationIdentity m_styleIdentity{};
    room03b2::Recipe m_recipe{};
    Room03B2Facts m_facts{};
    std::vector<std::unique_ptr<DomainOwner>> m_domains;
    const DomainOwner* m_court = nullptr;
    const DomainOwner* m_architecture = nullptr;
    std::vector<mgfx::pbr::LightDescriptor> m_lights;
    std::optional<mgfx::pbr::Atmosphere> m_atmosphere;
};

} // namespace

std::unique_ptr<IEnvironmentPresenter> makeRoom03B2EnvironmentPresenter(
    DojoAssetLibrary&, mgfx::Engine& engine, const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual, const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy&) {
    return std::make_unique<Room03B2EnvironmentPresenter>(engine, roomAssetPath, requestedVisual, profile);
}

} // namespace mdojo
