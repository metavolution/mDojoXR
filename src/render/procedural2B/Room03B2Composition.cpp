#include "render/procedural2B/Room03B2Composition.h"
#include "render/procedural2B/Room05cSourcePayload.h"
#include "app/Room04b1RecipeGrammar.h"
#include "app/Room05cRecipeGrammar.h"
#include "app/Room05bRecipeGrammar.h"
#include "app/Room04b2RecipeGrammar.h"
#include "app/Room04b3RecipeGrammar.h"
#include "render/DojoFloor.h"
#include "mgfx/procedural2B/Proc2BConfig.h"
#include <array>
#include <stdexcept>

namespace mdojo::procedural2B {
Room03B2CompiledComposition compileRoom03B2Composition(
    std::string_view uri, const DojoSceneProfile& profile, bool allowSelectiveUnlit) {
    using namespace mgfx::procedural2B;
    const bool isRoom05b = room05b::isRoomToken(uri);
    const bool isRoom05c = room05c::isRoomToken(uri);
    const bool isRoom04b3 = room04b3::isRoomToken(uri);
    const bool isRoom04b2 = room04b2::isRoomToken(uri);
    const bool isRoom04b1 = room04b1::isRoomToken(uri);
    room03b2::Recipe parsedRecipe{};
    std::string requestedCanonicalUri;
    std::string effectiveCanonicalUri;
    std::optional<room04b3::Preset> archivePreset;
    const auto defaultHostTier = profile.styleTarget == style::SurfaceTarget::Desktop
        ? room03b2::Tier::High
        : room03b2::Tier::Med;
    auto adoptSanctuaryStudy = [&](const auto& parsedResult, const sanctuary_room::RoomSpec& spec) {
        if (!parsedResult) throw std::invalid_argument(parsedResult.error().message);
        sanctuary_room::applyToRoom03b2Recipe(*parsedResult, parsedRecipe);
        requestedCanonicalUri = sanctuary_room::canonicalUri(*parsedResult, spec);
        auto effective04 = *parsedResult;
        effective04.explicitTier = parsedResult->explicitTier.value_or(defaultHostTier);
        effectiveCanonicalUri = sanctuary_room::canonicalUri(effective04, spec);
    };
    if (isRoom05c || isRoom05b) {
        const auto parsed = isRoom05b ? room05b::parse(uri) : room05c::parse(uri);
        if (!parsed) throw std::invalid_argument(parsed.error().message);
        parsedRecipe.seed = parsed->seed;
        parsedRecipe.featureDensity = parsed->featureDensity;
        parsedRecipe.explicitTier = parsed->explicitTier;
        parsedRecipe.starfield = false;
        parsedRecipe.animate = false;
        parsedRecipe.breathing = false;
        parsedRecipe.pulse = false;
        requestedCanonicalUri = isRoom05b ? room05b::canonicalUri(*parsed) : room05c::canonicalUri(*parsed);
        auto effective = *parsed;
        effective.explicitTier = parsed->explicitTier.value_or(defaultHostTier);
        effectiveCanonicalUri = isRoom05b ? room05b::canonicalUri(effective) : room05c::canonicalUri(effective);
    } else if (isRoom04b3) {
        auto parsed04 = room04b3::parse(uri);
        if (!parsed04) throw std::invalid_argument(parsed04.error().message);
        archivePreset = parsed04->preset;
        parsedRecipe.seed = parsed04->seed;
        parsedRecipe.featureDensity = parsed04->featureDensity;
        parsedRecipe.explicitTier = parsed04->explicitTier;
        // These fixed v1 archive controls are part of this preset's behavior.
        parsedRecipe.botanyOverride = 1.0f;
        parsedRecipe.circuitOverride = 1.0f;
        parsedRecipe.starfield = false;
        requestedCanonicalUri = room04b3::canonicalUri(*parsed04);
        auto effective04 = *parsed04;
        effective04.explicitTier = parsed04->explicitTier.value_or(defaultHostTier);
        effectiveCanonicalUri = room04b3::canonicalUri(effective04);
    } else if (isRoom04b2) {
        adoptSanctuaryStudy(room04b2::parse(uri), room04b2::kRoomSpec);
    } else if (isRoom04b1) {
        adoptSanctuaryStudy(room04b1::parse(uri), room04b1::kRoomSpec);
    } else {
        auto parsed = room03b2::parse(uri);
        if (!parsed) throw std::invalid_argument(parsed.error().message);
        parsedRecipe = *parsed;
        requestedCanonicalUri = room03b2::canonicalUri(parsedRecipe);
    }
    Room03B2CompiledComposition out;
    out.requested = parsedRecipe;
    out.effective = parsedRecipe;
    out.effective.explicitTier = parsedRecipe.explicitTier.value_or(defaultHostTier);
    if (!isRoom05b && !isRoom05c && !isRoom04b1 && !isRoom04b2 && !isRoom04b3) {
        effectiveCanonicalUri = room03b2::canonicalUri(out.effective);
    }
    const auto tier = *out.effective.explicitTier == room03b2::Tier::Low ? PerformanceTier::Low :
        *out.effective.explicitTier == room03b2::Tier::High ? PerformanceTier::High : PerformanceTier::Med;
    worlds::WorldIntent intent;
    intent.seed = parsedRecipe.seed;
    intent.density = parsedRecipe.featureDensity;
    intent.floorY = kDojoDeckY;
    intent.warmth = parsedRecipe.warmth;
    intent.organicCurvature = parsedRecipe.organicCurvature;
    intent.symmetry = parsedRecipe.symmetry;
    intent.patina = parsedRecipe.patina;
    intent.emissiveActivity = parsedRecipe.emissiveActivity;
    intent.morphologyComplexity = parsedRecipe.morphologyComplexity;
    intent.starfield = parsedRecipe.starfield;
    intent.openPortal = parsedRecipe.openFrontPortal;
    if (isRoom05b) {
        intent.preset = worlds::WorldPreset::FlowBridge;
    } else if (isRoom05c) {
        intent.preset = worlds::WorldPreset::FlowSanctuary;
    } else if (archivePreset) {
        switch (*archivePreset) {
        case room04b3::Preset::OrbitalNight: intent.preset = worlds::WorldPreset::ArchiveOrbitalNight; break;
        case room04b3::Preset::CyanGrid: intent.preset = worlds::WorldPreset::ArchiveCyanGrid; break;
        case room04b3::Preset::AmberCircuit: intent.preset = worlds::WorldPreset::ArchiveAmberCircuit; break;
        case room04b3::Preset::MistGrove: intent.preset = worlds::WorldPreset::ArchiveMistGrove; break;
        case room04b3::Preset::DeepGrove: intent.preset = worlds::WorldPreset::ArchiveDeepGrove; break;
        case room04b3::Preset::LeafGrove: intent.preset = worlds::WorldPreset::ArchiveLeafGrove; break;
        }
    } else if (isRoom04b2) {
        intent.preset = worlds::WorldPreset::MineralRiverSanctuary;
    } else if (isRoom04b1) {
        intent.preset = worlds::WorldPreset::ContemplativeSanctuary;
    } else {
        switch (parsedRecipe.worldKind) {
        case room03b::WorldKind::ZenBotanicalDojo: intent.preset = worlds::WorldPreset::Zen; break;
        case room03b::WorldKind::BioCyberBlend: intent.preset = worlds::WorldPreset::BioCyber; break;
        case room03b::WorldKind::RetroHangar: intent.preset = worlds::WorldPreset::Hangar; break;
        case room03b::WorldKind::ForestLichtung: intent.preset = worlds::WorldPreset::Forest; break;
        default: throw std::invalid_argument("unsupported Room03B2 world");
        }
    }
    intent.botany = parsedRecipe.botanyOverride.value_or(
        // This candidate's planting is optional; capability admission requires
        // its court, shell and relief, not the independent botanical module.
        intent.preset == worlds::WorldPreset::FlowBridge ? 0.0f :
        intent.preset == worlds::WorldPreset::FlowSanctuary ? (MGFX_HAS_PROC2B_BOTANY ? 0.25f : 0.0f) :
        intent.preset == worlds::WorldPreset::MineralRiverSanctuary ? 0.35f :
        intent.preset == worlds::WorldPreset::Hangar ? 0.25f :
        intent.preset == worlds::WorldPreset::ContemplativeSanctuary ? 0.75f : 1.0f);
    intent.circuitry = parsedRecipe.circuitOverride.value_or(
        (intent.preset == worlds::WorldPreset::FlowSanctuary || intent.preset == worlds::WorldPreset::FlowBridge) ? 0.0f :
        intent.preset == worlds::WorldPreset::MineralRiverSanctuary ? 0.0f :
        intent.preset == worlds::WorldPreset::Zen ? 0.25f :
        intent.preset == worlds::WorldPreset::ContemplativeSanctuary ? 0.15f :
        intent.preset == worlds::WorldPreset::Forest ? 0.0f : 0.8f);
    auto policy = resolveGenerationPolicy(tier, intent.density, allowSelectiveUnlit);
    if (profile.styleTarget == style::SurfaceTarget::Mobile) {
        policy.budget.emitClusteredPunctualLights = false;
        policy.budget.maxPunctualLights = 0u;
    }
    const BoxDeckKeepoutField keepout({0, kDojoDeckY + 1.85f, -2}, {3.9f, 2.0f, 5.8f}, kDojoDeckY, 0.45f);
    // Host-level sequence; leaf bakes alone use these workers.
    mgfx::core::TaskGraph workers(4);
    out.composition = worlds::compileComposition(worlds::prepareWorldPlan(intent, policy), keepout, &workers);
    auto& f = out.facts;
    f.requestedUri = std::move(requestedCanonicalUri);
    f.uri = std::move(effectiveCanonicalUri);
    f.intentSha256 = sha256Hex(f.requestedUri);
    f.semanticSha256 = out.composition.plan.layout.semanticSha256;
    f.outputSha256 = out.composition.contentSha256;
    f.modulesSha256 = out.composition.modulesSha256;
    f.tierName = performanceTierName(tier);
    f.uniqueTriangles = out.composition.cost.geometry.uniqueTriangles;
    f.expandedTriangles = out.composition.cost.geometry.expandedTriangles;
    f.textureBytes = out.composition.cost.uniquePreparedTextureBytes;
    f.preparedComposition.geometryBytes = out.composition.cost.geometry.geometryBytes;
    f.preparedComposition.instances = out.composition.cost.geometry.instances;
    f.preparedComposition.uniqueTextureBytes = out.composition.cost.uniquePreparedTextureBytes;
    if (isRoom05c || isRoom05b) {
        const auto derivativeLimit = generation_policy_detail::multiply(policy.compiler.maxUniqueTriangles,
            sizeof(mgfx::scene::MeshChunk) + sizeof(std::uint32_t), "Flow source derivative limit");
        // Composition admission bounds the domain count to eight. Keep this
        // temporary list borrowed and allocation-free across the check.
        std::array<const mgfx::scene::Scene*, 8> scenes{};
        if (out.composition.domains.size() > scenes.size())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "too many Flow source domains");
        for (std::size_t i = 0; i < out.composition.domains.size(); ++i)
            scenes[i] = &out.composition.domains[i].world.scene;
        const auto cost = admitRoom05cSourcePayload(
            std::span<const mgfx::scene::Scene* const>(scenes.data(), out.composition.domains.size()),
            policy.compiler.maxInstances, derivativeLimit);
        f.preparedComposition.derivativeBytes = cost.derivativeBytes;
        f.preparedComposition.instanceStreamBytes = cost.instanceStreamBytes;
    }
    f.replayItemLimit = policy.maxReplayItems;
    for (const auto& domain : out.composition.domains) {
        Room03B2DomainFacts d;
        d.id = domain.id;
        d.contentSha256 = domain.world.receipt.contentSha256;
        for (const auto& mesh : domain.world.scene.meshes) d.uniqueTriangles += mesh.indices.size() / 3;
        d.expandedTriangles = domain.world.receipt.totalTriangles;
        d.textureBytes = domain.world.receipt.totalTextureBytes;
        d.placementCertified = domain.placementCertified;
        d.clearanceLowerBound = domain.clearanceLowerBound;
        d.placementWorkItems = domain.placementWorkItems;
        if (domain.world.realization) {
            const auto& r = *domain.world.realization;
            Room03B2RealizationFacts realized;
            realized.secondaryRadialSegments = r.secondaryRadialSegments;
            realized.patternTileResolution = r.patternTileResolution;
            realized.degradationStep = r.degradationStep;
            realized.maxChordError = r.maxChordError;
            realized.secondaryLeafFraction = r.secondaryLeafFraction;
            realized.microdetailEnabled = r.microdetailEnabled;
            for (const auto reason : r.retryReasons)
                realized.retryReasons.push_back(static_cast<std::uint32_t>(reason));
            d.realization = std::move(realized);
        }
        f.domains.push_back(std::move(d));
    }
    return out;
}
} // namespace mdojo::procedural2B
