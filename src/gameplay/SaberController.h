#pragma once

// First-person saber controller — a universal gameplay component.
//
// Derives the blade segment from the right-controller grip pose, tracks the
// guard stance and saber energy ("mana"), and exposes the deflect envelope
// used by combat collision. Both BasicGameSystem (SimpleDojoMode) and
// MeTaImmOrTaLSystem drive one of these, so the saber feel (blade length,
// energy drain/regen, guard bonus) lives in exactly one place.
//
// gameplay-layer only: glm + the shared Saber geometry + recorder truth
// (TrackingFrame). No renderer, no persistence. Deterministic: given the same
// tracking, the same energy/guard state reproduces.

#include <glm/glm.hpp>

#include <limits>

#include "gameplay/Saber.h"
#include "gameplay/SaberImpactMotion.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class SaberController {
public:
    static constexpr float kBladeRadius = 0.03f; // Existing practice-cut envelope; bolt core is 12 mm.
    // Physical/visual geometry contract. The controller grip anchors the
    // handle; the damaging blade begins only at the emitter. Tip reach stays
    // at the established 1.08 m from the grip, but the first 0.28 m is now
    // correctly non-damaging handle space instead of an invisible blade.
    static constexpr float kEmitterOffsetFromGrip = SaberGeometry::kEmitterOffsetFromGrip;
    static constexpr float kBladeLength = SaberGeometry::kBladeLength;
    static constexpr float kTipReachFromGrip =
        kEmitterOffsetFromGrip + kBladeLength;

    // Minimal default shell includes the glow plus only 2 mm. Strict mode
    // admits just the core. Neither grip/guard nor energy widens contact.
    static constexpr float kBoltRadius    = 0.03f;

    // Hull energy model. Holding guard (grip) or exerting (trigger:
    // thrust/swing) drains energy; rest regenerates it. An empty cell loses the
    // guard stance.
    static constexpr float kMaxEnergy         = 100.0f;
    static constexpr float kGuardDrainPerSec  = 8.0f;
    static constexpr float kExertDrainPerSec  = 25.0f;
    static constexpr float kEnergyRegenPerSec = 20.0f;

    void update(float dt, const TrackingFrame& tracking) {
        // Pose/energy-only callers have supplied no admitted observation time.
        // Do not invent a physical velocity from their rules step.
        update(dt, 0.0f, tracking);
    }

    void update(float dt, float observationDt, const TrackingFrame& tracking) {
        m_impactMotion.observe(observationDt, tracking);
        const SaberSegment prior = m_saber;
        const bool priorValid = m_valid && m_historyContinuous;

        m_saber = saberBladeFromGripPose(
            tracking.rightControllerPose, kEmitterOffsetFromGrip, kBladeLength);
        m_valid = tracking.rightControllerTracked != 0;
        m_previousSaber = prior;
        m_sweepValid = priorValid && m_valid;
        m_historyContinuous = m_valid;

        // Controller analog/button fields are meaningful only while the canonical
        // right-hand channel is tracked. Freeze the local energy resource across a
        // dropout instead of consuming stale grip/trigger values or granting free
        // recharge during the Basic safety pause. The next tracked sample resumes
        // the ordinary deterministic drain/regen model from the same energy value.
        if (!m_valid) {
            m_guarding = false;
            return;
        }

        const float drain =
            (tracking.rightController.grip > 0.5f ? kGuardDrainPerSec : 0.0f) +
            (tracking.rightController.trigger > 0.5f ? kExertDrainPerSec : 0.0f);
        if (drain > 0.0f) {
            m_energy = glm::max(0.0f, m_energy - drain * dt);
        } else {
            m_energy = glm::min(kMaxEnergy, m_energy + kEnergyRegenPerSec * dt);
        }

        // Guard needs a live grip and at least a sliver of energy.
        m_guarding = tracking.rightController.grip > 0.5f && m_energy > 1.0f;
    }

    const SaberSegment& segment() const { return m_saber; }
    const SaberSegment& previousSegment() const { return m_previousSaber; }
    bool  valid() const { return m_valid; }
    bool  sweepValid() const { return m_sweepValid; }
    float energy() const { return m_energy; }
    bool  guarding() const { return m_guarding; }
    const SaberImpactMotion& impactMotion() const noexcept { return m_impactMotion.motion(); }
    SaberContactMode contactMode() const noexcept { return m_contactMode; }
    void setContactMode(SaberContactMode mode) noexcept { m_contactMode = mode; }

    // A mode-level recovery may deliberately restore the reusable local resource
    // without reconstructing the controller or rewriting tracking history. Basic
    // uses this when a defeated player returns to play; normal frames still own
    // energy evolution exclusively through update().
    void refillEnergy() noexcept {
        m_energy = kMaxEnergy;
        m_guarding = false;
    }

    // Re-anchor inter-frame blade history without resetting energy, guard, or
    // any gameplay/session counters. SessionRuntime invokes this on source/
    // timing discontinuities before the next accepted tracking sample.
    void breakKinematicContinuity() noexcept {
        m_historyContinuous = false;
        m_sweepValid = false;
        m_impactMotion.reset();
    }

    float sweptPointDistance(const glm::vec3& point) const {
        if (!m_valid) return std::numeric_limits<float>::infinity();
        return m_sweepValid
            ? sweptSegmentPointDistance(m_previousSaber, m_saber, point)
            : segmentPointDistance(m_saber, point);
    }

    // Radius within which a bolt sphere counts as deflected by the blade.
    float deflectRadius() const {
        return saberContactRadius(m_contactMode) + kBoltRadius;
    }

private:
    SaberImpactMotionTracker m_impactMotion;
    SaberContactMode m_contactMode = SaberContactMode::MinimalForgiveness;
    SaberSegment m_saber;
    SaberSegment m_previousSaber;
    bool  m_valid    = false;
    bool  m_historyContinuous = false;
    bool  m_sweepValid = false;
    float m_energy   = kMaxEnergy;
    bool  m_guarding = false;
};

}  // namespace mdojo
