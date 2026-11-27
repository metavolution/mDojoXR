#pragma once

// ============================================================================
// [EDUCATIONAL: Pure Read-Only Gameplay Presentation Projection]
// ----------------------------------------------------------------------------
// Architectural Invariant:
//   `DojoGameplayDraw.h` is a pure function:
//     (SessionReadView, TrackingFrame, SaberTrail, GameplayImpactFx) -> DrawCalls
//   Gameplay owns authoritative truth (`SessionRuntime` / `GameSystem`); this
//   module never mutates simulation state, RNG seeds, or collision outcomes.
//   If the Vulkan swapchain or OpenXR compositor skips a frame or reconstructs
//   the GPU device mid-run, skipping `drawDojoGameplay` has zero effect on
//   session outcomes or `.mdojoxr` replay parity.
//
// Optical & TBDR Design:
//   - Core saber geometry, practice targets, drones, bolts, and short-lived
//     contact bursts (`GameplayImpactFx`) submit through the opaque/emissive
//     path (`draw.draw(...)`), encoding state and kinetic energy (`boltEnergyBand`)
//     via HDR linear radiance (`RGB > 1.0`) rather than alpha-blended particles.
//   - Soft saber/target glow and motion-readability traces (`SaberTrail`)
//     use `draw.drawTranslucent(...)`, which executes inside the fused single
//     TBDR scene pass on `Mobile High`/`Desktop` and is cleanly omitted on
//     `Mobile Low` debug presets.
//   - Room01s's explicit halo recipe may replace the opaque proximity shell
//     with at most two soft target discs; opaque cores and hit tests stay shared.
//     Its saber uses one soft ribbon plus an end-on cap during cross-fade.
// ============================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include <glm/gtc/constants.hpp>

#include "assets/DojoAssetLibrary.h"
#include "gameplay/SaberController.h"
#include "mgfx/Engine.h"
#include "render/DojoMGFXBridge.h"
#include "render/DojoRenderState.h"
#include "render/AnalyticalBounds.h"
#include "render/GameplayImpactFx.h"
#include "render/PracticeRoundVisual.h"
#include "render/MeleeDroneGlow.h"
#include "render/SaberTrail.h"
#include "render/SpatialCoachingIntent.h"
#include "render/Room01sTargetGlow.h"
#include "render/Room01sSaberGlow.h"
#include "session/SessionReadView.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct DojoSaberDrawResources {
    const LoadedAsset* saberAsset = nullptr;
    const mgfx::math::mat4* saberHandleFit = nullptr;
    const mgfx::vk::Mesh* fallbackCube = nullptr;
    const mgfx::vk::Mesh* bladeMesh = nullptr;

    mgfx::MaterialHandle fallbackHandleMaterial{};
    mgfx::MaterialHandle offHandMarkerMaterial{};
    mgfx::MaterialHandle bladeMaterial{};
    mgfx::MaterialHandle bladeAuraMaterial = mgfx::kInvalidMaterial;
    mgfx::MaterialHandle bladeTrailMaterial = mgfx::kInvalidMaterial;
    bool saberTrailEnabled = false;
    const mgfx::vk::Mesh* saberGlowRibbonMesh = nullptr;
    const mgfx::vk::Mesh* saberGlowCapMesh = nullptr;
    mgfx::MaterialHandle saberGlowMaterial = mgfx::kInvalidMaterial;
    Room01sGlowShape glowShape = Room01sGlowShape::Reference;
    bool castDynamicShadows = true;

    [[nodiscard]] constexpr bool hasLocalGlow() const noexcept {
        return saberGlowRibbonMesh && saberGlowCapMesh &&
               saberGlowMaterial != mgfx::kInvalidMaterial;
    }

    [[nodiscard]] constexpr bool hasSaberTrail() const noexcept {
        return saberTrailEnabled && bladeMesh &&
               bladeTrailMaterial != mgfx::kInvalidMaterial;
    }
};

struct DojoTargetDrawResources {
    const mgfx::vk::Mesh* sphereMesh = nullptr;
    mgfx::MaterialHandle targetMaterial{};
    mgfx::MaterialHandle targetHitMaterial{};
    const mgfx::vk::Mesh* targetGlowMesh = nullptr;
    mgfx::MaterialHandle targetGlowMaterial = mgfx::kInvalidMaterial;
    Room01sGlowShape glowShape = Room01sGlowShape::Reference;
    bool castDynamicShadows = true;

    [[nodiscard]] constexpr bool hasLocalGlow() const noexcept {
        return targetGlowMesh && targetGlowMaterial != mgfx::kInvalidMaterial;
    }
};

struct DojoCombatDrawResources {
    const mgfx::vk::Mesh* sphereMesh = nullptr;
    const mgfx::vk::Mesh* bladeMesh = nullptr;
    mgfx::MaterialHandle targetHitMaterial{};
    mgfx::MaterialHandle droneMaterial{};
    std::array<mgfx::MaterialHandle, kMeleeDroneGlowCount> meleeDroneGlowMaterials{};
    mgfx::MaterialHandle boltMaterial{};
    std::array<mgfx::MaterialHandle, kBoltEnergyMaterialCount> returnedBoltMaterials{};
};

struct DojoGameplayDrawResources {
    const LoadedAsset* saberAsset = nullptr;
    const mgfx::math::mat4* saberHandleFit = nullptr;

    const mgfx::vk::Mesh* fallbackCube = nullptr;
    const mgfx::vk::Mesh* bladeMesh = nullptr;
    const mgfx::vk::Mesh* sphereMesh = nullptr;

    mgfx::MaterialHandle fallbackHandleMaterial{};
    mgfx::MaterialHandle offHandMarkerMaterial{};
    mgfx::MaterialHandle bladeMaterial{};
    mgfx::MaterialHandle bladeAuraMaterial = mgfx::kInvalidMaterial;
    mgfx::MaterialHandle bladeTrailMaterial = mgfx::kInvalidMaterial;
    bool saberTrailEnabled = false;
    mgfx::MaterialHandle targetMaterial{};
    mgfx::MaterialHandle targetHitMaterial{};
    mgfx::MaterialHandle droneMaterial{};
    std::array<mgfx::MaterialHandle, kMeleeDroneGlowCount> meleeDroneGlowMaterials{};
    mgfx::MaterialHandle boltMaterial{};
    std::array<mgfx::MaterialHandle, kBoltEnergyMaterialCount> returnedBoltMaterials{};

    const mgfx::vk::Mesh* targetGlowMesh = nullptr;
    mgfx::MaterialHandle targetGlowMaterial = mgfx::kInvalidMaterial;

    const mgfx::vk::Mesh* saberGlowRibbonMesh = nullptr;
    const mgfx::vk::Mesh* saberGlowCapMesh = nullptr;
    mgfx::MaterialHandle saberGlowMaterial = mgfx::kInvalidMaterial;
    Room01sGlowShape glowShape = Room01sGlowShape::Reference;
    bool castDynamicShadows = true;

    [[nodiscard]] constexpr DojoSaberDrawResources saberSlice() const noexcept {
        return DojoSaberDrawResources{
            .saberAsset             = saberAsset,
            .saberHandleFit         = saberHandleFit,
            .fallbackCube           = fallbackCube,
            .bladeMesh              = bladeMesh,
            .fallbackHandleMaterial = fallbackHandleMaterial,
            .offHandMarkerMaterial  = offHandMarkerMaterial,
            .bladeMaterial          = bladeMaterial,
            .bladeAuraMaterial      = bladeAuraMaterial,
            .bladeTrailMaterial     = bladeTrailMaterial,
            .saberTrailEnabled      = saberTrailEnabled,
            .saberGlowRibbonMesh    = saberGlowRibbonMesh,
            .saberGlowCapMesh       = saberGlowCapMesh,
            .saberGlowMaterial      = saberGlowMaterial,
            .glowShape              = glowShape,
            .castDynamicShadows     = castDynamicShadows,
        };
    }

    [[nodiscard]] constexpr DojoTargetDrawResources targetSlice() const noexcept {
        return DojoTargetDrawResources{
            .sphereMesh        = sphereMesh,
            .targetMaterial    = targetMaterial,
            .targetHitMaterial = targetHitMaterial,
            .targetGlowMesh = targetGlowMesh,
            .targetGlowMaterial = targetGlowMaterial,
            .glowShape = glowShape,
            .castDynamicShadows = castDynamicShadows,
        };
    }

    [[nodiscard]] constexpr DojoCombatDrawResources combatSlice() const noexcept {
        return DojoCombatDrawResources{
            .sphereMesh              = sphereMesh,
            .bladeMesh               = bladeMesh,
            .targetHitMaterial       = targetHitMaterial,
            .droneMaterial           = droneMaterial,
            .meleeDroneGlowMaterials = meleeDroneGlowMaterials,
            .boltMaterial            = boltMaterial,
            .returnedBoltMaterials   = returnedBoltMaterials,
        };
    }

    [[nodiscard]] constexpr operator DojoSaberDrawResources() const noexcept {
        return saberSlice();
    }
    [[nodiscard]] constexpr operator DojoTargetDrawResources() const noexcept {
        return targetSlice();
    }
    [[nodiscard]] constexpr operator DojoCombatDrawResources() const noexcept {
        return combatSlice();
    }
};

// Pure energy/emissive and spatial-coaching HUD primitives do not cast physical
// shadows; excluding them from ShadowPass halves their vertex submissions while
// preventing dark shadow blobs underneath glowing blades, bolts, and HUD beacons.
inline constexpr mgfx::DrawOptions kNoShadowDrawOpts{
    .features = {.shadows = false},
};

// This local sink seam lets the exact blade/glow submissions be inspected
// without a window or a translucent render pass. Admission and handle drawing
// remain owned by drawGameplaySaber; callers supply its admitted blade model
// and a non-null blade mesh.
template <typename DrawSink>
inline void drawGameplaySaberBlade(DrawSink& draw,
                                   const DojoSaberDrawResources& r,
                                   const SaberSegment& saber,
                                   const mgfx::math::mat4& bladeModel,
                                   const TrackingFrame& tracking) {
    // Preserve canonical reach, but keep visual thickness separate from contact
    // assistance. Alpha mode alone does not route DrawQueue submissions: use
    // the translucent sink so the aura blends without writing opaque depth.
    // The sink skips the aura when a debug Low tier owns no transparency pass.
    if (r.hasLocalGlow()) {
        if (tracking.headsetTracked) {
            const auto& head = tracking.headsetPose.position;
            const auto glow = room01sSaberGlowProjection(
                saber.base, saber.tip, kSaberVisualCoreRadius,
                kSaberVisualAuraRadius * 2.5f, mgfx::math::vec3(head[0], head[1], head[2]),
                r.glowShape);
            if (glow.ribbonOpacity > 0.0f) {
                draw.drawTranslucent(*r.saberGlowRibbonMesh, r.saberGlowMaterial,
                    glow.ribbonModel, mgfx::math::vec4(0.06f, 0.50f, 2.4f, glow.ribbonOpacity),
                    kNoShadowDrawOpts);
            }
            if (glow.capOpacity > 0.0f) {
                draw.drawTranslucent(*r.saberGlowCapMesh, r.saberGlowMaterial,
                    glow.capModel, mgfx::math::vec4(0.06f, 0.50f, 2.4f, glow.capOpacity),
                    kNoShadowDrawOpts);
            }
        }
    } else if (r.bladeAuraMaterial != mgfx::kInvalidMaterial) {
        // Both cylinders use the same emitter-to-tip axis and length. Scale
        // only the two radial columns instead of recomputing its rotation.
        // Local-glow generations may intentionally omit this material. If a
        // partial resource bundle cannot use either glow, keep the core and
        // do not submit an invalid material to the translucent queue.
        const glm::mat4 auraModel = saberCylinderAuraModel(bladeModel);
        draw.drawTranslucent(*r.bladeMesh, r.bladeAuraMaterial,
                             auraModel, mgfx::math::vec4(1.0f), kNoShadowDrawOpts);
    }
    draw.draw(*r.bladeMesh, r.bladeMaterial,
              bladeModel,
              mgfx::math::vec4(1.0f), kNoShadowDrawOpts);
}

inline void drawGameplaySaber(mgfx::Drawable& draw,
                              const DojoSaberDrawResources& r,
                              const SaberSegment& saber,
                              bool saberValid,
                              const TrackingFrame& tracking) {
    if (!r.bladeMesh) return;

    // Tracking validity does not guarantee that float geometry arithmetic is
    // representable. Reject an unusable visual instead of submitting an
    // identity or non-finite blade transform to the renderer.
    const auto state = liveSaberDrawState(saber, saberValid, tracking.rightControllerPose);
    if (!state.visible) return;
    const auto& gripModel = state.grip;
    const auto& bladeModel = state.blade;
    const mgfx::DrawOptions handleOpts = r.castDynamicShadows ? mgfx::DrawOptions{} : kNoShadowDrawOpts;
    if (r.saberAsset && r.saberAsset->valid && r.saberHandleFit) {
        const auto handleModel = saberHandleDrawModel(gripModel, r.saberHandleFit,
                                                       SaberController::kEmitterOffsetFromGrip);
        if (handleModel)
            drawSceneHandle(draw, r.saberAsset->handle, *handleModel,
                            mgfx::math::vec4(1.0f), 1.0f, r.castDynamicShadows);
    } else if (r.fallbackCube) {
        const auto handleModel = saberHandleDrawModel(gripModel, nullptr,
                                                       SaberController::kEmitterOffsetFromGrip);
        if (handleModel)
            draw.draw(*r.fallbackCube, r.fallbackHandleMaterial, *handleModel,
                      mgfx::math::vec4(1.0f), handleOpts);
    }
    drawGameplaySaberBlade(draw, r, saber, bladeModel, tracking);
}

// Motion readability for Desktop/Quest: faint, short-lived translucent traces
// of resolved poses. They never write opaque depth or use the live blade's hot
// emissive material. The translucent sink skips them in debug tiers without it.
template <typename DrawSink>
inline void drawGameplaySaberTrail(DrawSink& draw,
                                   const DojoSaberDrawResources& r,
                                   const SaberTrail& trail,
                                   const SpatialCoachingIntent& coaching) {
    if (!r.hasSaberTrail()) return;

    const auto trailSamples = trail.samples();
    if (trailSamples.empty()) return;

    // A stationary saber retains a seed and possibly expired-looking samples
    // for motion history. Skip their instance/bounds preparation when none can
    // contribute visible coverage; history itself remains owned by SaberTrail.
    std::size_t visibleEnd = trailSamples.size();
    while (visibleEnd > 0 && saberTrailOpacity(trailSamples[visibleEnd - 1]) <= 0.0f)
        --visibleEnd;
    if (visibleEnd == 0) return;

    std::array<mgfx::vk::InstanceData, SaberTrail::kMaxSamples> trailInstances{};
    std::size_t trailCount = 0;
    AnalyticalBoundsAccumulator trailBounds{};

    const bool smoothArcCoach = coaching.cue == SpatialCoachingCue::SmoothArc;
    // Iterate oldest-to-newest so painter's order (faintest/oldest behind
    // brightest/newest) is preserved within the single instanced translucent draw.
    for (std::size_t rev = visibleEnd; rev > 0; --rev) {
        const SaberTrailSample& sample = trailSamples[rev - 1u];
        const float opacity = saberTrailOpacity(sample);
        if (opacity <= 0.0f) continue;
        const float intensity = saberTrailIntensity(sample);
        if (intensity <= 0.0f) continue;

        const glm::vec3 blade = sample.segment.tip - sample.segment.base;
        if (glm::dot(blade, blade) < 1.0e-8f) continue;
        mgfx::math::vec4 tint(0.10f + 0.16f * intensity,
                              0.42f + 0.33f * intensity,
                              0.72f + 0.25f * intensity,
                              1.0f);
        float radiusScale = 0.42f + 0.18f * intensity;
        if (smoothArcCoach) {
            // Reuse the actual recent saber path as the spatial referent for
            // "smooth arcs" instead of incorrectly pointing at the target.
            // This is visual emphasis only; FlowQuality remains the metric owner.
            tint = glm::mix(tint, targetPromptTint(MovementPromptId::JerkyMotion), 0.38f);
            radiusScale += 0.08f * coaching.strength01;
        }
        // Coaching may alter color/width, but never restore opaque coverage.
        tint.a = opacity;
        const float segmentRadius = kSaberVisualCoreRadius * radiusScale;
        const glm::mat4 model =
            saberBladeModel(sample.segment, segmentRadius);
        // Each retained sample emits at most one instance, and both arrays
        // share SaberTrail::kMaxSamples, so overflow is impossible.
        trailInstances[trailCount++] = mgfx::vk::InstanceData{model, tint};
        trailBounds.includeSegment(sample.segment.base, sample.segment.tip, segmentRadius);
    }

    if (trailCount > 0) {
        const mgfx::math::BoundingSphere bounds = trailBounds.finish();
        draw.drawTranslucentInstanced(
            *r.bladeMesh, r.bladeTrailMaterial,
            std::span<const mgfx::vk::InstanceData>{trailInstances.data(), trailCount},
            mgfx::math::mat4(1.0f), mgfx::math::vec4(1.0f),
            kNoShadowDrawOpts, &bounds);
    }
}

// The roster shares curriculum/coaching inputs, while hit flash is per target.
// Snapshot the inputs once per synchronous roster submission so cached colors
// cannot accidentally be reused with a different curriculum or prompt. These
// are presentation copies, not owners of gameplay state.
struct TargetPresentationTintCache {
    TargetPresentationTintCache(const PracticeRoundModel& round,
                                const BasicDrillModel& drill,
                                bool allowMixedGuidance,
                                const SpatialCoachingIntent& coaching)
        : prompt(targetReachCoachingPrompt(coaching)),
          promptTint(targetPromptTint(prompt)), round(round), drill(drill),
          allowMixedGuidance(allowMixedGuidance) {}

    const MovementPromptId prompt;
    const mgfx::math::vec4 promptTint;
    const PracticeRoundModel round;
    const BasicDrillModel drill;
    const bool allowMixedGuidance;
    std::optional<mgfx::math::vec4> ordinary;
    std::optional<mgfx::math::vec4> flashing;

    [[nodiscard]] const mgfx::math::vec4& resolve(bool isFlashing) {
        auto& value = isFlashing ? flashing : ordinary;
        if (!value) {
            value = practiceTargetPresentationTint(
                prompt, promptTint, round, drill, isFlashing, allowMixedGuidance);
        }
        return *value;
    }
};

template <typename DrawSink>
inline bool drawGameplayTargetWithTintCache(DrawSink& draw,
                               const DojoTargetDrawResources& r,
                               const Target* target,
                               float hitFlash01,
                               float targetGuidancePhase01,
                               TargetPresentationTintCache& tintCache,
                               const SaberSegment& saber,
                               bool saberValid,
                               float swingMotion01,
                               const TrackingFrame* tracking = nullptr,
                               bool allowLocalGlow = true,
                               float floorY = kRoom01sTargetAuthoredFloorY,
                               bool* localGlowSubmitted = nullptr) {
    if (localGlowSubmitted) *localGlowSubmitted = false;
    if (!r.sphereMesh || !target) return false;  // combat levels have no practice target

    const TargetDrawState targetDraw = targetDrawState(
        *target, hitFlash01, targetGuidancePhase01);
    if (targetDraw.visible) {
        const auto& promptTint = tintCache.promptTint;
        // The optional disc is usable only when its mesh and material belong
        // to the same complete presentation resource set. A partial set uses
        // the existing opaque proximity fallback instead of queuing an invalid
        // material; slot and tracking gates still apply to a complete set.
        const bool glowAvailable = r.hasLocalGlow();
        const bool opaqueHalo = !glowAvailable && !targetDraw.flashing;
        const bool localGlow = glowAvailable && allowLocalGlow && tracking &&
            tracking->headsetTracked != 0;
        // Proximity only affects these optional visual paths. Targets outside
        // the bounded glow budget need no segment-distance calculation.
        const float proximity = opaqueHalo || localGlow
            ? targetSaberProximity01(*target, saber, saberValid) : 0.0f;
        if (opaqueHalo && proximity > 0.0f) {
            // Preserve the historical opaque shell for the baseline recipe.
            // Room01s local glow uses the depth-read-only disc below instead.
            draw.draw(*r.sphereMesh, r.targetHitMaterial,
                      targetProximityHaloModel(*target, proximity, swingMotion01),
                      promptTint, kNoShadowDrawOpts);
        }
        mgfx::math::vec4 targetTint = tintCache.resolve(targetDraw.flashing);
        // Arrival is a per-target, bounded accent over the existing coaching
        // tint; it creates no extra draw and never changes alpha or hit state.
        const float arrivalGain = 1.0f + 0.20f * targetDraw.arrivalEmphasis;
        targetTint.r *= arrivalGain;
        targetTint.g *= arrivalGain;
        targetTint.b *= arrivalGain;
        const mgfx::DrawOptions coreOpts = r.castDynamicShadows ? mgfx::DrawOptions{} : kNoShadowDrawOpts;
        draw.draw(*r.sphereMesh,
                  targetDraw.flashing ? r.targetHitMaterial : r.targetMaterial,
                  targetDraw.model, targetTint, coreOpts);
        if (localGlow) {
            // A cut target's existing flash counts down from one to zero.
            // Smooth its two glow discs to zero as the target disappears,
            // without adding particles or changing the opaque hit silhouette.
            const float flashLife = targetDraw.flash01;
            const float glowFade = !target->alive && targetDraw.flashing
                ? flashLife * flashLife * (3.0f - 2.0f * flashLife) : 1.0f;
            // A vanishingly small remaining flash can underflow the eased
            // fade to zero. The opaque core was already submitted; two fully
            // transparent discs would only spend a slot and raster work.
            if (glowFade == 0.0f) return true;
            // The projection owns the validated uniform scale; use it directly
            // instead of recovering it via a square root of the model matrix.
            const float coreRadius = targetDraw.radius;
            const auto shape = room01sGlowShapeParams(r.glowShape);
            const float motion = targetPresentationUnitValue(swingMotion01);
            const float outerRadius = coreRadius *
                (shape.targetRadiusScale + shape.targetProximityScale * proximity +
                 shape.targetMotionScale * proximity * motion);
            auto color = targetDraw.flashing ? mgfx::math::vec3(1.8f, 1.05f, 0.22f)
                : glm::mix(mgfx::math::vec3(1.2f, 0.12f, 0.06f),
                           mgfx::math::vec3(1.6f, 0.75f, 0.12f), proximity);
            color *= mgfx::math::vec3(targetTint);
            const auto& head = tracking->headsetPose.position;
            const auto glow = room01sTargetGlowProjection(
                target->position, coreRadius, outerRadius, {head[0], head[1], head[2]}, r.glowShape);
            if (glow.visible) {
                // Reuse the arrival envelope already driving the core. This
                // briefly makes a newly interactive target easier to find,
                // without adding a draw, timer or second gameplay state.
                const float opacity = (targetDraw.flashing ? 0.24f :
                    0.08f + 0.12f * proximity + 0.08f * targetDraw.arrivalEmphasis)
                    * glow.opacityScale * glowFade;
                draw.drawTranslucent(*r.targetGlowMesh, r.targetGlowMaterial,
                                     glow.model, mgfx::math::vec4(color, opacity), kNoShadowDrawOpts);
                if (localGlowSubmitted) *localGlowSubmitted = true;
            }
            // Second bounded target disc slot (<= kRoom01sTargetGlowLimit):
            // project a horizontal contact-shadow + state-energy grounding pool
            // onto the Room01s arena floor beneath the floating target when
            // dynamic shadow maps are disabled on the unlit floor.
            if (!r.castDynamicShadows) {
                const auto ground = room01sTargetFloorGroundingProjection(
                    target->position, coreRadius, outerRadius, r.glowShape, floorY);
                if (ground.visible) {
                    const mgfx::math::vec3 groundColor = color * (0.16f + 0.12f * proximity);
                    const float groundOpacity = (targetDraw.flashing ? 0.34f :
                        0.26f + 0.10f * proximity + 0.04f * targetDraw.arrivalEmphasis)
                        * ground.opacityScale * glowFade;
                    draw.drawTranslucent(*r.targetGlowMesh, r.targetGlowMaterial,
                                         ground.model, mgfx::math::vec4(groundColor, groundOpacity),
                                         kNoShadowDrawOpts);
                    if (localGlowSubmitted) *localGlowSubmitted = true;
                }
            }
        }
    }
    return targetDraw.visible;
}

// Standalone target submissions keep their original interface, but own a
// fresh snapshot so a caller cannot attach an unrelated roster's cache.
template <typename DrawSink>
inline bool drawGameplayTarget(DrawSink& draw,
                               const DojoTargetDrawResources& r,
                               const Target* target,
                               float hitFlash01,
                               float targetGuidancePhase01,
                               const PracticeRoundModel& practiceRound,
                               const BasicDrillModel& basicDrill,
                               bool allowMixedGuidance,
                               const SaberSegment& saber,
                               bool saberValid,
                               const SpatialCoachingIntent& coaching,
                               float swingMotion01,
                               const TrackingFrame* tracking = nullptr,
                               bool allowLocalGlow = true,
                               float floorY = kRoom01sTargetAuthoredFloorY) {
    TargetPresentationTintCache tintCache(practiceRound, basicDrill, allowMixedGuidance, coaching);
    return drawGameplayTargetWithTintCache(draw, r, target, hitFlash01,
                                          targetGuidancePhase01, tintCache,
                                          saber, saberValid, swingMotion01,
                                          tracking, allowLocalGlow, floorY);
}

inline void drawTrackedOffHand(mgfx::Drawable& draw,
                               const DojoSaberDrawResources& r,
                               const TrackingFrame& tracking) {
    if (!r.fallbackCube) return;
    const auto marker = trackedOffHandMarkerDrawModel(tracking);
    if (!marker) return;
    draw.draw(*r.fallbackCube, r.offHandMarkerMaterial,
              *marker,
              mgfx::math::vec4(1.0f), kNoShadowDrawOpts);
}

template <typename DrawSink>
inline void drawOffHandGuardBeacon(DrawSink& draw,
                                   const DojoTargetDrawResources& r,
                                   const TrackingFrame& tracking,
                                   const SpatialCoachingIntent& coaching) {
    if (!r.sphereMesh || coaching.cue != SpatialCoachingCue::OffHandGuard) return;
    const OffHandGuardBeaconState beacon = offHandGuardBeaconState(tracking);
    if (!beacon.visible) return;
    draw.draw(*r.sphereMesh, r.targetHitMaterial, beacon.model, beacon.tint,
              kNoShadowDrawOpts);
}

template <typename DrawSink>
inline void drawOffHandMotionBeacon(DrawSink& draw,
                                    const DojoTargetDrawResources& r,
                                    const TrackingFrame& tracking,
                                    const SpatialCoachingIntent& coaching) {
    if (!r.sphereMesh || coaching.cue != SpatialCoachingCue::OffHandMotion) return;
    const OffHandMotionBeaconState beacon = offHandMotionBeaconState(tracking);
    if (!beacon.visible) return;
    draw.draw(*r.sphereMesh, r.targetHitMaterial, beacon.model, beacon.tint,
              kNoShadowDrawOpts);
}

template <typename DrawSink>
inline void drawReachFocusBeacon(DrawSink& draw,
                                 const DojoTargetDrawResources& r,
                                 const ReachFocusHint& hint,
                                 const SpatialCoachingIntent& coaching,
                                 const TrackingFrame& tracking) {
    if (!r.sphereMesh || coaching.cue != SpatialCoachingCue::ReachFocus) return;
    const ReachFocusBeaconState beacon = reachFocusBeaconState(hint, tracking);
    if (!beacon.visible) return;
    draw.draw(*r.sphereMesh, r.targetHitMaterial, beacon.model, beacon.tint,
              kNoShadowDrawOpts);
}

// Keep the production emitter testable with the same queue-backed sink used
// for bolt submissions; runtime continues to pass Drawable.
template <typename DrawSink>
inline void emitDroneAndWaveVisuals(DrawSink& draw,
                                    const DojoCombatDrawResources& r,
                                    std::span<const Drone> drones) {
    if (!r.sphereMesh) return;

    constexpr std::size_t kMaxPipInstances = 48;
    // Most frames have no charge satellites. Keep the fixed batch on the
    // stack, but construct its 48 instance records only for the first valid pip.
    std::optional<std::array<mgfx::vk::InstanceData, kMaxPipInstances>> pipInstances;
    std::size_t pipCount = 0;
    AnalyticalBoundsAccumulator pipBounds{};
    const auto flushPips = [&] {
        if (pipCount == 0) return;
        const mgfx::math::BoundingSphere bounds = pipBounds.finish();
        // drawInstanced copies the records to its frame arena synchronously;
        // this fixed storage can then be reused by the next chunk.
        draw.drawInstanced(*r.sphereMesh, r.targetHitMaterial,
                           std::span<const mgfx::vk::InstanceData>{pipInstances->data(), pipCount},
                           mgfx::math::mat4(1.0f), mgfx::math::vec4(1.0f),
                           kNoShadowDrawOpts, &bounds);
        pipCount = 0;
        pipBounds = {};
    };

    for (const Drone& d : drones) {
        if (!dronePositionRenderable(d.position)) continue;
        const bool buzz = d.variant == DroneVariant::Buzzsaw;
        const bool modeledCutAfterglow = buzz && !d.alive &&
            d.modeledCutColorSeconds > 0.0f && d.committedModeledCut.candidate();
        if (!d.alive && !modeledCutAfterglow) continue;

        const float chargeGlow = std::isfinite(d.stateTimer)
            ? CombatArena::chargeGlow01(d) : 0.0f;
        if (buzz) {
            // Color + material emission are the entire current melee visual.
            // The HDR emission matches the state and feeds existing High bloom;
            // Low remains a readable solid-colored sphere without bloom.
            MeleeDroneGlow visual = MeleeDroneGlow::Hover;
            if (modeledCutAfterglow) {
                visual = MeleeDroneGlow::ModeledArcadeCut;
            } else if (d.stoppedUngradedColorSeconds > 0.0f) {
                visual = MeleeDroneGlow::StoppedUngraded;
            } else {
                switch (d.state) {
                    case DroneState::Telegraph:
                        visual = chargeGlow < 0.55f
                            ? MeleeDroneGlow::RevStarting : MeleeDroneGlow::RevReady;
                        break;
                    case DroneState::Lunging:
                        visual = MeleeDroneGlow::Dash;
                        break;
                    case DroneState::Recovering:
                        visual = MeleeDroneGlow::Recover;
                        break;
                    case DroneState::Idle:
                        break;
                }
            }
            glm::mat4 model = glm::translate(glm::mat4(1.0f), d.position);
            model = glm::scale(model, glm::vec3(CombatArena::kBuzzsawBodyRadius));
            draw.draw(*r.sphereMesh, r.meleeDroneGlowMaterials[meleeDroneGlowIndex(visual)],
                      model);
            continue;
        }

        // Ranged marksmen use their existing material; melee uses its own palette.
        const float glow = chargeGlow;
        mgfx::math::vec4 tint(1.0f);
        if (glow > 0.0f) {
            const mgfx::math::vec4 hot(2.6f, 2.3f, 1.7f, 1.0f);
            tint = glm::mix(tint, hot, glow);
        }
        glm::mat4 m = glm::translate(mgfx::math::mat4(1.0f), d.position);
        m = glm::scale(m, mgfx::math::vec3(CombatArena::kDroneRadius));
        draw.draw(*r.sphereMesh, r.droneMaterial, m, tint);

        // Quest-readable pre-fire tell: one, then two, then three satellites
        // reveal the charge progression. They remain presentation-only and use
        // bounded non-shadow batches for larger encounters.
        if (glow > 0.0f) {
            constexpr float kOrbitRadius = CombatArena::kDroneRadius * 1.65f;
            const int visiblePips = marksmanChargePipCount(glow);
            const MarksmanChargeStyle style = marksmanChargeStyle(glow);
            for (int pip = 0; pip < visiblePips; ++pip) {
                const auto offset = marksmanChargePipOffset(d.stateTimer, pip, kOrbitRadius);
                if (!offset) continue;
                const glm::vec3 pipPos = d.position + *offset;
                if (!dronePositionRenderable(pipPos)) continue;
                const float scaledPipRadius = style.radius(pip);
                glm::mat4 pipModel = glm::translate(glm::mat4(1.0f), pipPos);
                pipModel = glm::scale(pipModel, glm::vec3(scaledPipRadius));
                if (!pipInstances) pipInstances.emplace();
                if (pipCount == kMaxPipInstances) flushPips();
                mgfx::vk::InstanceData instance{pipModel, style.tint(pip)};
                // Material emission does not inherit instance tint. Add a
                // small tinted contribution only to the final pip so its
                // urgency cue also reaches the emissive shader path.
                instance.pbrOverride.w = style.emission(pip);
                (*pipInstances)[pipCount++] = instance;
                pipBounds.includeSphere(pipPos, scaledPipRadius);
            }
        }
    }

    flushPips();
}

// The sink is normally Drawable; a queue-backed fixture can exercise this
// exact submission path without constructing an Engine or rendering a frame.
template <typename DrawSink>
inline void emitBlasterBoltVisuals(DrawSink& draw,
                                   const DojoCombatDrawResources& r,
                                   std::span<const Bolt> bolts) {
    // The head and tracer are independent cues. A missing optional mesh must
    // not suppress the other available representation of a hostile bolt.
    if (!r.sphereMesh && !r.bladeMesh) return;
    // CombatArena exposes its fixed bolt roster even between attacks. Find the
    // first live slot before preparing per-material instance storage; using the
    // iterator below also avoids scanning that inactive prefix a second time.
    const auto firstActive = std::find_if(bolts.begin(), bolts.end(),
                                          [](const Bolt& bolt) { return bolt.active; });
    if (firstActive == bolts.end()) return;

    // Bucket incoming and returned tracers/heads by material for instancing.
    constexpr std::size_t kMaterialBuckets = 1 + kBoltEnergyMaterialCount;
    constexpr std::size_t kMaxBoltsPerBucket = CombatArena::kMaxBolts;
    using BoltInstances = std::array<mgfx::vk::InstanceData, kMaxBoltsPerBucket>;
    // Construct the full per-material array only when a drawable actually
    // reaches that bucket. A typical frame uses a small subset of the six
    // palettes; capacity and storage stay fixed even when all are active.
    std::array<std::optional<BoltInstances>, kMaterialBuckets> tracerBuckets{};
    std::array<std::optional<BoltInstances>, kMaterialBuckets> headBuckets{};
    std::array<std::size_t, kMaterialBuckets> tracerCounts{};
    std::array<std::size_t, kMaterialBuckets> headCounts{};
    std::array<AnalyticalBoundsAccumulator, kMaterialBuckets> tracerBounds{};
    std::array<AnalyticalBoundsAccumulator, kMaterialBuckets> headBounds{};
    std::array<mgfx::MaterialHandle, kMaterialBuckets> bucketMaterials{};
    bucketMaterials[0] = r.boltMaterial;
    std::copy(r.returnedBoltMaterials.begin(), r.returnedBoltMaterials.end(),
              bucketMaterials.begin() + 1);

    for (auto it = firstActive; it != bolts.end(); ++it) {
        const Bolt& b = *it;
        if (!b.active) continue;
        const auto state = boltDrawState(b.position, b.velocity, b.deflected,
                                        b.kineticEnergyJ, b.kineticEnergyValid);
        if (!state.visible) continue;
        const std::size_t bucket = b.deflected
            ? (1u + boltEnergyMaterialIndex(state.energyBand))
            : 0u;
        const mgfx::MaterialHandle material = bucketMaterials[bucket];
        if (r.bladeMesh) {
            const auto tracer = boltTracerDrawState(b.position, state);
            if (tracer.visible) {
                if (tracerCounts[bucket] < kMaxBoltsPerBucket) {
                    if (!tracerBuckets[bucket]) tracerBuckets[bucket].emplace();
                    (*tracerBuckets[bucket])[tracerCounts[bucket]++] =
                        mgfx::vk::InstanceData{tracer.model, mgfx::math::vec4(1.0f)};
                    tracerBounds[bucket].includeSegment(
                        tracer.segment.base, tracer.segment.tip, state.tracerRadiusM);
                } else {
                    draw.draw(*r.bladeMesh, material, tracer.model,
                              mgfx::math::vec4(1.0f), kNoShadowDrawOpts);
                }
            }
        }

        if (!r.sphereMesh) continue;
        // A compact emissive head prevents the tracer from reading as a distant
        // line segment and makes return-fire direction obvious in peripheral VR.
        glm::mat4 head = glm::translate(glm::mat4(1.0f), b.position);
        head = glm::scale(head, glm::vec3(state.headRadiusM));
        if (headCounts[bucket] < kMaxBoltsPerBucket) {
            if (!headBuckets[bucket]) headBuckets[bucket].emplace();
            (*headBuckets[bucket])[headCounts[bucket]++] =
                mgfx::vk::InstanceData{head, mgfx::math::vec4(1.0f)};
            headBounds[bucket].includeSphere(b.position, state.headRadiusM);
        } else {
            draw.draw(*r.sphereMesh, material, head,
                      mgfx::math::vec4(1.0f), kNoShadowDrawOpts);
        }
    }

    for (std::size_t bucket = 0; bucket < kMaterialBuckets; ++bucket) {
        if (tracerCounts[bucket] > 0) {
            const mgfx::math::BoundingSphere bounds = tracerBounds[bucket].finish();
            draw.drawInstanced(
                *r.bladeMesh, bucketMaterials[bucket],
                std::span<const mgfx::vk::InstanceData>{
                    tracerBuckets[bucket]->data(), tracerCounts[bucket]},
                mgfx::math::mat4(1.0f), mgfx::math::vec4(1.0f),
                kNoShadowDrawOpts, &bounds);
        }
        if (headCounts[bucket] > 0) {
            const mgfx::math::BoundingSphere bounds = headBounds[bucket].finish();
            draw.drawInstanced(
                *r.sphereMesh, bucketMaterials[bucket],
                std::span<const mgfx::vk::InstanceData>{
                    headBuckets[bucket]->data(), headCounts[bucket]},
                mgfx::math::mat4(1.0f), mgfx::math::vec4(1.0f),
                kNoShadowDrawOpts, &bounds);
        }
    }
}

inline void drawGameplayDronesAndBolts(mgfx::Drawable& draw,
                                       const DojoCombatDrawResources& r,
                                       std::span<const Drone> drones,
                                       std::span<const Bolt> bolts) {
    emitDroneAndWaveVisuals(draw, r, drones);
    emitBlasterBoltVisuals(draw, r, bolts);
}

inline void submitSaberPresentation(mgfx::Drawable& draw,
                                    const DojoSaberDrawResources& saberResources,
                                    const SessionReadView& session,
                                    const SpatialCoachingIntent& coaching,
                                    const TrackingFrame& tracking,
                                    const SaberTrail& saberTrail) {
    drawGameplaySaberTrail(draw, saberResources, saberTrail, coaching);
    drawGameplaySaber(draw, saberResources, session.saber, session.saberValid, tracking);
    drawTrackedOffHand(draw, saberResources, tracking);
}

inline void emitTrackingAndSaberVisuals(mgfx::Drawable& draw,
                                        const DojoGameplayDrawResources& resources,
                                        const SessionReadView& session,
                                        const SpatialCoachingIntent& coaching,
                                        const TrackingFrame& tracking,
                                        const SaberTrail& saberTrail) {
    submitSaberPresentation(
        draw, resources.saberSlice(), session, coaching, tracking, saberTrail);
}

template <typename DrawSink>
inline void emitWellnessStationVisuals(DrawSink& draw,
                                       const DojoTargetDrawResources& targetResources,
                                       const SessionReadView& session,
                                       const SpatialCoachingIntent& coaching,
                                       const TrackingFrame& tracking) {
    // SpatialCoachingIntent already selects a single world-space cue. Keep
    // that authority visible here and visit only the corresponding projector.
    switch (coaching.cue) {
        case SpatialCoachingCue::OffHandGuard:
            drawOffHandGuardBeacon(draw, targetResources, tracking, coaching);
            break;
        case SpatialCoachingCue::OffHandMotion:
            drawOffHandMotionBeacon(draw, targetResources, tracking, coaching);
            break;
        case SpatialCoachingCue::ReachFocus:
            drawReachFocusBeacon(draw, targetResources, session.reachFocus, coaching, tracking);
            break;
        case SpatialCoachingCue::None:
        case SpatialCoachingCue::TargetReach:
        case SpatialCoachingCue::SmoothArc:
            break;
    }
}

// Each slot covers one target's local discs. Only an actual disc submission
// consumes a slot, so a near-eye or otherwise rejected glow cannot hide a
// later target's cue. The callback owns the presentation admission decision.
template <typename DrawTarget>
inline void forEachCombatTargetGlowSlot(std::span<const Target> targets,
                                        DrawTarget&& drawTarget) {
    std::size_t localGlowSlots = 0;
    for (const Target& target : targets) {
        const bool allowLocalGlow = localGlowSlots < kRoom01sTargetGlowLimit;
        if (drawTarget(target, allowLocalGlow) && allowLocalGlow) ++localGlowSlots;
    }
}

template <typename DrawSink>
inline void emitCombatTargetVisuals(DrawSink& draw,
                                    const DojoTargetDrawResources& targetResources,
                                    const SessionReadView& session,
                                    const SpatialCoachingIntent& coaching,
                                    const SaberTrail& saberTrail,
                                    const TrackingFrame* tracking = nullptr,
                                    float floorY = kRoom01sTargetAuthoredFloorY) {
    if (!targetResources.sphereMesh || session.practiceTargets.empty()) return;
    const float swingMotion01 = saberTrailLatestMotion01(saberTrail);
    const bool singleTarget = session.practiceTargets.size() == 1;
    const bool allowMixedGuidance = mixedDrillGuidanceAllowed(session.basicTraining);
    TargetPresentationTintCache tintCache(session.practiceRound, session.basicDrill,
                                           allowMixedGuidance, coaching);
    forEachCombatTargetGlowSlot(session.practiceTargets, [&](const Target& target, bool allowLocalGlow) {
        const float flash = singleTarget
            ? session.targetFlash01 : target.hitFlash01;
        bool submittedGlow = false;
        drawGameplayTargetWithTintCache(draw, targetResources, &target,
                                        flash, session.targetGuidancePhase01,
                                        tintCache, session.saber, session.saberValid,
                                        swingMotion01, tracking, allowLocalGlow, floorY,
                                        &submittedGlow);
        return submittedGlow;
    });
}

inline void submitTargetPresentation(mgfx::Drawable& draw,
                                     const DojoTargetDrawResources& targetResources,
                                     const SessionReadView& session,
                                     const SpatialCoachingIntent& coaching,
                                     const TrackingFrame& tracking,
                                     const SaberTrail& saberTrail,
                                     float floorY = kRoom01sTargetAuthoredFloorY) {
    emitWellnessStationVisuals(draw, targetResources, session, coaching, tracking);
    emitCombatTargetVisuals(draw, targetResources, session, coaching, saberTrail, &tracking, floorY);
}

// The same bounded production path can be exercised with a queue-backed sink.
template <typename DrawSink>
inline void drawGameplayImpactFx(DrawSink& draw,
                                 const DojoCombatDrawResources& r,
                                 const GameplayImpactFx& impactFx) {
    const auto samples = impactFx.samples();
    if (!r.sphereMesh || samples.empty()) return;

    // Delayed milestone cues can occupy history before they are drawable.
    // Resolve the first visible sample before setting up the instance batch;
    // reuse its projection so no admitted cue is resolved twice.
    auto firstVisible = samples.begin();
    GameplayImpactVisual firstVisual;
    while (firstVisible != samples.end() &&
           !resolveGameplayImpactVisual(*firstVisible, firstVisual))
        ++firstVisible;
    if (firstVisible == samples.end()) return;

    // The history and instance array share the same fixed capacity, so every
    // admitted sample fits without a separate per-item draw fallback.
    std::array<mgfx::vk::InstanceData, GameplayImpactFx::kMaxSamples> fxInstances{};
    std::size_t fxCount = 0;
    AnalyticalBoundsAccumulator fxBounds{};

    for (auto it = firstVisible; it != samples.end(); ++it) {
        const GameplayImpactFxSample& fx = *it;
        GameplayImpactVisual visual;
        if (it == firstVisible) visual = firstVisual;
        else if (!resolveGameplayImpactVisual(fx, visual)) continue;
        const float radius = visual.radius;
        const mgfx::math::vec4 tint = visual.tint;
        glm::mat4 model = glm::translate(glm::mat4(1.0f), fx.position);
        model = glm::scale(model, radius * visual.axisScale);
        fxInstances[fxCount++] = mgfx::vk::InstanceData{model, tint};
        fxBounds.includeSphere(fx.position, radius);
    }

    if (fxCount > 0) {
        const mgfx::math::BoundingSphere bounds = fxBounds.finish();
        draw.drawInstanced(*r.sphereMesh, r.targetHitMaterial,
                           std::span<const mgfx::vk::InstanceData>{fxInstances.data(), fxCount},
                           mgfx::math::mat4(1.0f), mgfx::math::vec4(1.0f),
                           kNoShadowDrawOpts, &bounds);
    }
}

inline void submitDroneAndBoltPresentation(mgfx::Drawable& draw,
                                           const DojoCombatDrawResources& combatResources,
                                           const SessionReadView& session,
                                           const GameplayImpactFx& impactFx) {
    if (session.combat.available) {
        emitDroneAndWaveVisuals(draw, combatResources, session.combat.drones);
        emitBlasterBoltVisuals(draw, combatResources, session.combat.bolts);
    }
    drawGameplayImpactFx(draw, combatResources, impactFx);
}

// ============================================================================
// [EDUCATIONAL: Composable 5-Stage Gameplay Visual Projection Pipeline]
// ----------------------------------------------------------------------------
// `drawDojoGameplay` decomposes one frozen `SessionReadView` step into three
// narrow resource sub-slices (`saberSlice`, `targetSlice`, `combatSlice`) and
// five orthogonal, side-effect-free visual emitters:
//   1. `emitTrackingAndSaberVisuals` (`submitSaberPresentation`): Left-hand
//      tracking proxy, right-hand saber hilt glTF, canonical blade core
//      (`bladeMaterial`), single-sided translucent aura (`bladeAuraMaterial`),
//      and motion trail (`SaberTrail`).
//   2. `emitWellnessStationVisuals` +
//   3. `emitCombatTargetVisuals` (`submitTargetPresentation`): Spatial coaching
//      beacons (off-hand guard, bilateral motion, reach-focus) plus practice/
//      wellness spheres, proximity halo, curriculum/round progress tint, and
//      hit-flash swap (`targetHitMaterial`).
//   4. `emitDroneAndWaveVisuals` +
//   5. `emitBlasterBoltVisuals` (`submitDroneAndBoltPresentation`): Ranged
//      marksman drones + pre-fire satellites, melee buzzsaw state-telegraph
//      drones (`meleeDroneGlowMaterials`), incoming/returned bolts
//      (`returnedBoltMaterials`), and bounded contact bursts (`drawGameplayImpactFx`).
// ============================================================================
inline void drawDojoGameplay(mgfx::Drawable& draw,
                             const DojoGameplayDrawResources& resources,
                             const SessionReadView& session,
                             const SpatialCoachingIntent& coaching,
                             const TrackingFrame& tracking,
                             const SaberTrail& saberTrail,
                             const GameplayImpactFx& impactFx,
                             float floorY = kRoom01sTargetAuthoredFloorY) {
    submitSaberPresentation(
        draw, resources.saberSlice(), session, coaching, tracking, saberTrail);
    submitTargetPresentation(
        draw, resources.targetSlice(), session, coaching, tracking, saberTrail, floorY);
    submitDroneAndBoltPresentation(
        draw, resources.combatSlice(), session, impactFx);
}

}  // namespace mdojo
