#include "render/DojoEnvironmentPresentation.h"
#include "app/Room03aSelection.h"
#include "app/Room03s2Selection.h"
#include "app/Room03mSelection.h"
#include "app/Room03xSelection.h"
#include "app/Room04x1Selection.h"
#include "app/Room04a1Selection.h"
#ifdef MDOJO_HAS_PROC2A_CONTEMPLATIVE
#include "render/procedural2A/Room04a1Presentation.h"
#endif
#include "app/Room03b2Selection.h"
#include "render/Room01sLeanFloor.h"
#include "render/ProceduralRoomPublication.h"
#include "render/procedural/Room02s2Surfaces.h"
#include "render/OptionalContent.h"
#include "render/OptionalScenePublication.h"
#include "render/ProceduralRoomRuntimePolicy.h"
#include "render/WorldRenderContract.h"

#ifdef MDOJO_HAS_PROC2A
#include "render/procedural2A/Room03aPresentation.h"
#include "render/procedural2A/Room03s2Presentation.h"
#include "render/procedural2A/Room03mPresentation.h"
#include "render/procedural2A/Room03xPresentation.h"
#include "render/procedural2A/Room03x2Presentation.h"
#include "render/procedural2A/Room04x1Presentation.h"
#endif
#ifdef MDOJO_HAS_PROC2B
#include "render/procedural2B/Proc2BEnvironmentPresenter.h"
#include "render/procedural2B/Room03B2EnvironmentPresenter.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <new>
#include <type_traits>
#include <utility>

#include "assets/ScenePreparation.h"
#include "assets/DojoAssetIdentity.h"
#include "assets/DojoDecorationPreparation.h"
#include "assets/style/DojoRoomStyle.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/vk/Common.h"
#include "render/DojoEnvironment.h"
#include "render/DojoForestAstraRoom.h"
#include "render/DojoForestRoom.h"
#include "render/forest/ForestPetalFlurry.h"
#include "render/forest/astra/RootedFlowerDraw.h"
#include "render/DojoHexFloor.h"
#include "render/DojoLedBars.h"
#include "render/DojoMGFXBridge.h"
#include "render/DojoRoomShell.h"
#include "render/DojoSceneLayout.h"
#include "render/DojoStarfield.h"
#include "render/Room01sEnvironmentSelection.h"
#include "render/procedural/ProceduralDojoRoom.h"
#include "render/procedural/ProceduralDynamicController.h"
#include "render/procedural/ProceduralRoomDecorator.h"

namespace mdojo {
namespace {

LoadedAsset loadRoomOrEmpty(DojoAssetLibrary& assets,
                            mgfx::Engine& engine,
                            const Room01sEnvironmentSelection& selection,
                            const DojoSceneProfile& profile,
                            const style::SceneStyleAssetLoadPolicy& styleLoadPolicy) {
    const auto& path = selection.sourcePath;
    if (path.empty() || isProceduralRoomRoute(path) ||
        isProceduralForestRoomAssetPath(path) ||
        procedural::isProceduralDojoRoomUri(path)) {
        return LoadedAsset{};
    }
    auto loaded = assets.load(engine, path, profile.stylePolicy,
        styleLoadPolicy, profile.room01sContent, selection.geometry);
    if (selection.geometry == Room01sGeometry::ShellV1 &&
        (!loaded.valid || !loaded.shellGeometry.valid())) {
        // Explicit experimental geometry must not silently fall back while
        // still suppressing its independently required floor/environment.
        throw std::invalid_argument("selected Room01s shell-v1 did not complete adoption");
    }
    return loaded;
}

DojoVisualConfig admitVisualConfig(DojoVisualConfig requested,
                                   const DojoSceneProfile& profile) {
    requested.hexGlow = requested.hexGlow && profile.admitHexGlow;
    if (profile.room01sGeometry == Room01sGeometry::ShellV1) {
        if (!requested.hexGlow || requested.animated)
            throw std::invalid_argument("shell-v1 requires its authored guides and static architecture");
        // The selected source owns fixtures/guides; no independent LED or
        // starfield resources should be built even by direct scene callers.
        requested.ledBars = false;
        requested.starfield = false;
    }
    requested.ledBars = requested.ledBars && profile.admitLedBars;
    requested.starfield = requested.starfield && profile.admitStarfield;
    requested.starCount = std::min(requested.starCount, profile.maxStarCount);
    requested.nebulaCount = std::min(requested.nebulaCount, profile.maxNebulaCount);
    if (!requested.starfield || requested.starCount == 0) {
        requested.starfield = false;
        requested.starCount = 0;
        requested.nebulaCount = 0;
    }
    return requested;
}

StarfieldParams starfieldParamsFor(const DojoVisualConfig& visual) {
    StarfieldParams params;
    params.starCount = visual.starCount;
    params.nebulaCount = visual.nebulaCount;
    return params;
}

// ============================================================================
// [EDUCATIONAL: Four-Stage Static Environment Slice Pipeline]
// ----------------------------------------------------------------------------
// Architectural Pattern:
//   Every static or procedural dojo environment layer (Hex Deck, Hex Glow,
//   LED Guide Bars, Procedural Room Shell, Starfield) follows one strict,
//   side-effect-ordered transformation pipeline:
//
//     1. Geometry Synthesis : Pure CPU mesh/node generation (`mgfx::scene::Scene`).
//     2. Style Compilation  : Apply procedural/themed PBR materials and cooked
//                             ASTC/BC7 textures within the tier's byte budget.
//                             If style compilation is rejected, gracefully
//                             fall back to the factor-only procedural source.
//     3. Texture Preparation: `prepareSceneForAdoption` prepares and validates
//                             immutable texture payloads; it does not repair
//                             generated geometry or its tangent frames.
//     4. GPU Adoption       : `engine.adopt` uploads geometry/materials to
//                             Vulkan device memory; style provenance is
//                             recorded ONLY after GPU adoption succeeds.
// ============================================================================
mgfx::scene::Scene resolveStaticStyle(mgfx::scene::Scene source,
                                      style::SceneStyleCompileResult& styled,
                                      const char* label,
                                      const char* fallbackKind = "procedural",
                                      bool includeTheme = false) {
    if (styled.report.status == style::SceneStyleStatus::Applied) {
        if (includeTheme) {
            std::printf(
                "[mdojoxr] %s style %s v%u (theme %s v%u) applied: "
                "%zu material(s), %zu texture(s), %.2f MiB cooked style payload\n",
                label, styled.report.styleId.c_str(), styled.report.styleVersion,
                styled.report.themeId.empty() ? "none" : styled.report.themeId.c_str(),
                styled.report.themeVersion, styled.report.derivedMaterials,
                styled.report.derivedTextures,
                static_cast<double>(styled.report.styleTextureBytes) / (1024.0 * 1024.0));
        } else {
            std::printf(
                "[mdojoxr] %s style %s v%u applied: %zu material(s), %zu texture(s), "
                "%.2f MiB cooked style payload\n",
                label, styled.report.styleId.c_str(), styled.report.styleVersion,
                styled.report.derivedMaterials, styled.report.derivedTextures,
                static_cast<double>(styled.report.styleTextureBytes) / (1024.0 * 1024.0));
        }
    } else if (styled.report.status == style::SceneStyleStatus::Rejected) {
        std::fprintf(stderr,
                     "[mdojoxr] %s style rejected; preserving %s fallback: %s\n",
                     label, fallbackKind, styled.report.diagnostic.c_str());
    }
    return styled.derived ? std::move(*styled.derived) : std::move(source);
}

void recordPublishedStyle(std::vector<style::SceneStyleReport>& publishedStyles,
                          const style::SceneStyleReport& report) {
    if (report.status == style::SceneStyleStatus::Applied) {
        publishedStyles.push_back(report);
    }
}

// All static sources cross the same CPU handoff before native adoption.
// Publish style provenance only after adoption succeeds; optional resources
// share one failure policy while the required deck keeps propagating failure.
mgfx::scene::SceneHandle adoptPreparedStaticScene(
    mgfx::Engine& engine,
    mgfx::scene::Scene source,
    const style::SceneStyleReport& report,
    std::vector<style::SceneStyleReport>& publishedStyles) {
    auto prepared = prepareSceneForAdoption(std::move(source));
    auto handle = engine.adopt(*prepared);
    recordPublishedStyle(publishedStyles, report);
    return handle;
}

using StyleCompileFn = style::SceneStyleCompileResult (*)(
    const mgfx::scene::Scene&,
    const style::SceneStyleCompilePolicy&,
    style::SceneStyleAssetCache*,
    const style::SceneStyleAssetLoadPolicy&);

mgfx::scene::SceneHandle adoptStyledStaticSlice(
    mgfx::Engine& engine,
    mgfx::scene::Scene source,
    StyleCompileFn compileStyle,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles,
    const char* styleLabel,
    const char* fallbackKind = "procedural",
    bool includeTheme = false) {
    style::SceneStyleCompileResult styled = compileStyle(
        source, profile.stylePolicy, &styleAssets, styleLoadPolicy);
    return adoptPreparedStaticScene(
        engine,
        resolveStaticStyle(std::move(source), styled, styleLabel, fallbackKind, includeTheme),
        styled.report,
        publishedStyles);
}

mgfx::scene::SceneHandle buildHexFloor(
    mgfx::Engine& engine,
    const DojoVisualConfig& visual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles, bool& fusedGlowPublished,
    bool& leanFloorUnlitPublished) {
    if (profile.analyticUnlitFloor || isRoom01sLean(profile.room01sContent)) {
        auto source = (profile.analyticUnlitFloor || usesRoom01s3AnalyticFloor(profile.room01sPrototype3, profile.room01sContent))
            ? buildRoom01s3AnalyticFloorScene(profile.deck, visual.hexGlow)
            : buildRoom01sLeanFloorScene(profile.deck, visual.hexGlow);
        const bool floorUnlit = source.materials.front().unlit;
        auto handle = adoptPreparedStaticScene(engine,
            std::move(source), {}, publishedStyles);
        // Required deck adoption must succeed before publishing construction facts.
        fusedGlowPublished = false;
        leanFloorUnlitPublished = floorUnlit;
        return handle;
    }
    mgfx::scene::Scene source = buildDojoHexFloorScene(profile.deck);
    style::SceneStyleCompileResult styled = style::compileDojoDeckStyle(
        source, profile.stylePolicy, &styleAssets, styleLoadPolicy);
    mgfx::scene::Scene resolvedDeck =
        resolveStaticStyle(std::move(source), styled, "deck");
    const bool fusedGlow = visual.hexGlow && profile.fuseHexGlowIntoDeck && !resolvedDeck.materials.empty();
    if (fusedGlow) {
        resolvedDeck.textures.push_back(detail::buildHexGlowCoverageTexture(
            profile.deck.glowRadiusFrac,
            profile.deck.glowWidth / std::max(profile.deck.hexRadius, 1.0e-3f),
            /*premultiplyRgbByCoverage=*/true));
        const int emissiveTexIdx = static_cast<int>(resolvedDeck.textures.size() - 1u);
        const mgfx::math::vec3 fusedGlowFactor =
            mgfx::math::vec3(profile.deck.glowColor) * mgfx::math::vec3(0.86f, 0.96f, 0.92f);
        for (auto& mat : resolvedDeck.materials) {
            mat.emissive = emissiveTexIdx;
            mat.emissiveFactor = fusedGlowFactor;
            mat.emissiveStrength = 1.0f;
        }
    }
    auto handle = adoptPreparedStaticScene(
        engine, std::move(resolvedDeck), styled.report, publishedStyles);
    fusedGlowPublished = fusedGlow;
    leanFloorUnlitPublished = false;
    return handle;
}

std::optional<mgfx::scene::SceneHandle> buildHexGlowIfEnabled(
    mgfx::Engine& engine,
    const DojoVisualConfig& visual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles) {
    if (!visual.hexGlow || profile.fuseHexGlowIntoDeck || profile.analyticUnlitFloor ||
        isRoom01sLean(profile.room01sContent)) return std::nullopt;
    return buildOptionalContent("hex glow", "continuing without glow", [&] {
        return adoptStyledStaticSlice(
            engine, buildDojoHexGlowScene(profile.deck),
            &style::compileDojoLightGuideStyle, profile, styleLoadPolicy,
            styleAssets, publishedStyles, "hex glow");
    });
}

std::optional<mgfx::scene::SceneHandle> buildLedBarsIfEnabled(
    mgfx::Engine& engine,
    const DojoVisualConfig& visual,
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles) {
    if (!visual.ledBars) return std::nullopt;
    return buildOptionalContent("LED bars", "continuing without bars", [&] {
        return adoptStyledStaticSlice(
            engine, buildDojoLedBarsScene(envelope),
            &style::compileDojoLightGuideStyle, profile, styleLoadPolicy,
            styleAssets, publishedStyles, "LED guide");
    });
}

std::optional<mgfx::scene::SceneHandle> buildRoomShellIfNeeded(
    mgfx::Engine& engine,
    bool roomAvailable,
    std::string_view roomAssetPath,
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles,
    std::optional<mgfx::scene::SceneHandle>& outProceduralDecorations,
    std::uint32_t& outTransmissiveCrystalCount,
    std::vector<mgfx::pbr::LightDescriptor>& outProceduralLights,
    std::optional<mgfx::pbr::Atmosphere>& outProceduralAtmosphere,
    procedural::ProceduralDynamicSettings& outProceduralDynamic,
    std::optional<procedural::Room02sAdoptionFacts>& outRoom02s) {
    if (roomAvailable) return std::nullopt;
    if (procedural::isProceduralDojoRoomUri(roomAssetPath)) {
        return buildOptionalContent("procedural room01", "continuing with deck-only fallback", [&] {
            procedural::ProceduralDojoConfig roomCfg =
                procedural::parseProceduralDojoUri(roomAssetPath);
            procedural::ProceduralRoomDecorationConfig decoCfg;
            const auto resolvedTier = resolveProceduralRoomRuntimePolicy(
                roomCfg, decoCfg, profile.room01sContent, profile.stylePolicy.maxStyleTextureBytes);

            auto built = procedural::buildProceduralDojoRoomResult(roomCfg);
            const auto stats = built.stats;
            const bool textured = procedural::isRoom02s2(roomAssetPath);
            if (textured) procedural::applyRoom02s2Surfaces(built.scene);
            auto publication = prepareProceduralRoomPublication(
                std::move(built),
                [&](const auto& built) {
                    auto decorations = procedural::buildProceduralRoomDecorations(
                        built.scene, mgfx::math::mat4(1.0f), built.envelope,
                        &built.sourceAnchors, decoCfg);
                    if (textured) procedural::applyRoom02s2Surfaces(decorations.scene);
                    return decorations;
                },
                [&](mgfx::scene::Scene scene) {
                    return adoptPreparedStaticScene(engine, std::move(scene), {}, publishedStyles);
                });
            outProceduralDecorations = std::move(publication.decorations);
            outTransmissiveCrystalCount = publication.transmissiveCrystalCount;
            outProceduralLights = std::move(publication.lights);
            outProceduralAtmosphere = publication.atmosphere;
            outProceduralDynamic = procedural::makeProceduralDynamicSettings(roomCfg, resolvedTier);
            if (procedural::isRoom02s(roomAssetPath)) {
                outRoom02s = procedural::Room02sAdoptionFacts{
                    stats.totalVertices, stats.totalTriangles, outProceduralDecorations.has_value()};
                std::printf("[mdojoxr] %s procedural revision %u adopted: %zu vertices, %zu triangles, decorations=%d; no room GLB\n",
                    procedural::room02sName(roomAssetPath).data(), procedural::kRoom02sRecipeRevision, stats.totalVertices, stats.totalTriangles,
                    int(outProceduralDecorations.has_value()));
            }
            return std::move(publication.room);
        });
    }
    return buildOptionalContent("procedural room shell", "continuing with deck-only fallback", [&] {
        return adoptStyledStaticSlice(
            engine, buildDojoRoomShellScene(envelope),
            &style::compileDojoProceduralRoomStyle, profile, styleLoadPolicy,
            styleAssets, publishedStyles, "procedural room", "factor-only", true);
    });
}

struct DecorationBuildResult {
    std::optional<mgfx::scene::SceneHandle> handle;
    std::uint32_t transmissiveCrystalCount = 0;
};

DecorationBuildResult buildDecorationsIfAdmitted(
    mgfx::Engine& engine,
    const DojoRoomEnvelope& envelope,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy,
    const style::SourceAnchorSet& sourceAnchors,
    const mgfx::math::mat4& sourcePlacement,
    bool allowProceduralAnchors,
    style::SceneStyleAssetCache& styleAssets,
    std::vector<style::SceneStyleReport>& publishedStyles) {
    DecorationBuildResult result;
    auto optionalHandle = buildOptionalContent(
        "decorations", "continuing without decorations",
        [&]() -> std::optional<mgfx::scene::SceneHandle> {
            auto prepared = prepareDojoDecorations(
                envelope, profile, sourceAnchors, sourcePlacement,
                allowProceduralAnchors, styleLoadPolicy, styleAssets);
            for (const auto& diagnostic : prepared.diagnostics) {
                std::fprintf(stderr, "[mdojoxr] %s\n", diagnostic.c_str());
            }
            if (!prepared.scene) return std::nullopt;
            const auto& geometry = *prepared.geometry;
            const auto& styled = *prepared.style;
            auto handle = engine.adopt(*prepared.scene);
            // Native success is the publication boundary. CPU preflight never
            // calls this or upgrades preparation evidence to a published style.
            recordPublishedStyle(publishedStyles, styled);

            if (styled.status == style::SceneStyleStatus::Applied) {
                std::printf(
                    "[mdojoxr] decorations: %zu/%zu instance(s) "
                    "[%zu wood ribs, %zu bronze brackets, %zu crystals / %zu transmissive], "
                    "%zu triangle(s), %zu batch(es), %zu structural station(s), %zu crystal anchor(s), "
                    "crystal=%u-side structure=%s; style %s v%u (theme %s v%u), generator %s v%u\n",
                    geometry.admittedInstances, geometry.candidateInstances,
                    geometry.structuralRibInstances,
                    geometry.structuralBracketInstances,
                    geometry.crystalInstances, geometry.transmissiveInstances,
                    geometry.submittedTriangles, geometry.addedBatches,
                    geometry.structuralStations, geometry.crystalAnchors,
                    geometry.crystalRadialSides,
                    geometry.chamferedStructuralGeometry ? "chamfered" : "box",
                    styled.styleId.c_str(), styled.styleVersion,
                    styled.themeId.empty() ? "none" : styled.themeId.c_str(),
                    styled.themeVersion, geometry.generatorId.c_str(),
                    geometry.generatorVersion);
                if (geometry.usedSourceCrystalAnchors) {
                    std::printf(
                        "[mdojoxr] decorations use %zu exact source-bound crystal anchor(s), selection=%s\n",
                        geometry.crystalAnchors,
                        geometry.sourceAnchorSelectionSha256.empty()
                            ? "<none>" : geometry.sourceAnchorSelectionSha256.c_str());
                }
            }
            if (styled.status == style::SceneStyleStatus::Applied) {
                result.transmissiveCrystalCount =
                    static_cast<std::uint32_t>(geometry.transmissiveInstances);
            }
            return std::optional<mgfx::scene::SceneHandle>{std::move(handle)};
        });
    if (optionalHandle) result.handle = std::move(*optionalHandle);
    return result;
}

std::optional<mgfx::scene::SceneHandle> buildStarfieldIfEnabled(
    mgfx::Engine& engine,
    const DojoVisualConfig& visual,
    std::vector<style::SceneStyleReport>& publishedStyles) {
    if (!visual.starfield) return std::nullopt;
    return buildOptionalContent("starfield", "continuing without starfield", [&] {
        return adoptPreparedStaticScene(
            engine, buildDojoStarfieldScene(starfieldParamsFor(visual)), {}, publishedStyles);
    });
}

class LegacyDojoEnvironmentPresenter final : public IEnvironmentPresenter {
public:
    LegacyDojoEnvironmentPresenter(
        DojoAssetLibrary& assets,
        mgfx::Engine& engine,
        const std::string& roomAssetPath,
        const DojoVisualConfig& requestedVisual,
        const DojoSceneProfile& profile,
        const style::SceneStyleAssetLoadPolicy& styleLoadPolicy);

    void draw(mgfx::Drawable& draw,
              float presentationTimeSeconds,
              const mgfx::math::mat4& worldFromAuthored) const override;

    [[nodiscard]] const LoadedAsset& roomAsset() const noexcept override { return m_room; }
    [[nodiscard]] SceneAdoptionFacts sceneAdoptionFacts() const override {
        auto facts = makeSceneAdoptionFacts(m_requestedRoom, m_isForestRoom,
            m_isForestRoom ? m_forestRoom.has_value() : m_room.valid,
            m_roomShell.has_value(), m_forestPetalFlurry.has_value(),
            m_astraBlossoms.has_value(), m_requestedProceduralUri);
        facts.forestRecipe = m_forestRecipe;
        facts.room02s = m_room02s;
#ifdef MDOJO_HAS_PROC2A
        if (m_room03a) {
            facts.requestedRoom = facts.effectiveRoom = "room03a";
            facts.roomAdopted = true;
            facts.requestedProceduralUri = m_requestedProceduralUri;
            facts.room03a = m_room03a->facts();
        }
#endif
        if (m_selection.geometry == Room01sGeometry::ShellV1 && m_room.valid)
            facts.effectiveRoom = "room01s-shell-v1";
        if (!m_selection.suppliesFloor &&
            (m_requestedRoom == "room01" || m_requestedRoom == "room01s")) {
            facts.roomTextureSampling = m_room.handle.textureSampling;
            facts.deckTextureSampling = m_hexFloor.textureSampling;
            facts.roomMaterialTextures = m_room.handle.materialTextureAssignments;
            facts.deckMaterialTextures = m_hexFloor.materialTextureAssignments;
            facts.roomTextureContent = m_room.handle.textureContent;
            facts.deckTextureContent = m_hexFloor.textureContent;
        }
        if (m_prototype3) {
            facts.requestedRoom = "room01s3";
            facts.room01sPrototypeGeneration = Room01sPrototypeGeneration{
                .revision = kRoom01sPrototypeGenerationRevision, .cacheEligibleOpaque = true,
                .inlineUnlitMaterials = m_inlineUnlitGeneration,
                .analyticUnlitGuides = m_analyticUnlitGuideGeneration};
            if (m_room.valid) facts.effectiveRoom = m_selection.suppliesFloor
                ? "room01s3-shell-v1" : "room01s3";
        }
        return facts;
    }
    [[nodiscard]] const DojoVisualConfig& visualConfig() const noexcept override { return m_visual; }
    [[nodiscard]] Room01sVisualIdentity visualIdentity() const noexcept override {
        Room01sVisualIdentity identity;
        identity.content = m_room01sContent;
        identity.geometry = m_selection.geometry;
        if (m_selection.geometry == Room01sGeometry::ShellV1) {
            identity.shellGeometry = m_room.shellGeometry;
            identity.floorGuideCount = 4;
            identity.floorUnlit = m_leanFloorUnlit;
        } else if (isRoom01sLean(m_room01sContent)) {
            identity.contentRevision = room01sLeanContentRevision(m_room01sContent);
            identity.floorGuideCount = m_visual.hexGlow ? kRoom01sLeanFloorGuideCount : 0;
            identity.roomMaterialCount = m_room.valid ? m_room.leanRoomMaterials.materialCount : 0;
            if (m_room.valid) {
                identity.spatialPartitionRevision = m_room.leanRoomMaterials.spatialPartitionRevision;
                identity.spatialPartitionMeshCount = m_room.leanRoomMaterials.spatialPartitionMeshCount;
                identity.spatialPartitionChunkCount = m_room.leanRoomMaterials.spatialPartitionChunkCount;
            }
            identity.floorUnlit = m_leanFloorUnlit;
        }
        identity.fusedHexGlow = m_fusedHexGlow;
        identity.hexGlowOverlay = m_hexGlow.has_value();
        identity.ledBars = m_ledBars.has_value();
        identity.roomShell = m_roomShell.has_value();
        identity.decorations = m_decorations.has_value();
        identity.starfield = m_starfield.has_value();
        identity.animated = m_visual.animated;
        identity.admittedStarCount = identity.starfield ? m_visual.starCount : 0;
        identity.admittedNebulaCount = identity.starfield ? m_visual.nebulaCount : 0;
        return identity;
    }
    [[nodiscard]] const DojoStylePublicationIdentity& stylePublicationIdentity() const noexcept override {
        return m_styleIdentity;
    }
    [[nodiscard]] std::uint32_t transmissiveCrystalCount() const noexcept override {
        return m_transmissiveCrystalCount;
    }
    [[nodiscard]] const std::vector<mgfx::pbr::LightDescriptor>& proceduralLights() const noexcept override {
        return m_proceduralLights;
    }
    [[nodiscard]] const std::optional<mgfx::pbr::Atmosphere>& proceduralAtmosphere() const noexcept override {
        return m_proceduralAtmosphere;
    }

private:
#ifdef MDOJO_HAS_PROC2A
    std::unique_ptr<Room03aPresentation> m_room03a;
#endif
    std::vector<style::SceneStyleReport> m_publishedStyles;
    DojoStylePublicationIdentity m_styleIdentity;

    Room01sEnvironmentSelection m_selection;
    DojoVisualConfig m_visual;
    Room01sContent m_room01sContent = Room01sContent::Reference;
    bool m_prototype3 = false;
    bool m_inlineUnlitGeneration = false;
    bool m_analyticUnlitGuideGeneration = false;
    bool m_analyticFloor = false;
    std::string m_requestedRoom;
    std::optional<std::string> m_requestedProceduralUri;
    std::optional<forest::ForestRecipeIdentity> m_forestRecipe;
    std::optional<procedural::Room02sAdoptionFacts> m_room02s;
    bool m_isForestRoom = false;
    LoadedAsset m_room;
    DojoRoomEnvelope m_envelope;
    mgfx::math::mat4 m_roomPlacement{1.0f};

    bool m_fusedHexGlow = false;
    bool m_leanFloorUnlit = false;
    mgfx::scene::SceneHandle m_hexFloor;
    std::optional<mgfx::scene::SceneHandle> m_hexGlow;
    std::optional<mgfx::scene::SceneHandle> m_ledBars;
    std::optional<mgfx::scene::SceneHandle> m_roomShell;
    std::optional<mgfx::scene::SceneHandle> m_astraBlossoms;
    std::vector<AstraFlowerBatch> m_astraFlowerBatches;
    std::optional<mgfx::scene::SceneHandle> m_forestRoom;
    std::optional<mgfx::scene::SceneHandle> m_forestPetalFlurry;
    mutable std::optional<forest::ForestPetalFlurrySim> m_forestPetalSim;
    std::optional<mgfx::scene::SceneHandle> m_decorations;
    std::uint32_t m_transmissiveCrystalCount = 0;
    std::optional<mgfx::scene::SceneHandle> m_starfield;
    DojoStarfieldConfig m_starfieldConfig{};
    std::vector<mgfx::pbr::LightDescriptor> m_proceduralLights;
    std::optional<mgfx::pbr::Atmosphere> m_proceduralAtmosphere;
    procedural::ProceduralDynamicSettings m_proceduralDynamic;

    mutable mgfx::scene::StaticSceneDrawCache m_staticRoomDraws;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_staticFloorDraws;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_staticShellDraws;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_staticDecorationsDraws;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_staticLedBarsDraws;
};

LegacyDojoEnvironmentPresenter::LegacyDojoEnvironmentPresenter(
    DojoAssetLibrary& assets,
    mgfx::Engine& engine,
    const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy)
    : m_selection(resolveRoom01sEnvironmentSelection(roomAssetPath, profile.room01sGeometry)),
      m_visual(admitVisualConfig(requestedVisual, profile)),
      m_room01sContent(profile.room01sContent),
      m_prototype3(profile.room01sPrototype3),
      m_inlineUnlitGeneration(engine.config().inlineUnlitMaterials),
      m_analyticUnlitGuideGeneration(engine.config().analyticUnlitGuides),
      m_analyticFloor(profile.analyticUnlitFloor || usesRoom01s3AnalyticFloor(profile.room01sPrototype3, profile.room01sContent)),
      m_requestedRoom(isRoom03a(roomAssetPath) ? "room03a" : procedural::isRoom02s(roomAssetPath) ? std::string(procedural::room02sName(roomAssetPath))
          : roomAssetPath == kProceduralForestAstraRoomUri ? "forest-astra"
          : roomAssetPath == kProceduralForestRoomUri ? "forest-lichtung"
          : procedural::isProceduralDojoRoomUri(roomAssetPath) ? "procedural-room01"
          : !dojoBuiltinRoomIdentity(roomAssetPath).empty()
              ? dojoBuiltinRoomIdentity(roomAssetPath) : "custom"),
      m_requestedProceduralUri((isRoom03a(roomAssetPath) || procedural::isProceduralDojoRoomUri(roomAssetPath))
          ? std::optional<std::string>(roomAssetPath) : std::nullopt),
      m_isForestRoom(isProceduralForestRoomAssetPath(roomAssetPath)),
      m_room(loadRoomOrEmpty(assets, engine, m_selection, profile, styleLoadPolicy)),
      m_envelope(procedural::isProceduralDojoRoomUri(roomAssetPath)
          ? procedural::parseProceduralDojoUri(roomAssetPath).toEnvelope()
          : dojoRoomEnvelope(roomAssetPath)),
      m_roomPlacement(dojoRoomPlacement()),
      m_hexFloor(m_selection.suppliesFloor ? mgfx::scene::SceneHandle{} : buildHexFloor(
          engine, m_visual, profile, styleLoadPolicy, assets.styleAssetCache(), m_publishedStyles,
          m_fusedHexGlow, m_leanFloorUnlit)),
      m_starfieldConfig(DojoStarfieldConfig{}),
      m_staticRoomDraws(m_room.handle, m_prototype3) {
    if (m_analyticFloor) m_staticFloorDraws.emplace(m_hexFloor);
    if (isRoom03a(roomAssetPath)) {
#ifdef MDOJO_HAS_PROC2A
        if(!m_staticFloorDraws)throw std::invalid_argument("Room03a requires its resolved analytic floor profile");
        m_room03a = std::make_unique<Room03aPresentation>(engine, roomAssetPath, m_hexFloor);
        m_room.summary.sourcePath = roomAssetPath;
        // The shared floor can publish SceneStyle inputs before Room03a is
        // adopted. Seal their identity before this branch leaves construction.
        m_styleIdentity = makeDojoStylePublicationIdentity(
            m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
        return;
#else
        throw std::invalid_argument("Room03a requires MGFX_ENABLE_PROC2A=ON");
#endif
    }
    if (m_selection.geometry == Room01sGeometry::ShellV1) {
        m_leanFloorUnlit = true; // complete inspected room was successfully adopted
        m_styleIdentity = makeDojoStylePublicationIdentity(
            m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
        std::printf("[mdojoxr] Room01s shell-v1 adopted: %u meshes, %u vertices, %u triangles; "
                    "source owns floor/guides/fixtures; no separate environment overlays\n",
                    m_room.shellGeometry.meshCount, m_room.shellGeometry.vertexCount,
                    m_room.shellGeometry.triangleCount);
        return;
    }
    if (roomAssetPath == kProceduralForestAstraRoomUri) {
        auto built = buildOptionalContent(
            "Forest Lichtung 02 Astra generation", "continuing with deck fallback", [&] {
                return buildDojoForestAstraRoom(profile);
            });
        if (!built) {
            m_styleIdentity = makeDojoStylePublicationIdentity(
                m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
            return;
        }
        auto publication = prepareOptionalScenePublication(
            std::move(built->roomScene), std::move(built->blossomScene),
            "Forest Lichtung 02 Astra", "Astra rooted blossoms",
            [&](mgfx::scene::Scene scene) {
                return adoptPreparedStaticScene(engine, std::move(scene), {}, m_publishedStyles);
            });
        m_forestRoom = std::move(publication.primary);
        m_astraBlossoms = std::move(publication.detail);
        if (m_astraBlossoms) {
            m_astraFlowerBatches = std::move(built->blossoms);
        }
        m_styleIdentity = makeDojoStylePublicationIdentity(
            m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
        std::printf("[mdojoxr] Forest Lichtung 02 Astra: %zu trees, %zu boulders, %zu ferns, "
                    "%zu grass tufts, %zu rooted flowers; no detached petals; adopted=%d\n",
                    built->stats.treeCount, built->stats.boulderCount, built->stats.fernCount,
                    built->stats.grassCount, built->stats.flowerCount, int(m_forestRoom.has_value()));
        return;
    }
    if (m_isForestRoom) {
        const DojoForestRoomConfig forestCfg = dojoForestRoomConfigForProfile(profile);
        auto built = buildOptionalContent(
            "procedural forest lichtung generation", "continuing with deck fallback", [&] {
                return buildDojoForestRoomPrimary(forestCfg);
            });
        if (!built) {
            m_styleIdentity = makeDojoStylePublicationIdentity(
                m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
            return;
        }
        m_forestRecipe = built->recipe;
        auto flurryCfg = forestCfg.petalFlurry;
        flurryCfg.seed = forestCfg.seed;
        auto publication = prepareOptionalScenePublication(
            std::move(built->roomScene),
            [&] { return buildDojoForestPetalFlurryScene(flurryCfg); },
            "procedural forest lichtung room", "procedural forest petal flurry",
            [&](mgfx::scene::Scene scene) {
                return adoptPreparedStaticScene(engine, std::move(scene), {}, m_publishedStyles);
            });
        m_forestRoom = std::move(publication.primary);
        m_forestPetalFlurry = std::move(publication.detail);
        if (m_forestRoom) {
            // Geometry and light placement share the same resolved ecology.
            // A failed primary publishes no flower lights; missing petals do
            // not remove lights from the rooted flowers in the primary room.
            m_proceduralLights = dojoForestColonyLights(built->ecology.colonyLights);
        }
        if (m_forestPetalFlurry) m_forestPetalSim.emplace(flurryCfg);
        m_styleIdentity = makeDojoStylePublicationIdentity(
            m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());
        std::printf(
            "[mdojoxr] procedural Forest Lichtung room active: "
            "%zu tree(s), %zu boulder(s), %zu fern(s), %zu grass tuft(s), "
            "%zu rooted glowing flower(s), %zu sunbeam(s), %zu instanced draw(s), %zu triangle(s)\n",
            built->stats.treeCount, built->stats.boulderCount,
            built->stats.fernCount, built->stats.grassCount,
            built->stats.flowerCount, built->stats.sunbeamCount,
            built->stats.instancedObjects, built->stats.totalTriangles);
        return;
    }

    m_hexGlow = buildHexGlowIfEnabled(
        engine, m_visual, profile, styleLoadPolicy, assets.styleAssetCache(), m_publishedStyles);
    m_ledBars = buildLedBarsIfEnabled(
        engine, m_visual, m_envelope, profile, styleLoadPolicy,
        assets.styleAssetCache(), m_publishedStyles);
    if (m_ledBars) {
        m_staticLedBarsDraws.emplace(*m_ledBars, true);
    }
    m_roomShell = buildRoomShellIfNeeded(
        engine, m_room.valid, roomAssetPath, m_envelope, profile, styleLoadPolicy,
        assets.styleAssetCache(), m_publishedStyles,
        m_decorations, m_transmissiveCrystalCount,
        m_proceduralLights, m_proceduralAtmosphere,
        m_proceduralDynamic, m_room02s);
    if (m_roomShell) {
        m_staticShellDraws.emplace(*m_roomShell, true);
        // The floor cache borrows the adopted floor for this generation. Only
        // reserve fallback replay storage after the shell was actually admitted.
        if (!m_staticFloorDraws) m_staticFloorDraws.emplace(m_hexFloor);
    }

    if (!procedural::isProceduralDojoRoomUri(roomAssetPath)) {
        DecorationBuildResult decorations = buildDecorationsIfAdmitted(
            engine, m_envelope, profile, styleLoadPolicy, m_room.sourceAnchors, m_roomPlacement,
            !m_room.valid,
            assets.styleAssetCache(), m_publishedStyles);
        m_decorations = std::move(decorations.handle);
        m_transmissiveCrystalCount = decorations.transmissiveCrystalCount;
    }
    if (m_decorations) {
        m_staticDecorationsDraws.emplace(*m_decorations, true);
    }
    m_starfield = buildStarfieldIfEnabled(engine, m_visual, m_publishedStyles);

    if (m_room.valid && m_room.style.status == style::SceneStyleStatus::Applied) {
        m_publishedStyles.push_back(m_room.style);
    }
    m_styleIdentity = makeDojoStylePublicationIdentity(
        m_publishedStyles, assets.styleAssetCache().verifiedPayloadBytes());

    if (m_room.valid) {
        if (m_room.summary.textureCount == 0) {
            std::printf("[mdojoxr] room has no texture sources — %s remains active",
                isRoom01sLean(m_room01sContent) ? "unlit lean deck" : "procedural hex deck");
            if (m_visual.ledBars) std::printf(", LEDs enabled");
            if (m_visual.starfield) std::printf(", starfield enabled");
            std::printf("\n");
        }
    } else {
        std::fprintf(stderr,
                     "[mdojoxr] no room glb — procedural shell + %s\n",
                     isRoom01sLean(m_room01sContent) ? "unlit lean deck" : "hex deck");
    }
}

void LegacyDojoEnvironmentPresenter::draw(mgfx::Drawable& draw,
                                          float presentationTimeSeconds,
                                          const mgfx::math::mat4& worldFromAuthored) const {
#ifdef MDOJO_HAS_PROC2A
    if (m_room03a) {
        draw.drawStaticScene(*m_staticFloorDraws, worldFromAuthored * dojoHexFloorPlacement());
        m_room03a->draw(draw, presentationTimeSeconds, worldFromAuthored);
        return;
    }
#endif
    if (m_selection.geometry == Room01sGeometry::ShellV1) {
        if (m_prototype3)
            draw.drawStaticScene(m_staticRoomDraws, worldFromAuthored * m_roomPlacement);
        else
            drawSceneHandle(draw, m_room.handle, worldFromAuthored * m_roomPlacement);
        return;
    }
    if (m_isForestRoom && m_forestRoom) {
        drawSceneHandle(draw, *m_forestRoom, worldFromAuthored);
        if (m_astraBlossoms)
            forest::astra::drawRootedFlowers(draw, *m_astraBlossoms, m_astraFlowerBatches,
                                           presentationTimeSeconds, worldFromAuthored);
        if (m_forestPetalFlurry && m_forestPetalSim) {
            forest::drawForestPetalFlurryInstanced(
                draw, *m_forestPetalFlurry, *m_forestPetalSim,
                presentationTimeSeconds, worldFromAuthored);
        }
        return;
    }

    const bool separateGlow = m_hexGlow.has_value();
    const bool analyticGuideFloor = m_analyticFloor;
    // A missing separate glow can also mean adoption failed or this is a
    // lean floor with baked guides. Only a successfully fused glow owns an
    // emissive deck pulse; the requested visual alone is not evidence of it.
    const DojoFloorPulse floorPulse = computeDojoFloorPulse(
        presentationTimeSeconds, m_visual.animated, m_visual.hexGlow,
        m_fusedHexGlow, separateGlow, analyticGuideFloor, m_ledBars.has_value());
    const DojoEnvironmentPulse& pulse = floorPulse.environment;

    // Producer order groups deck/interior/enclosure/guides/background for
    // readability. FrameDrawIndex subsequently sorts opaque material state;
    // this call order does not guarantee front-to-back GPU playback or an
    // Early-Z/LRZ saving. Keep any future ordering policy in the frame index.
    const float deckEmissiveScale = floorPulse.deckEmissiveScale;
    const bool cacheRoom01s = m_prototype3;
    const auto floorPlacement = worldFromAuthored * dojoHexFloorPlacement();
    if (m_staticFloorDraws) {
        draw.drawStaticScene(*m_staticFloorDraws, floorPlacement,
                             floorPulse.deckTint, deckEmissiveScale);
    } else {
        drawSceneHandle(draw, m_hexFloor, floorPlacement,
                        floorPulse.deckTint, deckEmissiveScale);
    }
    const auto procDyn = procedural::evaluateProceduralPresentationFrame(
        presentationTimeSeconds, m_visual.animated, m_proceduralDynamic,
        m_roomShell.has_value() && m_decorations.has_value());

    if (m_decorations) {
        const mgfx::math::vec4 decoTint =
            m_roomShell ? procDyn.sanctuaryTint : mgfx::math::vec4(1.0f);
        const float decoEmissiveScale =
            m_roomShell ? procDyn.sanctuaryEmissiveScale : 1.0f;
        if (m_staticDecorationsDraws) {
            draw.drawStaticScene(*m_staticDecorationsDraws, worldFromAuthored,
                                 decoTint, decoEmissiveScale);
        } else {
            drawSceneHandle(draw, *m_decorations, worldFromAuthored,
                            decoTint, decoEmissiveScale);
        }
    }
    if (m_room.valid) {
        const auto roomPlacement = worldFromAuthored * m_roomPlacement;
        if (cacheRoom01s) draw.drawStaticScene(m_staticRoomDraws, roomPlacement);
        else drawSceneHandle(draw, m_room.handle, roomPlacement);
    } else if (m_roomShell) {
        if (m_staticShellDraws) {
            draw.drawStaticScene(*m_staticShellDraws, worldFromAuthored,
                                 procDyn.luminaireTint, procDyn.emissiveScale);
        } else {
            drawSceneHandle(draw, *m_roomShell, worldFromAuthored,
                            procDyn.luminaireTint, procDyn.emissiveScale);
        }
    }
    if (m_ledBars) {
        if (m_staticLedBarsDraws) {
            draw.drawStaticScene(*m_staticLedBarsDraws, worldFromAuthored, pulse.ledTint);
        } else {
            drawSceneHandle(draw, *m_ledBars, worldFromAuthored, pulse.ledTint);
        }
    }
    if (m_starfield && m_starfieldConfig.enabled) {
        drawSceneHandle(
            draw, *m_starfield,
            worldFromAuthored * dojoStarfieldTransform(presentationTimeSeconds, m_starfieldConfig));
    }
    if (m_hexGlow) {
        drawSceneHandle(draw, *m_hexGlow, worldFromAuthored * dojoHexFloorPlacement(), pulse.glowTint);
    }
}

} // namespace

DojoEnvironmentPresentation::DojoEnvironmentPresentation(
    DojoAssetLibrary& assets,
    mgfx::Engine& engine,
    const std::string& roomAssetPath,
    const DojoVisualConfig& requestedVisual,
    const DojoSceneProfile& profile,
    const style::SceneStyleAssetLoadPolicy& styleLoadPolicy) {
    // Declarative environment presenter dispatch:
    //   1. Self-contained Procedural 2A sanctuary presenters (`Room03s2`, `Room04a1`,
    //      `Room04x1`, `Room03x2`, `Room03x`, `Room03m`) own their complete floor,
    //      architecture, and draw caches without constructing legacy deck/shell assets.
    //   2. Modern Procedural 2B presenters (`Room03B2`, `Room04B1..3`) route through
    //      the shared `Room03B2EnvironmentPresenter` host.
    //   3. Foundational `Room03B` routes through `Proc2BEnvironmentPresenter`.
    //   4. Imported GLB, `Room01s*`, `Room02s*`, `Room03a`, and `Forest` worlds
    //      route through `LegacyDojoEnvironmentPresenter`.
    struct Proc2APresenterRoute {
        bool (*matches)(std::string_view) noexcept;
        std::string (*resolveUri)(std::string_view);
        std::unique_ptr<IEnvironmentPresenter> (*construct)(
            mgfx::Engine&, const DojoVisualConfig&, const std::string&);
    };
    static constexpr std::array<Proc2APresenterRoute, 6> kProc2APresenterRoutes{{
        {&isRoom03s2, &resolveRoom03s2,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string&)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A
             return std::make_unique<Room03s2Presentation>(eng, vis);
#else
             (void)eng; (void)vis;
             throw std::invalid_argument("Room03s2 requires MGFX_ENABLE_PROC2A=ON");
#endif
         }},
        {&isRoom04a1, &resolveRoom04a1,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string&)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A_CONTEMPLATIVE
             return std::make_unique<Room04a1Presentation>(eng, vis);
#else
             (void)eng; (void)vis;
             throw std::invalid_argument(
                 "Room04a1 requires the Procedural 2A contemplative adapter and 2B patterns");
#endif
         }},
        {&isRoom04x1, &resolveRoom04x1,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string&)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A
             return std::make_unique<Room04x1Presentation>(eng, vis);
#else
             (void)eng; (void)vis;
             throw std::invalid_argument("Room04x1 requires MGFX_ENABLE_PROC2A=ON");
#endif
         }},
        {&isRoom03x2, &resolveRoom03x2,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string&)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A
             return std::make_unique<Room03x2Presentation>(eng, vis);
#else
             (void)eng; (void)vis;
             throw std::invalid_argument("Room03x2 requires MGFX_ENABLE_PROC2A=ON");
#endif
         }},
        {&isRoom03x, &resolveRoom03x,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string&)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A
             return std::make_unique<Room03xPresentation>(eng, vis);
#else
             (void)eng; (void)vis;
             throw std::invalid_argument("Room03x requires MGFX_ENABLE_PROC2A=ON");
#endif
         }},
        {&isRoom03m, &resolveRoom03m,
         [](mgfx::Engine& eng, const DojoVisualConfig& vis, const std::string& path)
             -> std::unique_ptr<IEnvironmentPresenter> {
#ifdef MDOJO_HAS_PROC2A
             return std::make_unique<Room03mPresentation>(eng, vis, path);
#else
             (void)eng; (void)vis; (void)path;
             throw std::invalid_argument("Room03m requires MGFX_ENABLE_PROC2A=ON");
#endif
         }},
    }};

    for (const auto& route : kProc2APresenterRoutes) {
        if (!route.matches(roomAssetPath)) continue;
        (void)route.resolveUri(roomAssetPath);
        m_presenter = route.construct(engine, requestedVisual, roomAssetPath);
        return;
    }

    if (const auto* modern2B = findProc2BModernRoomByUri(roomAssetPath)) {
        (void)modern2B->resolveCanonicalUri(roomAssetPath);
#ifdef MDOJO_HAS_PROC2B
        m_presenter = makeRoom03B2EnvironmentPresenter(
            assets, engine, roomAssetPath, requestedVisual, profile, styleLoadPolicy);
        return;
#else
        throw std::invalid_argument(modern2B->missingPresenterMacroError);
#endif
    }
    if (isProcedural2BRoomUri(roomAssetPath)) {
#ifdef MDOJO_HAS_PROC2B
        m_presenter = makeProc2BEnvironmentPresenter(
            assets, engine, roomAssetPath, requestedVisual, profile, styleLoadPolicy);
        return;
#else
        throw std::invalid_argument("Room03B requires MGFX_ENABLE_PROC2B=ON");
#endif
    }
    m_presenter = std::make_unique<LegacyDojoEnvironmentPresenter>(
        assets, engine, roomAssetPath, requestedVisual, profile, styleLoadPolicy);
}

DojoEnvironmentPresentation::~DojoEnvironmentPresentation() = default;

} // namespace mdojo
