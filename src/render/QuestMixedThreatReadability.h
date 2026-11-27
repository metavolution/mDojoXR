#pragma once

// Quest-only, presentation-facing near-term threat PRIORITY, never collision
// prediction or an attack outcome. The active roster/bolt state comes from
// the one completed CombatArena step and the head from its canonical TrackingFrame.
// A stationary-head/constant-velocity projection is used only to choose which
// of two ALREADY ACTIVE threats gets the third HUD line's emphasis. If it cannot
// be evaluated, the broad existing threat warnings remain authoritative.
// No per-frame allocation, history, ray-cast or gameplay state mutation.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include <glm/glm.hpp>

#include "gameplay/combat/MeleeSolidGeometry.h"
#include "gameplay/combat/MeleeSolidObservation.h"
#include "gameplay/combat/ProjectileTravel.h"
#include "session/SessionReadView.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct QuestMixedThreatReadability {
    bool projectionAvailable = false;
    bool boltNear = false;
    bool dashNear = false;
    float firstBoltSeconds = std::numeric_limits<float>::infinity();
    float firstDashSeconds = std::numeric_limits<float>::infinity();
};

struct QuestMixedThreatPolicy {
    // HUD attention horizon, not a weapon range, player reaction-time
    // guarantee, collision tolerance or new combat pacing policy.
    static constexpr float kNearSeconds = 0.60f;
    // Comparable projections within this tolerance share urgency rather
    // than flickering the HUD priority on tiny timing differences.
    static constexpr float kEqualPrioritySeconds = 0.12f;
};

[[nodiscard]] inline QuestMixedThreatReadability assessQuestMixedThreats(
    const CombatReadView& combat, const TrackingFrame& tracking) noexcept {
    QuestMixedThreatReadability out;
    if (!combat.available || tracking.headsetTracked == 0) return out;
    const glm::vec3 head(tracking.headsetPose.position[0],
                         tracking.headsetPose.position[1],
                         tracking.headsetPose.position[2]);
    if (!finiteSaberVector(head)) return out;
    out.projectionAvailable = true;

    const SaberSegment playerHull{head, head + glm::vec3(0.0f, -CombatArena::kPlayerCapsuleDrop, 0.0f)};
    for (const Bolt& bolt : combat.bolts) {
        if (!bolt.active || bolt.deflected || bolt.spawnPending ||
            !finiteSaberVector(bolt.position) || !finiteSaberVector(bolt.velocity) ||
            !std::isfinite(bolt.life) || bolt.life <= 0.0f) continue;
        const float remaining = std::min(QuestMixedThreatPolicy::kNearSeconds, bolt.life);
        // Query the existing static player capsule geometry as a *display*
        // heuristic. Actual gameplay considers moving head/guard/saber, contact
        // chronology and authoritative projectile life in CombatArena.
        const auto approach = queryProjectileCapsuleTravel(
            bolt.position,
            bolt.position + bolt.velocity * remaining,
            playerHull, CombatArena::kPlayerHitRadius);
        if (!approach.valid || !approach.hit) continue;
        out.boltNear = true;
        out.firstBoltSeconds = std::min(out.firstBoltSeconds,
            approach.fraction * remaining);
    }
    for (const Drone& drone : combat.drones) {
        if (!drone.alive || drone.variant != DroneVariant::Buzzsaw ||
            drone.state != DroneState::Lunging ||
            !finiteSaberVector(drone.position) || !finiteSaberVector(drone.lungeVel) ||
            !std::isfinite(drone.stateTimer)) continue;
        const float remaining = std::clamp(CombatArena::kLungeTimeout - drone.stateTimer,
            0.0f, QuestMixedThreatPolicy::kNearSeconds);
        if (remaining <= 0.0f) continue;
        // The physical knife solids are simulation-only, not a sphere gameplay
        // collision model. Their enclosing radius + head probe margin is used
        // solely for a conservative near-head UI approach estimate.
        const auto approach = queryProjectileSphereTravel(
            drone.position, drone.position + drone.lungeVel * remaining,
            head, head,
            static_cast<float>(MeleeSolidGeometry::kBoundingRadiusM +
                               MeleeRotorPolicy::kHeadProbeRadiusM));
        if (!approach.valid || !approach.hit) continue;
        out.dashNear = true;
        out.firstDashSeconds = std::min(out.firstDashSeconds,
            approach.fraction * remaining);
    }
    return out;
}

enum class QuestMixedThreatPriority : std::uint8_t {
    BroadWarning,
    BoltFirst,
    DashFirst,
    BothNear,
};

[[nodiscard]] inline QuestMixedThreatPriority chooseQuestMixedThreatPriority(
    const QuestMixedThreatReadability& threat) noexcept {
    if (!threat.projectionAvailable || (!threat.boltNear && !threat.dashNear))
        return QuestMixedThreatPriority::BroadWarning;
    if (threat.boltNear && !threat.dashNear) return QuestMixedThreatPriority::BoltFirst;
    if (threat.dashNear && !threat.boltNear) return QuestMixedThreatPriority::DashFirst;
    if (threat.firstBoltSeconds + QuestMixedThreatPolicy::kEqualPrioritySeconds <
        threat.firstDashSeconds) return QuestMixedThreatPriority::BoltFirst;
    if (threat.firstDashSeconds + QuestMixedThreatPolicy::kEqualPrioritySeconds <
        threat.firstBoltSeconds) return QuestMixedThreatPriority::DashFirst;
    return QuestMixedThreatPriority::BothNear;
}

} // namespace mdojo
