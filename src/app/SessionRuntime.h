#pragma once

// SessionRuntime owns the domain half of one active run after a canonical
// TrackingFrame has been captured. The application layer retains source/
// recording, host input, presentation, and durable finalization; this class
// owns neither IO nor presentation resources. Keeping that split explicit lets
// a future headless host reuse the same ordered rules step without window concerns.

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "app/SimulationClock.h"
#include "gameplay/AchievementTracker.h"
#include "gameplay/GameSystem.h"
#include "session/SessionReadView.h"
#include "session/SessionSnapshot.h"

namespace mdojo {

// Output from exactly one completed domain step. `view` borrows mode-owned
// target/combat storage and expires before the next step; `snapshot` is value
// data and remains safe to retain. This distinction avoids copying the combat
// world just to present it while preserving a stable persistence/analytics read.
struct CompletedSessionStep {
    float rulesDeltaSeconds = 0.0f;
    float continuousSampleDeltaSeconds = 0.0f;
    bool kinematicContinuityBroken = false;
    double sourceElapsedSeconds = 0.0;
    SessionReadView view;
    SessionSnapshot snapshot;
};

class SessionRuntime {
public:
    explicit SessionRuntime(std::unique_ptr<GameSystem> game) : m_game(std::move(game)) {
        if (!m_game) throw std::invalid_argument("session requires a game system");
        // A zero-step run still has an owning, mode-correct finalization value.
        // Prepare it before execution so failure in the first update cannot
        // force finalization to query a partially mutated game.
        m_committedSnapshot = captureSessionSnapshot(*m_game, 0, 0.0);
        m_committedHud = m_game->hud();
    }

    // A failed domain attempt may have partially mutated GameSystem. It is
    // terminal, not a retryable presentation failure. SessionExecution checks
    // this before capture; direct callers cross the same guard in step().
    void requireActive() const {
        if (m_stepFailed)
            throw std::logic_error("session cannot advance after a failed domain step");
    }

    // Source selection remains app-owned. Once it has observed a source or
    // playback continuity boundary, this seam marks the *next accepted sample*
    // as the start of a fresh kinematic segment. Rules still advance on a bounded
    // clock, but no movement-observation time is attributed across the source
    // boundary and pose-delta consumers are re-anchored before they see it.
    // The canonical TrackingFrame itself is never edited.
    void breakKinematicContinuity(
        KinematicContinuityBreak reason = KinematicContinuityBreak::SourceSegment) {
        if (m_stepFailed) return;
        // Preserve the stronger source-origin boundary if several requests
        // arrive before a step; a replay/sample gap must not downgrade it.
        if (!m_pendingKinematicContinuityBreak || reason == KinematicContinuityBreak::SourceSegment) {
            m_pendingKinematicContinuityBreak = reason;
        }
    }
    // Queue only: the next safe Basic rules step commits. This leaves the
    // selected GameSystem, recorder, clock and completed snapshot untouched.
    [[nodiscard]] BasicTrainingRequest requestBasicTraining(const BasicTrainingPolicy& policy) {
        if (m_stepFailed) return BasicTrainingRequest::Unavailable;
        return m_game->requestBasicTraining(policy);
    }

    // Advance the fixed domain order once for an already-captured source sample:
    // candidate clock -> rules -> read view/snapshot -> candidate achievements
    // -> publish completed state. The input source, recorder and presentation
    // side effects remain outside this boundary.
    CompletedSessionStep step(double sourceTimeSeconds, const TrackingFrame& tracking) {
        requireActive();
        try {
            CompletedSessionStep step;
            SimulationClock candidateClock = m_clock;
            const SimulationClock::AdvanceResult timing = candidateClock.advance(sourceTimeSeconds);
            const std::optional<KinematicContinuityBreak> externalContinuityBreak =
                std::exchange(m_pendingKinematicContinuityBreak, std::nullopt);
            step.rulesDeltaSeconds = timing.rulesDeltaSeconds;
            step.kinematicContinuityBroken =
                timing.kinematicContinuityBroken || externalContinuityBreak.has_value();
            step.continuousSampleDeltaSeconds = step.kinematicContinuityBroken
                ? 0.0f
                : timing.continuousSampleDeltaSeconds;
            step.sourceElapsedSeconds = candidateClock.timeSeconds();
            if (step.kinematicContinuityBroken) {
                // Explicit source/acquisition causes win over clock gaps. Replay
                // wraps are missing pose continuity, not a new coordinate origin.
                m_game->breakKinematicContinuity(externalContinuityBreak.value_or(
                    KinematicContinuityBreak::SampleGap));
            }
            m_game->update(step.sourceElapsedSeconds, step.rulesDeltaSeconds,
                           step.continuousSampleDeltaSeconds, tracking);
            const std::uint32_t candidateCount = m_completedSteps ==
                std::numeric_limits<std::uint32_t>::max()
                ? m_completedSteps : m_completedSteps + 1;
            step.view = makeSessionReadView(*m_game);
            step.snapshot = captureSessionSnapshot(*m_game, candidateCount,
                                                    step.sourceElapsedSeconds);
            AchievementTracker candidateAchievements = m_achievements;
            candidateAchievements.update(step.snapshot.combat, step.snapshot.movement,
                                         step.rulesDeltaSeconds);

            // Publish only after every domain/read projection succeeded.
            // GameSystem itself is not rolled back on failure: the owning
            // snapshot protects evidence, and the terminal guard prevents reuse.
            m_committedSnapshot = step.snapshot;
            m_committedHud = step.view.hud;
            m_clock = candidateClock;
            m_achievements = candidateAchievements;
            m_completedSteps = candidateCount;
            return step;
        } catch (...) {
            m_stepFailed = true;
            throw; // Preserve the original failure for the host's first-cause receipt.
        }
    }

    // No finalizer calls back into GameSystem. A capture accepted before a
    // failed domain attempt can outnumber completed gameplay steps; its partial
    // rules/analytics mutations must never acquire completed-step provenance.
    [[nodiscard]] SessionSnapshot finalSnapshot() const noexcept {
        return m_committedSnapshot;
    }

    [[nodiscard]] const HudModel& finalHud() const noexcept { return m_committedHud; }
    const AchievementTracker& achievements() const { return m_achievements; }
    const SimulationClock::Snapshot& timing() const { return m_clock.snapshot(); }
    double sourceElapsedSeconds() const { return m_clock.timeSeconds(); }
    uint32_t completedSteps() const { return m_completedSteps; }

private:
    // A future owning/dynamic member must not silently make publication or the
    // return path throwable after part of the completed state was committed.
    static_assert(std::is_nothrow_copy_assignable_v<SessionSnapshot>);
    static_assert(std::is_nothrow_copy_assignable_v<HudModel>);
    static_assert(std::is_nothrow_copy_assignable_v<SimulationClock>);
    static_assert(std::is_nothrow_copy_assignable_v<AchievementTracker>);
    static_assert(std::is_nothrow_copy_constructible_v<SessionSnapshot>);
    static_assert(std::is_nothrow_move_constructible_v<CompletedSessionStep>);

    std::unique_ptr<GameSystem> m_game;
    SessionSnapshot m_committedSnapshot;
    HudModel m_committedHud;
    SimulationClock m_clock;
    AchievementTracker m_achievements;
    uint32_t m_completedSteps = 0;
    std::optional<KinematicContinuityBreak> m_pendingKinematicContinuityBreak;
    bool m_stepFailed = false;
};

}  // namespace mdojo
