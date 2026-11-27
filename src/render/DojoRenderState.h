#pragma once

// Pure presentation math for the shared Desktop/Quest dojo scene.
//
// Gameplay owns truth (`SaberSegment`, `Target`, the combat arena).
// The renderer only needs stable model matrices. Keeping this layer header-only
// and Vulkan-free lets tests validate draw preparation without constructing
// mGFX, a window, or GPU resources.

#include <algorithm>
#include <cmath>
#include <optional>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "gameplay/Saber.h"
#include "gameplay/Target.h"
#include "movement/MovementCoverage.h"
#include "tracking/BodyPosture.h"
#include "tracking/TrackingPoseMath.h"
#include "render/BoltEnergyFeedback.h"
#include "render/SaberVisualAdmission.h"

namespace mdojo {

// Presentation admission only: never repair or change the combat state.
[[nodiscard]] inline bool dronePositionRenderable(const glm::vec3& position) noexcept {
    return std::isfinite(position.x) && std::isfinite(position.y) &&
           std::isfinite(position.z);
}

// Give the pre-fire tell three readable stages without creating gameplay state.
// Invalid input never generates a cue; values above one stay bounded at three.
[[nodiscard]] inline int marksmanChargePipCount(float charge) noexcept {
    if (!std::isfinite(charge) || charge <= 0.0f) return 0;
    if (charge >= 2.0f / 3.0f) return 3;
    return charge >= 1.0f / 3.0f ? 2 : 1;
}

// One charge projection supplies all three visual channels. The last pip's
// color, size and additive emission share an eased final-third envelope; this
// presentation-only cue does not guarantee the attack will complete.
struct MarksmanChargeStyle {
    glm::vec4 baseTint{1.0f};
    float baseRadius = 0.0f;
    float finalEmphasis = 0.0f;

    [[nodiscard]] glm::vec4 tint(int pip) const noexcept {
        glm::vec4 result = baseTint;
        if (pip == 2) {
            result.g += 0.35f * finalEmphasis;
            result.b += 0.60f * finalEmphasis;
        }
        return result;
    }
    [[nodiscard]] float radius(int pip) const noexcept {
        return pip == 2 ? baseRadius * (1.0f + 0.18f * finalEmphasis) : baseRadius;
    }
    [[nodiscard]] float emission(int pip) const noexcept {
        return pip == 2 ? 0.5f * finalEmphasis : 0.0f;
    }
};

[[nodiscard]] inline MarksmanChargeStyle marksmanChargeStyle(float charge) noexcept {
    const float bounded = std::isfinite(charge) ? glm::clamp(charge, 0.0f, 1.0f) : 0.0f;
    const float phase = glm::clamp((bounded - 2.0f / 3.0f) * 3.0f, 0.0f, 1.0f);
    return {{1.25f + bounded, 0.78f + 0.55f * bounded, 0.32f, 1.0f},
            0.034f * (0.75f + 0.45f * bounded),
            phase * phase * (3.0f - 2.0f * phase)};
}

// The satellites use two different angular frequencies. Validate the actual
// float arithmetic before sin/cos so even a finite, extreme timer cannot emit
// a non-finite instance transform.
[[nodiscard]] inline std::optional<glm::vec3> marksmanChargePipOffset(
    float timer, int pip, float orbitRadius) noexcept {
    if (!std::isfinite(timer) || !std::isfinite(orbitRadius) || orbitRadius < 0.0f ||
        pip < 0 || pip >= 3) return std::nullopt;
    constexpr float kPi = 3.14159265358979323846f;
    const float phase = timer * 8.0f;
    const float angle = phase + static_cast<float>(pip) * (2.0f * kPi / 3.0f);
    const float verticalAngle = angle * 1.37f;
    if (!std::isfinite(phase) || !std::isfinite(angle) || !std::isfinite(verticalAngle))
        return std::nullopt;
    return glm::vec3(std::cos(angle) * orbitRadius,
                     std::sin(verticalAngle) * 0.075f,
                     std::sin(angle) * orbitRadius);
}

struct BoltDrawState {
    BoltEnergyBand energyBand = BoltEnergyBand::Unknown;
    glm::vec3 direction{0.0f};
    float headRadiusM = 0.040f;
    float tailLengthM = 0.42f;
    float tracerRadiusM = 0.024f;
    bool visible = false;
    bool hasTracer = false;
};

// A stationary physical return is still an object. It has a head marker, but
// no fabricated tracer axis. Marker dimensions are presentation, not hitboxes.
inline BoltDrawState boltDrawState(const glm::vec3& position, const glm::vec3& velocity,
                                  bool returned, float energyJ, bool energyValid) noexcept {
    BoltDrawState state;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(position[i]) || !std::isfinite(velocity[i])) return state;
    }
    const float speed = glm::length(velocity);
    // Squaring finite float components can overflow even though their direction
    // is well-defined. Keep ordinary gameplay on the existing float path and
    // normalize that rare overflow case in double precision instead.
    if (!std::isfinite(speed)) {
        const glm::dvec3 wideVelocity(velocity);
        const double wideSpeed = glm::length(wideVelocity);
        if (!std::isfinite(wideSpeed) || wideSpeed <= 0.0) return state;
        state.direction = glm::vec3(wideVelocity / wideSpeed);
        state.hasTracer = true;
    } else {
        state.hasTracer = speed >= 1.0e-4f;
        if (state.hasTracer) state.direction = velocity / speed;
    }
    state.visible = true;
    if (returned) {
        state.energyBand = returnedBoltEnergyBand(energyJ, energyValid);
        const auto& style = boltEnergyStyle(state.energyBand);
        state.headRadiusM = style.headRadiusM;
        state.tailLengthM = style.tailLengthM;
        state.tracerRadiusM = 0.028f;
    }
    return state;
}

// Visible energy filament, independent of the gameplay contact/assist radius.
// A 24 mm core sits inside the hilt; the 36 mm translucent envelope adds color
// without turning the blade into a thick solid tube. Length still comes from
// the canonical emitter -> tip segment.
inline constexpr float kSaberVisualCoreRadius = SaberGeometry::kCoreRadius;
inline constexpr float kSaberVisualAuraRadius = SaberGeometry::kGlowRadius;

struct TargetDrawState {
    bool visible = false;
    bool flashing = false;
    float flash01 = 0.0f;
    float arrivalEmphasis = 0.0f;
    float radius = 0.0f; // Validated world-space radius of the submitted sphere.
    glm::mat4 model{1.0f};
};

// A prompt-gated station for the supporting hand. It deliberately uses the
// headset pose only as a local visual frame; it neither changes controller
// input nor imposes any gameplay constraint. A solid sphere keeps the cue
// readable in desktop preview without adding a transparency path.
struct OffHandGuardBeaconState {
    bool visible = false;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f};
};

// Current-hand emphasis for the bilateral-motion prompt. Unlike the guard
// station above this cue does not prescribe a destination; it simply makes the
// already-tracked supporting hand conspicuous so "move your off-hand too" has a
// direct spatial referent. It remains presentation-only and fixed to recorder
// truth for the current controller pose.
struct OffHandMotionBeaconState {
    bool visible = false;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f};
};

// A quiet spatial answer to the reach grid's "where next?" suggestion. It
// appears only while no immediate movement prompt needs the player's attention.
struct ReachFocusBeaconState {
    bool visible = false;
    // Presentation-only self-check: 0 points opposite the suggested reach,
    // 1 points into it. It never feeds analytics, scoring, or target policy.
    float alignment01 = 0.0f;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f};
};

inline glm::vec4 targetPromptTint(MovementPromptId prompt);

inline glm::quat yAxisToDirection(const glm::vec3& dir) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const float d = glm::dot(up, dir);
    const glm::vec3 cross = glm::cross(up, dir);
    const float sine = glm::length(cross);
    // Only exactly parallel axes need a fallback. A wide dot-product
    // threshold snaps near-vertical poses away from the canonical saber tip.
    if (sine == 0.0f) {
        return d >= 0.0f ? glm::quat(1.0f, 0.0f, 0.0f, 0.0f)
                         : glm::quat(0.0f, 1.0f, 0.0f, 0.0f);
    }
    return glm::angleAxis(std::atan2(sine, d), cross / sine);
}

inline glm::mat4 gripPoseModel(const TrackingPose& pose) {
    glm::mat4 model(1.0f);
    model = glm::translate(model, posePosition(pose));
    model = model * glm::mat4_cast(poseRotation(pose));
    return model;
}

inline glm::mat4 saberBladeModel(const SaberSegment& saber, float radius) {
    const glm::vec3 delta = saber.tip - saber.base;
    const float lengthSquared = glm::dot(delta, delta);
    // Compare before sqrt: rounding at the boundary must not make an
    // admitted segment fall back to the identity model at the world origin.
    if (lengthSquared <= kMinSaberVisualLengthSquared) return glm::mat4(1.0f);
    const float len = std::sqrt(lengthSquared);

    glm::mat4 model(1.0f);
    model = glm::translate(model, (saber.base + saber.tip) * 0.5f);
    model = model * glm::mat4_cast(yAxisToDirection(delta / len));
    model = glm::scale(model, glm::vec3(radius, len, radius));
    return model;
}

struct LiveSaberDrawState {
    bool visible = false;
    glm::mat4 grip{1.0f};
    glm::mat4 blade{1.0f};
};

inline bool finiteSaberMatrix(const glm::mat4& matrix) noexcept {
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[column][row])) return false;
    return true;
}

struct BoltTracerDrawState {
    SaberSegment segment{};
    glm::mat4 model{1.0f};
    bool visible = false;
};

// Tracer and head have independent admission: a finite bolt may be so far
// from the origin that its short tail rounds to zero in float coordinates.
[[nodiscard]] inline BoltTracerDrawState boltTracerDrawState(
    const glm::vec3& position, const BoltDrawState& bolt) noexcept {
    BoltTracerDrawState tracer;
    if (!bolt.visible || !bolt.hasTracer || !std::isfinite(bolt.tracerRadiusM) ||
        bolt.tracerRadiusM <= 0.0f || !std::isfinite(bolt.tailLengthM) ||
        bolt.tailLengthM <= 0.0f) return tracer;
    tracer.segment = {position - bolt.direction * bolt.tailLengthM, position};
    const glm::vec3 delta = tracer.segment.tip - tracer.segment.base;
    if (!usableSaberVisualLengthSquared(glm::dot(delta, delta))) return tracer;
    tracer.model = saberBladeModel(tracer.segment, bolt.tracerRadiusM);
    tracer.visible = finiteSaberMatrix(tracer.model);
    return tracer;
}

// Prepare the shared live draw only after the canonical segment can form a
// finite transform. Rejection is presentation-only and lasts one frame.
inline LiveSaberDrawState liveSaberDrawState(const SaberSegment& saber,
                                             bool valid,
                                             const TrackingPose& gripPose) noexcept {
    LiveSaberDrawState state;
    if (!valid) return state;
    const glm::vec3 delta = saber.tip - saber.base;
    const float lengthSquared = glm::dot(delta, delta);
    if (!usableSaberVisualLengthSquared(lengthSquared)) return state;
    state.grip = gripPoseModel(gripPose);
    state.blade = saberBladeModel(saber, kSaberVisualCoreRadius);
    state.visible = finiteSaberMatrix(state.grip) && finiteSaberMatrix(state.blade);
    return state;
}

inline glm::mat4 saberCylinderAuraModel(const glm::mat4& blade) noexcept {
    constexpr float scale = kSaberVisualAuraRadius / kSaberVisualCoreRadius;
    return glm::scale(blade, glm::vec3(scale, 1.0f, scale));
}

inline glm::mat4 saberHandleFitToAabb(const glm::vec3& aabbMin,
                                      const glm::vec3& aabbMax,
                                      float targetHalfExtent = 0.14f) {
    const glm::vec3 centre = (aabbMin + aabbMax) * 0.5f;
    const glm::vec3 ext = (aabbMax - aabbMin) * 0.5f;
    const float maxHalf = std::max({ext.x, ext.y, ext.z, 1.0e-6f});
    const float scale = targetHalfExtent / maxHalf;

    glm::mat4 fit(1.0f);
    fit = glm::scale(fit, glm::vec3(scale));
    fit = glm::translate(fit, -centre);
    return fit;
}

// Shortest-arc rotation taking unit vector `from` onto unit vector `to`.
inline glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to) {
    const float d = glm::dot(from, to);
    if (d > 0.9999f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (d < -0.9999f) {
        // Any axis perpendicular to `from` works for the 180° case.
        glm::vec3 axis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), from);
        if (glm::dot(axis, axis) < 1.0e-6f)
            axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), from);
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    const glm::vec3 axis = glm::normalize(glm::cross(from, to));
    return glm::angleAxis(std::acos(glm::clamp(d, -1.0f, 1.0f)), axis);
}

// Fit a saber GLB to the grip: rotate the model's blade axis (asset-space
// direction the blade runs along — models are often authored in a leaning
// display pose) onto -Z so it agrees with SaberSegment's grip-forward blade
// convention, scale the blade-axis extent to `totalLength`, recentre on the
// AABB centre, and anchor the pommel end at the grip origin.
inline glm::mat4 saberModelFitToGrip(const glm::vec3& aabbMin,
                                     const glm::vec3& aabbMax,
                                     const glm::vec3& bladeAxisInModel,
                                     float totalLength = 1.1f) {
    const glm::vec3 axis = glm::normalize(bladeAxisInModel);
    const glm::vec3 centre = (aabbMin + aabbMax) * 0.5f;

    // Extent along the blade axis: project the AABB half-diagonal.
    const glm::vec3 he = (aabbMax - aabbMin) * 0.5f;
    const float halfLen = std::max(
        std::abs(he.x * axis.x) + std::abs(he.y * axis.y) + std::abs(he.z * axis.z),
        1.0e-6f);
    const float scale = totalLength / (2.0f * halfLen);

    glm::mat4 fit(1.0f);
    fit = glm::translate(fit, glm::vec3(0.0f, 0.0f, -0.5f * totalLength));
    fit = fit * glm::mat4_cast(rotationBetween(axis, glm::vec3(0.0f, 0.0f, -1.0f)));
    fit = glm::scale(fit, glm::vec3(scale));
    fit = glm::translate(fit, -centre);
    return fit;
}

inline glm::mat4 fallbackSaberHandleModel(const glm::mat4& gripModel,
                                           float handleLength) {
    // OpenXR grip-forward is local -Z, the same axis used by the canonical
    // blade. Anchor the fallback at the grip and extend it to the emitter
    // instead of drawing the old Y-axis-centred cube through the controller.
    glm::mat4 model = glm::translate(
        gripModel, glm::vec3(0.0f, 0.0f, -0.5f * handleLength));
    return glm::scale(model, glm::vec3(0.05f, 0.05f, handleLength));
}

// Individually finite matrices may overflow when composed. A rejected handle
// is optional presentation content and must not suppress the canonical blade.
inline std::optional<glm::mat4> saberHandleDrawModel(
        const glm::mat4& grip, const glm::mat4* fit, float fallbackLength) noexcept {
    const glm::mat4 model = fit ? grip * *fit : fallbackSaberHandleModel(grip, fallbackLength);
    if (!finiteSaberMatrix(model)) return std::nullopt;
    return model;
}

// Presentation-only controller proxy. The left hand has no gameplay mesh, but
// showing a compact marker makes mock, desktop, and replay tracking legible
// without granting the renderer any input or simulation authority.
inline glm::mat4 trackedHandMarkerModel(const TrackingPose& pose) {
    return glm::scale(gripPoseModel(pose), glm::vec3(0.020f, 0.025f, 0.045f));
}

// Canonical admission guarantees finite pose components, not that quaternion
// arithmetic can be represented as a finite render matrix.
inline std::optional<glm::mat4> trackedHandMarkerDrawModel(const TrackingPose& pose) noexcept {
    const glm::mat4 model = trackedHandMarkerModel(pose);
    if (!finiteSaberMatrix(model)) return std::nullopt;
    return model;
}

// The proxy is optional presentation geometry. A near-eye grip can place
// the viewer inside it or across the near plane; hide it without changing pose
// truth, gameplay, or the separate guard and motion coaching beacons.
[[nodiscard]] inline std::optional<glm::mat4> trackedOffHandMarkerDrawModel(
        const TrackingFrame& tracking) noexcept {
    if (!tracking.headsetTracked || !tracking.leftControllerTracked) return std::nullopt;
    const glm::vec3 separation = posePosition(tracking.leftControllerPose) -
                                 posePosition(tracking.headsetPose);
    const float distanceSquared = glm::dot(separation, separation);
    constexpr float kMinHeadDistance = 0.20f;
    if (!std::isfinite(distanceSquared) || distanceSquared <= kMinHeadDistance * kMinHeadDistance)
        return std::nullopt;
    return trackedHandMarkerDrawModel(tracking.leftControllerPose);
}

// Return a compact, head-relative guard station for an already-admitted
// off-hand coaching cue. Keeping the station
// level prevents ordinary head pitch from pulling the coaching cue into the
// floor or ceiling. The left side is intentional: `OffHandPassive` is defined
// by MovementCoverage as passive left-hand motion.
inline OffHandGuardBeaconState offHandGuardBeaconState(const TrackingFrame& tracking) {
    OffHandGuardBeaconState state;
    if (tracking.headsetTracked == 0 || tracking.leftControllerTracked == 0) {
        return state;
    }

    const glm::vec3 guardPosition =
        BodyPosture::offHandGuardStationPosition(tracking.headsetPose);
    if (!std::isfinite(guardPosition.x) || !std::isfinite(guardPosition.y) ||
        !std::isfinite(guardPosition.z)) return state;

    state.visible = true;
    state.model = glm::translate(glm::mat4(1.0f), guardPosition);
    state.model = glm::scale(state.model, glm::vec3(0.075f));
    state.tint = targetPromptTint(MovementPromptId::OffHandPassive);
    return state;
}

// Highlight the current tracked off-hand position without inventing a target
// station. This is used only after SpatialCoachingIntent has selected bilateral
// motion as the single active world cue.
inline OffHandMotionBeaconState offHandMotionBeaconState(
    const TrackingFrame& tracking) {
    OffHandMotionBeaconState state;
    if (tracking.leftControllerTracked == 0) return state;
    const glm::vec3 handPosition = posePosition(tracking.leftControllerPose);
    if (!std::isfinite(handPosition.x) || !std::isfinite(handPosition.y) ||
        !std::isfinite(handPosition.z)) return state;

    state.visible = true;
    state.model = glm::translate(glm::mat4(1.0f), handPosition);
    state.model = glm::scale(state.model, glm::vec3(0.105f));
    state.tint = targetPromptTint(MovementPromptId::HandAsymmetry);
    return state;
}

// Turn an already-derived focus hint into one small solid beacon. The hint is
// analytics truth; this function deliberately adds no reach policy, target
// selection, collision, or recorder behavior. Its alignment colour/scale is a
// read-only spatial self-check for the tracked right hand, not a new metric.
// SpatialCoachingIntent owns attention arbitration; this helper only turns an
// already-admitted reach hint into stable world-space presentation geometry.
inline ReachFocusBeaconState reachFocusBeaconState(const ReachFocusHint& hint,
                                                    const TrackingFrame& tracking) {
    ReachFocusBeaconState state;
    constexpr float kMinVisibleConfidence = 0.25f;
    if (!hint.valid || !std::isfinite(hint.confidence) ||
        hint.confidence < kMinVisibleConfidence ||
        tracking.headsetTracked == 0 || tracking.rightControllerTracked == 0) {
        return state;
    }

    const auto finitePoint = [](const glm::vec3& point) noexcept {
        return std::isfinite(point.x) && std::isfinite(point.y) &&
               std::isfinite(point.z);
    };
    const float confidence = glm::clamp(hint.confidence, 0.0f, 1.0f);
    const glm::vec3 suggested = hint.direction;
    const float suggestedLength2 = glm::dot(suggested, suggested);
    const glm::vec3 head = posePosition(tracking.headsetPose);
    const glm::vec3 hand = posePosition(tracking.rightControllerPose);
    // Finite components alone do not guarantee a representable squared norm
    // or offset. Never publish a malformed world-space coaching transform.
    if (!finitePoint(suggested) || !finitePoint(hint.head) ||
        !finitePoint(head) || !finitePoint(hand) ||
        !std::isfinite(suggestedLength2) || suggestedLength2 <= 1.0e-6f)
        return state;
    const glm::vec3 handOffset = hand - head;
    const float handLength2 = glm::dot(handOffset, handOffset);
    if (!finitePoint(handOffset) || !std::isfinite(handLength2)) return state;
    // A controller at the head is an implausible but recoverable pose. Keep a
    // neutral cue instead of normalizing a near-zero vector.
    const float alignment = handLength2 > 1.0e-6f
        ? glm::clamp(0.5f + 0.5f * glm::dot(glm::normalize(handOffset),
                                             glm::normalize(suggested)),
                     0.0f, 1.0f)
        : 0.5f;
    const glm::vec3 position = hint.head + hint.direction * 0.72f;
    if (!finitePoint(position) || !std::isfinite(alignment)) return state;
    // Confidence makes the cue readable; alignment adds a small, calm
    // confirmation without becoming a reward signal or a distracting pulse.
    const float scale = 0.055f + confidence * 0.028f + alignment * 0.012f;
    state.visible = true;
    state.alignment01 = alignment;
    state.model = glm::translate(glm::mat4(1.0f), position);
    state.model = glm::scale(state.model, glm::vec3(scale));
    const glm::vec4 confidenceTint = glm::mix(glm::vec4(0.45f, 0.78f, 1.08f, 1.0f),
                                               glm::vec4(0.82f, 1.35f, 1.65f, 1.0f),
                                               confidence);
    state.tint = glm::mix(confidenceTint, glm::vec4(0.65f, 1.35f, 0.92f, 1.0f),
                           alignment * 0.35f);
    return state;
}

inline float targetPresentationUnitValue(float value) noexcept {
    return std::isfinite(value) ? glm::clamp(value, 0.0f, 1.0f) : 0.0f;
}

// Eased per-target arrival emphasis, never a gameplay activation gate. Hit
// flashes keep priority, and malformed presentation values are neutral.
inline float targetArrivalEmphasis(const Target& target, float hitFlash01) noexcept {
    if (!target.alive || targetPresentationUnitValue(hitFlash01) > 0.0f) return 0.0f;
    const float t = targetPresentationUnitValue(target.arrival01);
    return t * t * (3.0f - 2.0f * t);
}

inline TargetDrawState targetDrawState(const Target& target, float hitFlash01,
                                       float guidancePhase01 = 0.0f) {
    TargetDrawState state;
    if (!std::isfinite(target.radius) || target.radius <= 0.0f ||
        !std::isfinite(target.position.x) || !std::isfinite(target.position.y) ||
        !std::isfinite(target.position.z)) return state;
    // The opaque hit silhouette and its optional glow must interpret the
    // same normalized flash, even when an upstream presentation value is
    // finite but outside its expected range.
    hitFlash01 = targetPresentationUnitValue(hitFlash01);
    state.flash01 = hitFlash01;
    if (!std::isfinite(guidancePhase01)) guidancePhase01 = 0.0f;
    state.visible = target.alive || hitFlash01 > 0.0f;
    state.flashing = hitFlash01 > 0.0f;
    if (!state.visible) return state;
    // One admitted snapshot drives both target size and tint, so the two
    // presentation paths cannot diverge in their flash/arrival priority.
    state.arrivalEmphasis = targetArrivalEmphasis(target, hitFlash01);

    // Wellness supplies a normalized calm-breath phase; other modes retain
    // phase 0 and therefore the exact historical target scale. A flash owns
    // its existing expansion animation independently of the guidance pulse.
    float scale;
    if (target.alive) {
        // Basic supplies phase zero; negative phases also clamp to zero. Only
        // wellness's active positive phase needs the breathing cosine.
        const float breathPulse = guidancePhase01 > 0.0f
            ? 0.5f - 0.5f * std::cos(
                6.28318530718f * glm::clamp(guidancePhase01, 0.0f, 1.0f))
            : 0.0f;
        scale = target.radius * (1.0f + 0.10f * breathPulse +
                                 0.12f * state.arrivalEmphasis);
    } else {
        // A hit's scale is independent of the wellness guidance phase.
        scale = target.radius * (1.0f + 1.5f * (1.0f - hitFlash01));
    }
    if (!std::isfinite(scale) || scale <= 0.0f) {
        state.visible = false;
        return state;
    }
    state.radius = scale;
    state.model = glm::translate(glm::mat4(1.0f), target.position);
    state.model = glm::scale(state.model, glm::vec3(scale));
    return state;
}

// Read-only presentation cue: the halo becomes visible as a valid saber
// approaches an active practice target. It does not participate in hit tests
// or target selection, which remain gameplay-owned.
inline float targetSaberProximity01(const Target& target, const SaberSegment& saber,
                                    bool saberValid) {
    if (!target.alive || !saberValid || !std::isfinite(target.radius) || target.radius <= 0.0f ||
        !std::isfinite(target.position.x) || !std::isfinite(target.position.y) ||
        !std::isfinite(target.position.z) || !std::isfinite(saber.base.x) ||
        !std::isfinite(saber.base.y) || !std::isfinite(saber.base.z) ||
        !std::isfinite(saber.tip.x) || !std::isfinite(saber.tip.y) ||
        !std::isfinite(saber.tip.z)) return 0.0f;

    const float contactDistance = target.radius * 1.10f;
    const float cueDistance = std::max(target.radius * 3.0f, target.radius + 0.18f);
    if (!std::isfinite(contactDistance) || !std::isfinite(cueDistance)) return 0.0f;
    const float span = std::max(cueDistance - contactDistance, 1.0e-4f);
    const float distance = segmentPointDistance(saber, target.position);
    if (!std::isfinite(distance)) return 0.0f;
    return glm::clamp((cueDistance - distance) / span, 0.0f, 1.0f);
}

// Swing energy only modulates an already-visible proximity halo. It never
// creates a cue at range, so the target remains visually quiet until the saber
// is actually close enough for the existing spatial coaching signal.
inline glm::mat4 targetProximityHaloModel(const Target& target, float proximity01,
                                          float swingMotion01 = 0.0f) {
    const float proximity = targetPresentationUnitValue(proximity01);
    const float swingMotion = targetPresentationUnitValue(swingMotion01);
    const float scale = target.radius *
        (1.10f + 0.30f * proximity + 0.12f * proximity * swingMotion);
    glm::mat4 model = glm::translate(glm::mat4(1.0f), target.position);
    return glm::scale(model, glm::vec3(scale));
}

// A target is the spatial companion to the HUD's current movement cue. The
// colors are presentation vocabulary only: rules still receive the prompt ID
// exclusively from MovementCoverage.
inline glm::vec4 targetPromptTint(MovementPromptId prompt) {
    switch (prompt) {
        case MovementPromptId::ReachOverhead:  return {1.35f, 0.82f, 0.28f, 1.0f};
        case MovementPromptId::ReachLow:       return {0.28f, 0.88f, 1.28f, 1.0f};
        case MovementPromptId::ReachSideways:  return {0.78f, 0.42f, 1.30f, 1.0f};
        case MovementPromptId::ReachCrossBody: return {1.18f, 0.48f, 0.34f, 1.0f};
        case MovementPromptId::OffHandPassive: return {0.36f, 1.18f, 0.62f, 1.0f};
        case MovementPromptId::HandAsymmetry:  return {1.24f, 0.42f, 0.82f, 1.0f};
        case MovementPromptId::JerkyMotion:    return {0.40f, 0.66f, 1.24f, 1.0f};
        case MovementPromptId::None:           return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    return {1.0f, 1.0f, 1.0f, 1.0f};
}

}  // namespace mdojo
