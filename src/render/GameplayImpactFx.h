#pragma once

// Bounded presentation-only impact history.
//
// Gameplay already emits frame-scoped PresentationCue facts after an
// authoritative session step. This tiny value object gives selected contact
// cues a short visual lifetime without introducing a particle engine, GPU
// simulation, or another event bus. It owns no gameplay state and may be reset
// at any presentation-history boundary without changing session truth.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

#include <glm/glm.hpp>

#include "gameplay/PresentationCue.h"
#include "gameplay/Target.h"
#include "session/SessionReadView.h"

namespace mdojo {

enum class GameplayImpactFxKind {
    PracticeCut,
    BoltDeflect,
    AssistedBoltDeflect,
    DroneDestroyed,
    ModeledArcadeCut,
    OffHandBlock,
    MeleeStop,
    PracticeRoundComplete,
    BasicDrillComplete,
};

struct GameplayImpactFxSample {
    GameplayImpactFxKind kind = GameplayImpactFxKind::PracticeCut;
    glm::vec3 position{0.0f};
    float ageSeconds = 0.0f;
    float lifetimeSeconds = 0.18f;
    // Presentation scale derived from the simulated bolt impulse, not a
    // measurement of the player's force. One preserves the original burst.
    float visualScale = 1.0f;
    // Age remains cue-relative. Eviction prefers visible samples, then chooses
    // the oldest event within that visibility group.
    float delaySeconds = 0.0f;
};

// CPU-side presentation parameters for the existing unit-sphere burst. The
// radius encloses every scaled axis and is used for conservative culling.
struct GameplayImpactVisual {
    float radius = 0.0f;
    glm::vec4 tint{0.0f};
    glm::vec3 axisScale{1.0f};
};

[[nodiscard]] inline bool resolveGameplayImpactVisual(
    const GameplayImpactFxSample& fx, GameplayImpactVisual& out) noexcept {
    if (!std::isfinite(fx.ageSeconds) || !std::isfinite(fx.lifetimeSeconds) ||
        !std::isfinite(fx.delaySeconds) || fx.delaySeconds < 0.0f ||
        !std::isfinite(fx.visualScale) || fx.ageSeconds < 0.0f ||
        fx.lifetimeSeconds <= 0.0f || fx.ageSeconds < fx.delaySeconds ||
        fx.ageSeconds - fx.delaySeconds >= fx.lifetimeSeconds ||
        fx.visualScale <= 0.0f || !std::isfinite(fx.position.x) ||
        !std::isfinite(fx.position.y) || !std::isfinite(fx.position.z)) return false;

    const float life = (fx.ageSeconds - fx.delaySeconds) / fx.lifetimeSeconds;
    const float expand = std::sqrt(life);
    float start = 0.0f, end = 0.0f;
    glm::vec4 tint(0.0f);
    switch (fx.kind) {
        case GameplayImpactFxKind::PracticeCut:
            start = 0.055f; end = 0.16f; tint = {0.62f, 1.45f, 1.10f, 1.0f}; break;
        case GameplayImpactFxKind::BoltDeflect:
            start = 0.040f; end = 0.13f; tint = {0.72f, 1.25f, 1.75f, 1.0f}; break;
        case GameplayImpactFxKind::AssistedBoltDeflect:
            // Warm light distinguishes assisted returns from the cyan core
            // contact cue without implying measured physical blade contact.
            start = 0.040f; end = 0.13f; tint = {1.30f, 1.05f, 0.38f, 1.0f}; break;
        case GameplayImpactFxKind::DroneDestroyed:
            start = 0.070f; end = 0.24f; tint = {1.65f, 1.02f, 0.58f, 1.0f}; break;
        case GameplayImpactFxKind::ModeledArcadeCut:
            // The arcade-modeled cut is an explicit game outcome, so use a
            // cool, flattened flash distinct from ordinary destruction.
            start = 0.070f; end = 0.24f; tint = {0.38f, 1.45f, 1.20f, 1.0f}; break;
        case GameplayImpactFxKind::OffHandBlock:
            start = 0.045f; end = 0.14f; tint = {0.58f, 1.25f, 1.35f, 1.0f}; break;
        case GameplayImpactFxKind::MeleeStop:
            // A restrained amber pulse marks a stop, not a severed drone.
            start = 0.035f; end = 0.11f; tint = {1.35f, 0.90f, 0.32f, 1.0f}; break;
        case GameplayImpactFxKind::PracticeRoundComplete:
            // A brief gold pulse distinguishes a five-hit milestone from an
            // ordinary cut without adding a new mesh, pass, or rule state.
            start = 0.075f; end = 0.20f; tint = {1.55f, 1.20f, 0.36f, 1.0f}; break;
        case GameplayImpactFxKind::BasicDrillComplete:
            // A cool violet pulse marks the longer Reach/Defense/Mixed cycle.
            // Its position comes from the completed target or defense cue.
            start = 0.065f; end = 0.18f; tint = {1.10f, 0.65f, 1.55f, 1.0f}; break;
        default: return false;
    }
    // Keep the projected radius finite even for a malformed public sample.
    const float scale = std::clamp(fx.visualScale, 0.85f, 1.15f);
    if (fx.kind == GameplayImpactFxKind::BoltDeflect) {
        // The already-admitted simulated impulse controls a subtle brightness
        // and white-hot core cue as well as size. Neutral/missing evidence has
        // scale 1, so it retains the original color. This is not measured force.
        const float gain = 1.0f + 0.8f * (scale - 1.0f);
        const float whiten = std::max(0.0f, scale - 1.0f) * 0.8f;
        tint.x = (tint.x + (tint.z - tint.x) * whiten) * gain;
        tint.y = (tint.y + (tint.z - tint.y) * whiten) * gain;
        tint.z *= gain;
    }
    const float brightness = 1.0f + (0.18f - 1.0f) * life;
    tint.x *= brightness; tint.y *= brightness; tint.z *= brightness;
    // Shape provides a second cue alongside color: assisted returns are flat,
    // while successful off-hand blocks make a narrow upright guard pulse.
    // All axes remain <= 1, so radius still encloses the complete effect.
    glm::vec3 axes(1.0f);
    if (fx.kind == GameplayImpactFxKind::AssistedBoltDeflect)
        axes = {1.0f, 0.45f, 1.0f};
    else if (fx.kind == GameplayImpactFxKind::ModeledArcadeCut)
        axes = {1.0f, 0.60f, 1.0f};
    else if (fx.kind == GameplayImpactFxKind::OffHandBlock)
        axes = {0.60f, 1.0f, 0.60f};
    out = {(start + (end - start) * expand) * scale, tint, axes};
    return true;
}

class GameplayImpactFx {
public:
    static constexpr std::size_t kMaxSamples = 12;

    void reset() noexcept { m_count = 0; }

    void advance(float dt) noexcept {
        // A missing or invalid elapsed time must not poison effect ages or
        // invent elapsed simulation time in this presentation-only history.
        if (!std::isfinite(dt)) return;
        const float step = std::max(0.0f, dt);
        if (step == 0.0f || m_count == 0) return;
        std::size_t write = 0;
        for (std::size_t i = 0; i < m_count; ++i) {
            GameplayImpactFxSample sample = m_samples[i];
            sample.ageSeconds += step;
            if (sample.ageSeconds - sample.delaySeconds >= sample.lifetimeSeconds) continue;
            m_samples[write++] = sample;
        }
        m_count = write;
    }

    void observe(const SessionReadView& session) noexcept {
        session.forEachPresentationCue([&](const PresentationCue& cue) {
            GameplayImpactFxSample sample;
            if (!sampleForCue(cue, sample)) return;
            if (cue.id == CueId::BasicDrillComplete || cue.id == CueId::PracticeRoundComplete) {
                const auto timing = milestoneTiming(session, cue.position);
                sample.delaySeconds = cue.id == CueId::BasicDrillComplete
                    ? timing.drillDelay : timing.roundDelay;
            }
            push(sample);
        });
    }

    [[nodiscard]] std::span<const GameplayImpactFxSample> samples() const noexcept {
        return std::span<const GameplayImpactFxSample>(m_samples).first(m_count);
    }

private:
    static constexpr float kDeflectionSeconds = 0.16f;
    static constexpr float kOffHandBlockSeconds = 0.18f;
    static constexpr float kRoundPulseSeconds = 0.30f;

    struct MilestoneTiming {
        float roundDelay = 0.0f;
        float drillDelay = kRoundPulseSeconds; // Missing paired evidence fallback.
    };

    // Resolve both stages from the same co-located cue facts. The drill waits
    // for the actual scheduled end of the round, rather than maintaining a
    // second independent expression for the round's starting time.
    // The two borrowed cue streams remain ordered and are never merged.
    [[nodiscard]] static MilestoneTiming milestoneTiming(
        const SessionReadView& session, const glm::vec3& position) noexcept {
        float priorEnd = 0.0f;
        bool found = false;
        bool targetHit = false;
        bool roundComplete = false;
        session.forEachPresentationCue([&](const PresentationCue& cue) {
            if (cue.position != position) return;
            float overlap = 0.0f;
            switch (cue.id) {
                case CueId::PracticeTargetHit:
                    targetHit = true; overlap = kPracticeTargetHitFlashSeconds; break;
                case CueId::PracticeRoundComplete:
                    roundComplete = true; break;
                case CueId::OffHandBlock: overlap = kOffHandBlockSeconds; break;
                case CueId::BoltDeflect: overlap = kDeflectionSeconds; break;
                default: return;
            }
            found = true;
            priorEnd = std::max(priorEnd, overlap);
        });
        MilestoneTiming timing;
        timing.roundDelay = targetHit ? kPracticeTargetHitFlashSeconds : 0.0f;
        if (roundComplete)
            priorEnd = std::max(priorEnd, timing.roundDelay + kRoundPulseSeconds);
        timing.drillDelay = found ? priorEnd : kRoundPulseSeconds;
        return timing;
    }

    static bool sampleForCue(const PresentationCue& cue,
                             GameplayImpactFxSample& out) noexcept {
        bool impactCue = false;
        switch (cue.id) {
            case CueId::PracticeTargetHit:
                out.kind = GameplayImpactFxKind::PracticeCut;
                out.lifetimeSeconds = 0.20f;
                impactCue = true;
                break;
            case CueId::BoltDeflect:
                out.kind = cue.assistedContact ? GameplayImpactFxKind::AssistedBoltDeflect
                                              : GameplayImpactFxKind::BoltDeflect;
                out.lifetimeSeconds = kDeflectionSeconds;
                // Only an unassisted response with a valid moving-saber input
                // can drive this optional variation. Missing/invalid evidence
                // and arcade assistance keep the familiar neutral burst.
                if (cue.impactMotionAvailable && cue.impactEnergyValid &&
                    !cue.assistedContact && std::isfinite(cue.impactImpulseNs) &&
                    cue.impactImpulseNs >= 0.0f) {
                    constexpr float kFullVisualImpulseNs = 0.20f;
                    const float strength = std::clamp(cue.impactImpulseNs /
                        kFullVisualImpulseNs, 0.0f, 1.0f);
                    out.visualScale = 0.85f + 0.30f * strength;
                }
                impactCue = true;
                break;
            case CueId::DroneDestroyed:
                out.kind = GameplayImpactFxKind::DroneDestroyed;
                out.lifetimeSeconds = 0.28f;
                impactCue = true;
                break;
            case CueId::ModeledArcadeCut:
                // Same bounded burst machinery, with its own visual identity.
                out.kind = GameplayImpactFxKind::ModeledArcadeCut;
                out.lifetimeSeconds = 0.28f;
                impactCue = true;
                break;
            case CueId::OffHandBlock:
                out.kind = GameplayImpactFxKind::OffHandBlock;
                out.lifetimeSeconds = kOffHandBlockSeconds;
                impactCue = true;
                break;
            case CueId::MeleeStopUngraded:
                // The cue supplies the drone position, not a precise blade
                // contact point. Keep this presentation-only and ungraded.
                out.kind = GameplayImpactFxKind::MeleeStop;
                out.lifetimeSeconds = 0.14f;
                impactCue = true;
                break;
            case CueId::PracticeRoundComplete:
                out.kind = GameplayImpactFxKind::PracticeRoundComplete;
                out.lifetimeSeconds = kRoundPulseSeconds;
                impactCue = true;
                break;
            case CueId::BasicDrillComplete:
                out.kind = GameplayImpactFxKind::BasicDrillComplete;
                out.lifetimeSeconds = 0.24f;
                // The cue stream may override this conservative fallback
                // after the co-located target or defense cues are inspected.
                out.delaySeconds = kRoundPulseSeconds;
                impactCue = true;
                break;
            case CueId::BasicPlayerDefeated:
            case CueId::BasicPlayerRecovered:
            case CueId::MarksmanCharge:
            case CueId::BuzzsawRev:
            case CueId::BuzzsawLunge:
            case CueId::BoltFire:
            case CueId::PlayerHit:
            case CueId::WellnessStationReached:
            case CueId::WellnessBreathInhale:
            case CueId::WellnessBreathExhale:
            case CueId::WellnessHoldComplete:
            case CueId::MovementPrompt:
            case CueId::ReachFocus:
            case CueId::ReachCalibrationSampling:
            case CueId::ReachCalibrationCommitted:
            case CueId::ReachCalibrationRejected:
            case CueId::TrackingResumed:
                return false;
        }
        if (!impactCue) return false;
        // Only visual-impact cues need a position check: other cues never
        // become effect instances. The authoritative cue remains untouched.
        if (!std::isfinite(cue.position.x) || !std::isfinite(cue.position.y) ||
            !std::isfinite(cue.position.z)) return false;
        out.position = cue.position;
        out.ageSeconds = 0.0f;
        return true;
    }

    void push(const GameplayImpactFxSample& sample) noexcept {
        if (m_count < kMaxSamples) {
            m_samples[m_count++] = sample;
            return;
        }
        // Prefer an already-visible burst over one whose delayed presentation
        // has not started. Otherwise a dense run of contacts can evict a drill
        // milestone before it has had any opportunity to appear. If every slot
        // is pending, the fixed budget still evicts the oldest pending cue.
        std::size_t oldest = 0;
        bool oldestPending = m_samples[oldest].ageSeconds < m_samples[oldest].delaySeconds;
        for (std::size_t i = 1; i < m_count; ++i) {
            const bool pending = m_samples[i].ageSeconds < m_samples[i].delaySeconds;
            if ((oldestPending && !pending) ||
                (pending == oldestPending &&
                 m_samples[i].ageSeconds > m_samples[oldest].ageSeconds)) {
                oldest = i;
                oldestPending = pending;
            }
        }
        // Preserve insertion order when ages tie: cues emitted in the same
        // frame have identical ages, but the earliest cue is still oldest.
        // The pool is fixed and tiny, so bounded compaction only occurs when
        // full and avoids allocating a separate sequence number or queue.
        for (std::size_t i = oldest + 1; i < m_count; ++i) {
            m_samples[i - 1] = m_samples[i];
        }
        m_samples[m_count - 1] = sample;
    }

    std::array<GameplayImpactFxSample, kMaxSamples> m_samples{};
    std::size_t m_count = 0;
};

}  // namespace mdojo
