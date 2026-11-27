#pragma once

// Host-neutral end-of-run policy for one already-completed authoritative step.
//
// Keep operator policy separate from observed run facts. Desktop and Quest may
// have very different native lifecycle/recovery mechanics, but once
// SessionExecution has completed a step they must answer the same question:
// "did durable session policy already finish this run?" Presentation recovery
// is considered only after this resolver says the run should continue.

#include <cmath>
#include <cstdint>
#include <optional>

#include "session/SessionTermination.h"

namespace mdojo {

struct RunTerminationPolicy {
    int maxFrames = 0;       // <= 0 means unbounded
    int sessionSeconds = 0;  // <= 0 means unbounded
    bool recordingRequired = false;
};

// Frozen observations from one completed SessionExecution transaction. These
// are facts, not controls: a host should construct them from the completed-step
// receipt rather than re-reading mutable gameplay state through another path.
struct RunTerminationFacts {
    std::uint32_t completedFrames = 0;  // authoritative SessionRuntime step count
    double simulationTimeSeconds = 0.0;
    bool recordingFailed = false;
    // A finite replay may mark its last real sample as terminal. It must be
    // resolved after that sample's rules step, but before a simultaneous mode
    // completion so review provenance remains replay-complete.
    bool replayCompleteAfterSample = false;
    bool gameplayComplete = false;
};

// A failed required recording wins: continuing would produce a session that
// contradicts operator policy. The ordering below is the complete policy for
// a frame that did finish a domain step: explicit operator limits win, then a
// finite replay's terminal sample, then mode completion. Replay EOF without a
// sample remains a capture-boundary exit and never reaches this resolver.
inline std::optional<SessionTerminationReason> resolveRunTermination(
    const RunTerminationPolicy& policy,
    const RunTerminationFacts& facts) {
    if (policy.recordingRequired && facts.recordingFailed) {
        return SessionTerminationReason::RecordingFailed;
    }
    if (policy.maxFrames > 0 &&
        facts.completedFrames >= static_cast<std::uint32_t>(policy.maxFrames)) {
        return SessionTerminationReason::FrameLimit;
    }
    if (policy.sessionSeconds > 0 && std::isfinite(facts.simulationTimeSeconds) &&
        facts.simulationTimeSeconds >= static_cast<double>(policy.sessionSeconds)) {
        return SessionTerminationReason::SourceTimeLimit;
    }
    if (facts.replayCompleteAfterSample) return SessionTerminationReason::ReplayComplete;
    if (facts.gameplayComplete) return SessionTerminationReason::GameplayComplete;
    return std::nullopt;
}

// The frame loop can only observe an in-progress recorder. `shutdown()` may
// still fail while flushing its final chunk, so reconcile that final durable
// fact in one pure place before context/persistence consume the reason.
// A host exception remains the primary terminal cause: recording state carries
// the concurrent finalization failure without hiding the exception boundary.
inline SessionTerminationReason finalizeRunTermination(
    SessionTerminationReason provisional, bool requiredRecordingFailure) {
    if (provisional == SessionTerminationReason::HostFailure) return provisional;
    return requiredRecordingFailure ? SessionTerminationReason::RecordingFailed : provisional;
}

// One value carries the complete post-loop policy. The app deliberately keeps
// this separate from gameplay and recorder internals: it translates their
// finished facts into process, persistence, and progression decisions only.
struct RunFinalization {
    SessionTerminationReason terminationReason = SessionTerminationReason::WindowClosed;
    bool hostFailure = false;
    bool recorderFailure = false;
    bool requiredRecordingFailure = false;
    bool presentationRetirementFailure = false;

    // An optional/best-effort recorder failure and a post-run presentation
    // retirement failure are surfaced through process status. Only failures
    // that invalidate the durable run itself block rolling progression.
    bool incompleteRun() const { return hostFailure || requiredRecordingFailure; }
    bool shouldExitFailure() const {
        return hostFailure || recorderFailure || presentationRetirementFailure;
    }
};

inline RunFinalization finalizeRun(SessionTerminationReason provisional,
                                   bool hostFailure, bool recorderFailure,
                                   bool recordingWasRequired,
                                   bool presentationRetirementFailure = false) {
    const bool requiredRecordingFailure = recordingWasRequired && recorderFailure;
    if (hostFailure) provisional = SessionTerminationReason::HostFailure;
    return RunFinalization{
        .terminationReason = finalizeRunTermination(provisional, requiredRecordingFailure),
        .hostFailure = hostFailure,
        .recorderFailure = recorderFailure,
        .requiredRecordingFailure = requiredRecordingFailure,
        .presentationRetirementFailure = presentationRetirementFailure,
    };
}

}  // namespace mdojo
