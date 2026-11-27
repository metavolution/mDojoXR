#include "render/procedural2B/Proc2BEnvironmentPresenter.h"

#include <array>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/scene/SceneDraw.h"
#include "render/DojoStylePublicationIdentity.h"
#include "render/procedural2B/Room03BAdmission.h"
#include "render/procedural2B/Room03BComposition.h"

namespace mdojo {

namespace {

class Proc2BEnvironmentPresenter final : public IEnvironmentPresenter {
public:
    Proc2BEnvironmentPresenter(mgfx::Engine& engine,
                               const std::string& roomAssetPath,
                               const DojoVisualConfig& requestedVisual,
                               const DojoSceneProfile& profile)
        : m_visual(requestedVisual),
          m_styleIdentity(makeDojoStylePublicationIdentity({}, 0)) {
        // Room03B synthesizes its own enclosed 6-bay architecture, garden, floor,
        // lighting, and 3-tint atmosphere exclusively via `mGFX::procedural2B`:
        m_visual.hexGlow = false;
        m_visual.ledBars = false;
        m_visual.starfield = false;
        m_visual.animated = false;
        m_visual.starCount = 0;
        m_visual.nebulaCount = 0;

        const bool allowSelectiveUnlit =
            engine.config().texturedUnlitMaterials &&
            engine.config().inlineUnlitMaterials;
        auto compiled = procedural2B::compileRoom03BComposition(
            roomAssetPath, profile, allowSelectiveUnlit);
        m_parsed = compiled.parsed;
        m_requestedUri = resolveRoom03BUri(roomAssetPath);
        m_tier = compiled.tier;
        m_facts = compiled.facts;
        m_roomAsset.summary.sourcePath = m_parsed.canonicalUri;

        // Collect authored sanctuary lights & atmosphere from the architecture domain:
        m_proceduralLights = compiled.architecture.scene.lights;
        if (compiled.architecture.scene.atmosphereAuthored) {
            m_proceduralAtmosphere = compiled.architecture.scene.atmosphere;
        }

        // Merge `floor -> architecture -> garden` into ONE unified static `SceneHandle`
        // (`floor -> arch -> garden` order for Early-Z / LRZ) and ONE unified `windHandle`
        // so `DomainTextureArrayPlanner` coalesces `OpaqueUnlitTextured` & `CorePbr`
        // across all 3 domains, while L3 living conduits merge into <= 4 phase buckets.
        std::array<procedural2B::Room03BPendingLivingGroup, 4> pendingLiving{};
        auto mergedPlan = procedural2B::buildRoom03BUnifiedMergedScenes(
            compiled.floor, compiled.architecture, compiled.garden,
            pendingLiving, allowSelectiveUnlit, 9.0f, "procedural2B://room03b");
        m_unifiedStatic.adoptStaticAndWindScenes(
            engine, "unified", mergedPlan.staticScene, mergedPlan.windScene);
        m_livingSlices = procedural2B::adoptRoom03BLivingPhaseBuckets(engine, pendingLiving);

        m_floorProvenance = procedural2B::extractDomainProvenanceSlice(
            m_unifiedStatic.staticHandle,
            mergedPlan.staticMaterialDomains,
            mergedPlan.staticTextureDomains,
            procedural2B::Room03BDomainId::Floor);
        m_archProvenance = procedural2B::extractDomainProvenanceSlice(
            m_unifiedStatic.staticHandle,
            mergedPlan.staticMaterialDomains,
            mergedPlan.staticTextureDomains,
            procedural2B::Room03BDomainId::Architecture);

        std::size_t livingReplayItems = 0;
        for (const auto& ls : m_livingSlices) {
            livingReplayItems += ls.replayItems;
        }
        const std::size_t nonStaticReplayItems =
            m_unifiedStatic.windReplayItems + livingReplayItems;
        const std::array<procedural2B::Room03BAdoptedDomainSlice*, 1> adoptedDomains = {
            &m_unifiedStatic};
        procedural2B::enforceRoom03BReplayItemBudget(
            adoptedDomains, nonStaticReplayItems, kRoom03BReplayItemLimit);

        m_facts.staticBatches = m_unifiedStatic.staticBatches;
        m_facts.windSwayBatches = m_unifiedStatic.windBatches;
        m_facts.replayItems =
            m_unifiedStatic.staticReplayItems + nonStaticReplayItems;
        m_facts.replayItemLimit = kRoom03BReplayItemLimit;

        if (m_facts.staticBatches < 1u ||
            m_facts.replayItems == 0u ||
            m_facts.replayItems > m_facts.replayItemLimit) {
            throw std::runtime_error(
                "Room03B unified sanctuary replay budget exceeded or incomplete (" +
                std::to_string(m_facts.replayItems) + "/" +
                std::to_string(m_facts.replayItemLimit) + " items, " +
                std::to_string(m_facts.staticBatches) + " static batches)");
        }

        std::printf(
            "[mdojoxr] Procedural 2B Room03B unified sanctuary active "
            "(%s, world=%s, tier=%s, %.1f ms, aesthetic=%.2f): "
            "uniqueTris=%zu expandedTris=%zu instances=%zu tex=%.2f MiB "
            "materials=%zu [unlit=%u corePbr=%u extPbr=%u] "
            "unified[mats=%zu->%zu(unlit=%zu,pbr=%zu) tex=%zu->%zu arrayGroups=%zu farObjs=%zu nearObjs=%zu] "
            "replay=%zu/%zu [staticBatches=%zu windBatches=%zu livingSlices=%zu] "
            "sha256=%s\n",
            m_facts.uri.c_str(),
            m_facts.worldVariant.c_str(),
            m_facts.tierName.c_str(),
            m_facts.compileMs,
            static_cast<double>(m_facts.aestheticScore),
            m_facts.uniqueTriangles,
            m_facts.expandedTriangles,
            m_facts.instances,
            static_cast<double>(m_facts.textureBytes) / (1024.0 * 1024.0),
            m_facts.materials,
            m_facts.texturedUnlitMaterials,
            m_facts.corePbrMaterials,
            m_facts.extendedPbrMaterials,
            mergedPlan.stats.staticMaterialsBefore,
            mergedPlan.stats.staticMaterialsAfter,
            mergedPlan.stats.unlitMaterialsAfter,
            mergedPlan.stats.pbrMaterialsAfter,
            mergedPlan.stats.staticTexturesBefore,
            mergedPlan.stats.staticTexturesAfter,
            m_unifiedStatic.staticHandle.domainArrayMaterials.size(),
            mergedPlan.stats.promotedFarObjects,
            mergedPlan.stats.preservedNearObjects,
            m_facts.replayItems,
            m_facts.replayItemLimit,
            m_facts.staticBatches,
            m_facts.windSwayBatches,
            m_livingSlices.size(),
            m_facts.outputSha256.c_str());
    }

    void draw(mgfx::Drawable& draw,
              float presentationTimeSeconds,
              const mgfx::math::mat4& worldFromAuthored) const override {
        // 1. Early-Z / LRZ occluder-first unified static opaque replay (floor -> arch -> garden):
        if (m_unifiedStatic.staticDraws) {
            draw.drawStaticScene(*m_unifiedStatic.staticDraws, worldFromAuthored);
        } else if (!m_unifiedStatic.staticHandle.meshes.empty()) {
            mgfx::scene::drawSceneHandle(
                draw, m_unifiedStatic.staticHandle, worldFromAuthored);
        }

        // 2. GPU-instanced wind-swaying botanical foliage (bonsai pads, bamboo leaves, ferns):
        if (m_unifiedStatic.windHandle.has_value()) {
            mgfx::scene::drawSceneHandle(
                draw, *m_unifiedStatic.windHandle, worldFromAuthored);
        }

        // 3. Phase-bucketed L3 living conduits, mycelium hyphae & holocrons (`ArcLengthPulseParams`):
        for (const auto& slice : m_livingSlices) {
            const float strength = mgfx::procedural2B::surfaces::evaluateLivingChannelStrength(
                slice.channel, presentationTimeSeconds);
            const auto pulse = mgfx::procedural2B::surfaces::evaluateLivingArcLengthPulse(
                slice.channel, presentationTimeSeconds);
            mgfx::scene::drawSceneHandle(
                draw, slice.handle, worldFromAuthored, mgfx::math::vec4(1.0f),
                strength, true, pulse);
        }
    }

    [[nodiscard]] const LoadedAsset& roomAsset() const noexcept override { return m_roomAsset; }

    [[nodiscard]] SceneAdoptionFacts sceneAdoptionFacts() const override {
        SceneAdoptionFacts facts{};
        facts.requestedRoom = "room03b";
        facts.effectiveRoom = "room03b";
        facts.requestedProceduralUri = m_requestedUri;
        const bool hasUnifiedStatic = !m_unifiedStatic.staticHandle.meshes.empty();
        facts.roomAdopted = hasUnifiedStatic;
        facts.room03b = m_facts;

        // Pair room (`architecture`) and owned deck (`floor`) sampling/content slices
        // from the unified static SceneHandle so `SceneWorkloadIdentityJson` receives
        // complete room + deck provenance:
        if (hasUnifiedStatic) {
            facts.roomTextureSampling = m_archProvenance.textureSampling;
            facts.deckTextureSampling = m_floorProvenance.textureSampling;
            facts.roomMaterialTextures = m_archProvenance.materialTextureAssignments;
            facts.deckMaterialTextures = m_floorProvenance.materialTextureAssignments;
            facts.roomTextureContent = m_archProvenance.textureContent;
            facts.deckTextureContent = m_floorProvenance.textureContent;
        }
        return facts;
    }

    [[nodiscard]] const DojoVisualConfig& visualConfig() const noexcept override { return m_visual; }
    [[nodiscard]] Room01sVisualIdentity visualIdentity() const noexcept override { return {}; }
    [[nodiscard]] const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept override {
        return m_styleIdentity;
    }
    [[nodiscard]] std::uint32_t transmissiveCrystalCount() const noexcept override { return 0u; }
    [[nodiscard]] const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept override {
        return m_proceduralLights;
    }
    [[nodiscard]] const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept override {
        return m_proceduralAtmosphere;
    }

private:
    LoadedAsset m_roomAsset{};
    DojoVisualConfig m_visual{};
    DojoStylePublicationIdentity m_styleIdentity{};
    procedural2B::Room03BParsedRecipe m_parsed{};
    std::string m_requestedUri;
    mgfx::procedural2B::PerformanceTier m_tier = mgfx::procedural2B::PerformanceTier::Med;
    Room03BFacts m_facts{};

    procedural2B::Room03BAdoptedDomainSlice m_unifiedStatic{};
    procedural2B::Room03BDomainProvenanceSlice m_floorProvenance{};
    procedural2B::Room03BDomainProvenanceSlice m_archProvenance{};
    std::vector<procedural2B::Room03BLivingPhaseSlice> m_livingSlices{};

    std::vector<mgfx::pbr::LightDescriptor> m_proceduralLights{};
    std::optional<mgfx::pbr::Atmosphere> m_proceduralAtmosphere{};
};

} // namespace

std::unique_ptr<IEnvironmentPresenter> makeProc2BEnvironmentPresenter(
    DojoAssetLibrary& /*assets*/,
    mgfx::Engine& engine,
    const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& /*styleLoadPolicy*/) {
    return std::make_unique<Proc2BEnvironmentPresenter>(
        engine, roomAssetPath, requestedVisual, profile);
}

} // namespace mdojo
