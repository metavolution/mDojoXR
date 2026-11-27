#include "render/DojoPresentationGeneration.h"

#include <cstdio>
#include <exception>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>

#include "app/Proc2BRoomPolicy.h"
#include "app/Room03b2Selection.h"
#include "app/Room05cRecipeGrammar.h"
#ifdef MDOJO_HAS_PROC2B
#include "mgfx/procedural2B/core/ReplayUploadBudget.h"
#endif
#include "mgfx/RenderQuality.h"
#include "mgfx/vk/Common.h"
#include "render/DojoEnvironment.h"
#include "render/DojoProceduralLightPolicy.h"
#include "render/Room03B2ReplacementBudget.h"
#include "render/Proc2BGenerationIdentity.h"
#include "render/WorldRenderContract.h"

namespace mdojo {
namespace {

#ifdef MDOJO_HAS_PROC2B
Room05cReplacementLimits room05cReplacementLimits(room03b2::Tier tier) {
    using namespace mgfx::procedural2B;
    const auto performance = tier == room03b2::Tier::Low ? PerformanceTier::Low :
        tier == room03b2::Tier::Med ? PerformanceTier::Med : PerformanceTier::High;
    const auto policy = resolveGenerationPolicy(performance, 1.0f, true);
    const auto upload = ReplayUploadBudget(policy).summary();
    const auto derivatives = room03b2_replacement_detail::checkedProduct(policy.compiler.maxUniqueTriangles,
        sizeof(mgfx::scene::MeshChunk) + sizeof(std::uint32_t));
    return {policy.compiler.maxGeometryBytes, policy.budget.maxTextureBytes,
            sizeof(mgfx::scene::InstanceData) + sizeof(glm::mat4) + 2u * sizeof(glm::vec4), policy.compiler.maxInstances,
            upload.geometryByteLimit, upload.textureByteLimit,
            upload.instanceByteLimit, upload.stagingByteLimit, derivatives,
            room03b2_replacement_detail::checkedSum(derivatives, derivatives)};
}
#endif

// Keep product URI/profile resolution at the host boundary. The policy below
// receives only admitted tiers and byte facts, with no native dependencies.
Room03B2ReplacementReservation prepareRoom03B2Replacement(
    const Room03B2Facts& active, const DojoPresentationGenerationConfig& candidate,
    style::SurfaceTarget admittedStyleTarget) {
    const auto fallback = admittedStyleTarget == style::SurfaceTarget::Desktop
        ? room03b2::Tier::High : room03b2::Tier::Med;
    const auto activeTier =
        resolveProc2BModernReplacementTier(active.uri, true, fallback);
    const auto candidateTier =
        resolveProc2BModernReplacementTier(candidate.roomAssetPath, false, fallback);
    return reserveRoom03B2Replacement(activeTier,
        {active.nativeTextureBytes, active.nativeTextureByteLimit}, candidateTier);
}

} // namespace

DojoPresentationGeneration::DojoPresentationGeneration(
    mgfx::vk::Context& context,
    mgfx::vk::FrameLoop& frameLoop,
    DojoPresentationGenerationConfig config,
    const style::SceneStyleAssetCache* reusableTextures)
    : m_config(std::move(config)) {
    // Resolve both CPU scene profile and GPU engine contract atomically in one
    // pure pre-Engine step before constructing native Vulkan/scene resources.
    const WorldRenderContract worldContract = resolveWorldRenderContract(m_config);
    m_sceneProfile = worldContract.sceneProfile;
    const auto& engineConfig = worldContract.engineConfig;
    if (m_config.graphics.room01sRecipe != Room01sRenderRecipe::Auto) {
        const auto recipe = room01sRenderRecipeName(m_config.graphics.room01sRecipe);
        std::printf("[mdojoxr] Room01s render request: %.*s (%s; native path/samples resolved by Engine)\n",
                    static_cast<int>(recipe.size()), recipe.data(),
                    m_config.graphics.profile == GraphicsProfile::Mobile
                        ? "Mobile recipe active" : "retained; Desktop envelope active");
    }

    m_engine = std::make_unique<mgfx::Engine>(context, frameLoop, engineConfig);
    m_scene = std::make_unique<DojoScene>(
        *m_engine,
        m_config.roomAssetPath,
        m_config.saberAssetPath,
        m_config.visual,
        m_sceneProfile,
        reusableTextures,
        m_config.sceneThemePath);
    DojoVisualProfile effectiveVisualProfile = m_config.visualProfile;
    if (const auto& procAtmo = m_scene->proceduralAtmosphere(); procAtmo.has_value()) {
        effectiveVisualProfile.atmosphere = *procAtmo;
    }
    applyProceduralLightPolicy(effectiveVisualProfile, m_scene->proceduralLights());
    applyDojoEnvironment(*m_engine, effectiveVisualProfile);
    if (isRoom01sLean(m_config.room01sContent)) {
        std::printf("[mdojoxr] Room01s lean content v%u: matte deck, %u opaque floor guides\n",
                    room01sLeanContentRevision(m_config.room01sContent),
                    m_config.visual.hexGlow && m_sceneProfile.admitHexGlow
                        ? kRoom01sLeanFloorGuideCount : 0u);
    }
}

bool DojoPresentationGeneration::rendererOwnershipChanges(
    const ResolvedGraphicsQuality& requested) const {
    const mgfx::RenderQuality renderer = resolveRendererQuality(requested);
    return requested.content.maxDrawItemsPerFrame !=
               m_engine->config().maxDrawItemsPerFrame ||
           requested.content.maxCullingDrawsPerFrame !=
               m_engine->config().maxCullingDrawsPerFrame ||
           m_engine->assessQualityOwnership(renderer).any();
}

void DojoPresentationGeneration::activateEnvironmentWeather() noexcept {
    if (const auto weather = m_scene->proceduralWeather()) m_engine->setWeather(*weather);
}

DojoPresentationGenerationOwner::DojoPresentationGenerationOwner(
    mgfx::vk::Context& context,
    mgfx::vk::FrameLoop& frameLoop,
    DojoPresentationGenerationConfig initialConfig)
    : m_context(context),
      m_frameLoop(frameLoop),
      m_active(std::make_unique<DojoPresentationGeneration>(
          context, frameLoop, std::move(initialConfig))) {
    m_active->activateEnvironmentWeather();
}

// ============================================================================
// [EDUCATIONAL: Transactional Presentation Generation Replacement]
// ----------------------------------------------------------------------------
// Fault-Tolerance Invariant:
//   Switching graphics quality at runtime (e.g., Mobile Low <-> High, or
//   direct single-pass <-> 2-phase HZB indirect culling) replaces GPU-owned
//   pipelines, render targets, and cooked scene textures without touching the
//   live OpenXR/WSI transport or authoritative gameplay state.
//
// Admission and Publication Protocol:
//   1. Admit: Prepare CPU configuration and replacement image reservation.
//      Rejected intent must not stall accepted GPU work.
//   2. Quiesce: Wait for in-flight GPU command buffers (`waitIdleChecked()`).
//   3. Prepare: Construct a complete `candidate` generation off to the side,
//      seeding its CPU texture cache from `m_active->scene().styleAssetCache()`
//      so unchanged ASTC/BC7 textures are reused without disk/transcode churn.
//   4. Commit / Rollback: If `candidate` construction succeeds, atomically
//      `m_active.swap(candidate)` (noexcept) and destroy the retired generation.
//      If any allocation or shader compile throws, `m_active` remains untouched
//      and authoritative.
// ============================================================================
GraphicsQualityTransitionReceipt
DojoPresentationGenerationOwner::transitionGraphicsQuality(
    ResolvedGraphicsQuality requested) {
    // Receipt/recovery mirrors must not allocate after the native owner commits.
    static_assert(std::is_nothrow_copy_assignable_v<ResolvedGraphicsQuality>);
    GraphicsQualityTransitionReceipt receipt;
    receipt.requested = requested;
    receipt.qualityGeneration = m_qualityGeneration;
    receipt.effective = m_active->config().graphics;
    if (sameGraphicsSelection(requested, m_active->config().graphics)) {
        return receipt;
    }

    receipt.phase = GraphicsQualityTransitionPhase::Admission;
    // This owner replaces only Engine/Scene. Never retire the active generation
    // to attempt a mechanism change that its retained Context cannot enable.
    if (mgfx::vk::fragmentDensityConflictsWithShadingRate(
            m_context.device().fragmentDensityDevicePlan(),
            resolveRendererQuality(requested).variableRateShadingEnabled)) {
        receipt.status = GraphicsQualityTransitionStatus::Rejected;
        receipt.failure = GraphicsQualityTransitionFailure::NativeDeviceReconstructionRequired;
        receipt.rendererOwnershipChanged = true;
        receipt.setDiagnostic(
            "KHR shading rate on a density-backed device requires presentation-island reconstruction");
        return receipt;
    }

    receipt.rendererOwnershipChanged = m_active->rendererOwnershipChanges(requested);
    std::unique_ptr<DojoPresentationGeneration> candidate;
    try {
        // CPU-only admission comes first. Config/fact copies and B2 reservations
        // can fail while the accepted generation remains completely usable;
        // none of that work requires a device-wide retirement wait.
        if (m_qualityGeneration == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("graphics-quality generation counter exhausted");
        DojoPresentationGenerationConfig candidateConfig = m_active->config();
        candidateConfig.graphics = requested;
        // Check the shared CPU room/render policy before retirement. Native
        // resource and device validation still belong to Engine construction.
        std::optional<Room03B2ReplacementReservation> room03b2Reservation;
        std::optional<Room05cReplacementReservation> room05cReservation;
        {
            // Engine config may borrow candidateConfig's HUD font path. Retire
            // this temporary contract before moving that config into a generation.
            const auto admitted = resolveWorldRenderContract(candidateConfig);
            if (const auto* modern2B = findProc2BModernRoomByUri(candidateConfig.roomAssetPath)) {
                const auto activeFacts = m_active->scene().sceneAdoptionFacts();
                if (!activeFacts.room03b2)
                    throw std::runtime_error("Room03B2 active residency facts are unavailable");
                room03b2Reservation = prepareRoom03B2Replacement(
                    *activeFacts.room03b2, candidateConfig, admitted.sceneProfile.styleTarget);
#ifdef MDOJO_HAS_PROC2B
                if (modern2B->usesFlowReplacementBudget) {
                    const auto fallback = admitted.sceneProfile.styleTarget == style::SurfaceTarget::Desktop
                        ? room03b2::Tier::High : room03b2::Tier::Med;
                    const auto oldTier = resolveProc2BModernReplacementTier(activeFacts.room03b2->uri, true, fallback);
                    const auto newTier = resolveProc2BModernReplacementTier(candidateConfig.roomAssetPath, false, fallback);
                    room05cReservation = reserveRoom05cReplacement(*room03b2Reservation,
                        *activeFacts.room03b2, room05cReplacementLimits(oldTier), room05cReplacementLimits(newTier));
                }
#endif
            }
        }

        // Only an admitted candidate may interrupt active native work. This is
        // still before Engine/Scene construction, upload or native publication.
        receipt.phase = GraphicsQualityTransitionPhase::Retirement;
        const VkResult retireResult = m_frameLoop.waitIdleChecked();
        receipt.presentationResult = retireResult;
        if (graphicsQualityResultInvalidatesPresentation(retireResult)) {
            throw mgfx::vk::VulkanError(
                retireResult == VK_ERROR_DEVICE_LOST
                    ? "device lost while retiring active work for graphics-quality replacement"
                    : "surface lost while retiring active work for graphics-quality replacement",
                retireResult);
        }
        if (retireResult != VK_SUCCESS) {
            receipt.status = GraphicsQualityTransitionStatus::Rejected;
            receipt.failure = GraphicsQualityTransitionFailure::PresentationUnavailable;
            receipt.setDiagnostic(
                "could not retire active GPU work before graphics-quality replacement");
            return receipt;
        }

        receipt.phase = GraphicsQualityTransitionPhase::CandidateConstruction;
        candidate = std::make_unique<DojoPresentationGeneration>(
            m_context, m_frameLoop, std::move(candidateConfig),
            &m_active->scene().styleAssetCache());

        receipt.phase = GraphicsQualityTransitionPhase::CandidateVerification;
        if (room03b2Reservation) {
            const auto candidateFacts = candidate->scene().sceneAdoptionFacts();
            if (!candidateFacts.room03b2)
                throw std::runtime_error("Room03B2 candidate residency facts are unavailable");
            if (!proc2BGenerationIdentityMatches(m_active->config().roomAssetPath,
                    candidate->config().roomAssetPath, candidateFacts))
                throw std::runtime_error("Proc2B candidate identity differs from the configured request");
            const auto& facts = *candidateFacts.room03b2;
            verifyRoom03B2Replacement(*room03b2Reservation,
                {facts.nativeTextureBytes, facts.nativeTextureByteLimit}, facts.textureBytes);
            if (room05cReservation) verifyRoom05cReplacement(*room05cReservation, facts);
        }

    } catch (const mgfx::vk::VulkanError& error) {
        // A private candidate is destroyed when this function returns or throws.
        // Rolling it back cannot restore the accepted generation's lost native
        // surface/device. Preserve that exact typed fault for the host instead
        // of producing a misleading "keeping previous generation" receipt.
        if (graphicsQualityResultInvalidatesPresentation(error.result())) throw;
        receipt.status = GraphicsQualityTransitionStatus::Rejected;
        receipt.failure = GraphicsQualityTransitionFailure::CandidatePreparationFailed;
        receipt.presentationResult = error.result();
        receipt.setDiagnostic(error.what());
        return receipt;
    }
    catch (const std::exception& error) {
        receipt.status = GraphicsQualityTransitionStatus::Rejected;
        receipt.failure = GraphicsQualityTransitionFailure::CandidatePreparationFailed;
        receipt.setDiagnostic(error.what());
        return receipt;
    } catch (...) {
        receipt.status = GraphicsQualityTransitionStatus::Rejected;
        receipt.failure = GraphicsQualityTransitionFailure::CandidatePreparationFailed;
        receipt.setDiagnostic(
            "unknown exception while preparing dojo presentation generation");
        return receipt;
    }

    // Only a fully admitted candidate reaches publication. Rejection handling
    // ends above: it must never label an already-published owner as rolled back.
    // Swap, weather activation, counter advance and receipt copies are value-only
    // nonthrowing work. candidate now owns the retired generation until return.
    m_active.swap(candidate);
    m_active->activateEnvironmentWeather();
    ++m_qualityGeneration;

    receipt.status = GraphicsQualityTransitionStatus::Applied;
    receipt.failure = GraphicsQualityTransitionFailure::None;
    receipt.effective = m_active->config().graphics;
    receipt.qualityGeneration = m_qualityGeneration;
    receipt.presentationResult = VK_SUCCESS;
    receipt.phase = GraphicsQualityTransitionPhase::Publication;

    const auto reuse = m_active->scene().styleAssetCache().reuseObservation();
    if (reuse.seededTextures != 0) {
        std::printf(
            "[mdojoxr] quality CPU texture reuse: %zu/%zu seeded entries, %.2f MiB reused\n",
            reuse.reusedTextures, reuse.seededTextures,
            static_cast<double>(reuse.reusedPayloadBytes) / (1024.0 * 1024.0));
    }
    return receipt;
}

} // namespace mdojo
