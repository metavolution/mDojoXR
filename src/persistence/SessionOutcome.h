#pragma once

// End-of-run persistence: turn one finished session into its five JSON
// sidecars plus an optional per-recording commit manifest. This is the vision's "session report ... and progression
// persistence" step, extracted from DojoApp so the app loop ends with a
// single, named call instead of sixty lines of path/stamp/write plumbing.
//
// The five sidecars, and why each exists:
//   combat_last.json       raw combat truth   (SessionSummary, per-run)
//   movement_last.json     raw movement truth (MovementSummary, per-run)
//   achievements_last.json derived analytics  (AchievementSet, per-run)
//   context_last.json      operator policy    (SessionRunContext, per-run)
//   career.json            rolling aggregate  (CareerProfile, cross-run)
//
// EDUCATIONAL NOTE — three persistence shapes live here, deliberately kept
// distinct rather than forced through one generic writer:
//   1. *Raw* summaries are stamped (frames/duration) then written: only the
//      app loop knows wall-clock and frame count, so stamping happens at
//      this boundary, never inside the gameplay system that produced the
//      struct (one-way data flow: gameplay truth never learns about time
//      bookkeeping).
//   2. The *derived* achievement set is written as-is: it was accumulated
//      live during the run (see gameplay/AchievementTracker.h for why
//      exit-time re-evaluation would drop non-monotonic achievements).
//   3. The *career* profile is the one sidecar that is READ before it is
//      written — load prior, merge this session in, write back. It is
//      keyed to the session directory (not the recording), so progression
//      persists even for hardware-less desktop-preview runs.
//
// Header-only and Vulkan-free, like the writers it composes, so the whole
// outcome path is testable headless (tests/session_outcome_contract.cpp).

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "gameplay/GameSystem.h"
#include "movement/MovementCoverage.h"
#include "persistence/AchievementsWriter.h"
#include "persistence/CareerProfile.h"
#include "persistence/CareerProfileWriter.h"
#include "persistence/CombatSummaryWriter.h"
#include "persistence/MovementSummaryWriter.h"
#include "persistence/PresentationEvidenceWriter.h"
#include "persistence/SessionAchievements.h"
#include "persistence/SessionOutcomeManifestWriter.h"
#include "persistence/SessionRunContextWriter.h"

namespace mdojo {

// Where a session-outcome sidecar lands: beside the recording when one
// exists (`<recording>.<suffix>`), or a rolling `<sessionDir>/<lastName>`
// otherwise — the one place that owns this convention, so the runtime side
// (here) and the read side (tools/report_session.py's *_sidecar_path) can
// never drift apart silently.
inline std::string sessionSidecarPath(const std::string& recordingPath,
                                      const std::string& sessionDir,
                                      const char* lastName, const char* suffix) {
    return recordingPath.empty() ? (sessionDir + "/" + lastName) : (recordingPath + suffix);
}

// Write one sidecar at a prepared path: create its parent directory, run the JSON
// encoder, and report success/failure the same way for all of them. Directory
// errors and exceptions inside this attempt become a failed write receipt;
// the caller can then continue the independent sidecar fan-out. Run-wide
// admission remains outside this helper.
template <typename WriteFn>
[[nodiscard]] bool writeSessionSidecar(const std::string& path, const char* kind,
                                     WriteFn&& write) noexcept {
    const char* phase = "directory preparation";
    try {
        const std::filesystem::path parent = std::filesystem::path(path).parent_path();
        // A bare filename uses the current directory; an empty parent is not
        // a directory-creation request.
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                std::fprintf(stderr,
                             "[mdojoxr] %s summary directory preparation failed: %s (%s:%d)\n",
                             kind, path.c_str(), ec.category().name(), ec.value());
                return false;
            }
        }

        phase = "encoding/publication";
        if (write(path)) {
            std::printf("[mdojoxr] %s summary -> %s\n", kind, path.c_str());
            return true;
        }
        std::fprintf(stderr, "[mdojoxr] %s summary write failed: %s\n", kind, path.c_str());
    } catch (const std::exception& error) {
        // Encoding and filesystem wrappers may allocate/throw even though the
        // final atomic file writer returns bool. Contain the failed attempt,
        // without retrying it or allowing a partial core set to be committed.
        std::fprintf(stderr, "[mdojoxr] %s summary %s threw: %s (%s)\n",
                     kind, phase, path.c_str(), error.what());
    } catch (...) {
        std::fprintf(stderr, "[mdojoxr] %s summary %s threw: %s (unknown exception)\n",
                     kind, phase, path.c_str());
    }
    return false;
}

// Path construction can allocate before the prepared-path overload is entered.
// Contain it here so one destination failure cannot abort independent sidecars.
// Pass naming inputs by reference; do not allocate a path at the call site.
template <typename WriteFn>
[[nodiscard]] bool writeSessionSidecar(const std::string& recordingPath,
                                     const std::string& sessionDir,
                                     const char* lastName, const char* suffix,
                                     const char* kind, WriteFn&& write) noexcept {
    try {
        const std::string path = sessionSidecarPath(recordingPath, sessionDir, lastName, suffix);
        return writeSessionSidecar(path, kind, std::forward<WriteFn>(write));
    } catch (const std::exception& error) {
        // No complete destination exists yet; log only the borrowed kind.
        std::fprintf(stderr, "[mdojoxr] %s summary path preparation threw: %s\n",
                     kind, error.what());
    } catch (...) {
        std::fprintf(stderr, "[mdojoxr] %s summary path preparation threw: unknown exception\n",
                     kind);
    }
    return false;
}

// Everything writeSessionOutcome needs from the finished run, gathered by
// the caller (DojoApp) at the moment the frame loop exits. Summaries are
// taken by value because this function stamps them (see note above) —
// callers keep their own copies untouched.
struct SessionOutcomeInput {
    SessionSummary  combat;
    MovementSummary movement;
    AchievementSet  achievements;   // the live-accumulated set, not a re-evaluation
    SessionRunContext context;      // app-selected mode/objective/time policy, not gameplay truth
    // A recording binding requires both a path and a nonzero finalized ID.
    // Unrecorded sessions supply neither, and have zero recordedTrackingFrames.
    std::string     recordingPath;  // empty when this run made no .mdojoxr
    uint64_t        recordingSessionId = 0;  // finalized binary-header identity; never regenerated
    std::string     sessionDir;
    // Domain steps are gameplay/analytics truth. Raw tracking frames are
    // recorder truth and may differ when host failure interrupts the ordered
    // rule step after capture. Keeping both names here prevents accidental
    // cross-domain stamping at the final persistence boundary.
    uint32_t        completedSessionSteps = 0;
    uint64_t        recordedTrackingFrames = 0;
    double          durationSeconds = 0.0;
    // A terminal condition such as host failure or required-recording failure
    // may leave the final snapshot useful for review, but cannot advance
    // rolling progression.
    bool            incompleteRun = false;
    // Publication authority comes from context.interpretationKind. A current-
    // runtime reinterpretation is review-only and must not overwrite originating
    // sidecars or progression state.
    // Optional presentation provenance is supplied only after a screenshot
    // was published and fingerprinted. It is not gameplay, recorder, or
    // required-outcome truth.
    std::optional<PresentationEvidence> presentationEvidence;
};

// Keep persistence failure provenance as structured data rather than reducing
// four independently best-effort writes to one opaque boolean. A replay skips
// the complete write set; that explicit state is distinct from an attempted
// write failure without making gameplay/rendering depend on persistence.
struct SessionOutcomeWrites {
    bool combat = false;
    bool movement = false;
    bool achievements = false;
    bool context = false;
    bool manifest = false;  // written only after the four per-recording artifacts succeed
    // No member is replaced when the previous receipt cannot be retired.
    bool manifestInvalidationFailed = false;
    // Rejected before retiring any receipt or publishing any sidecar. A partial
    // identity must not silently become an unrecorded/rolling outcome.
    bool recordingBindingInvalid = false;
    bool presentationEvidence = false;
    // A recording-backed manifest is published only when its raw count can
    // be represented by the sidecar schema and agrees with completed domain
    // steps. Independent sidecars remain useful evidence, but no commit
    // receipt may claim that they describe one coherent replay result.
    bool manifestSkippedForFrameCountMismatch = false;
    bool presentationEvidenceSkippedForFrameCountOverflow = false;
    bool career = false;
    bool careerSkippedForIncompleteRun = false;
    // Accepted raw frames from more than one tracking source remain valuable
    // for review, but their combined movement evidence is not a single
    // physically continuous measurement. Do not let that derived aggregate
    // alter a cross-session training profile.
    bool careerSkippedForMixedTrackingSource = false;
    // Experimental arcade cuts cannot enter lifetime Deflection/career totals.
    bool careerSkippedForResearchExercise = false;
    bool careerSkippedForUncommittedOutcome = false;
    bool allSkippedForReplay = false;

    bool perRecordingArtifactsSucceeded() const {
        return combat && movement && achievements && context;
    }
};

struct SessionOutcomeResult {
    // Published progression, or the loaded prior profile when skipped/failed.
    // New-best/unlock flags describe only a successfully published career.
    CareerMergeResult career;
    SessionOutcomeWrites writes;
    bool allWritesSucceeded = true;
};

// The app owns process lifetime, while this persistence boundary owns the
// durable-result truth. Keep the mapping explicit and pure so the app can
// finish every orderly shutdown step, then accurately report an incomplete
// session artifact to scripts and callers.
inline int sessionOutcomeExitCode(const SessionOutcomeResult& outcome) {
    return outcome.allWritesSucceeded ? 0 : 1;
}

// The single end-of-run persistence step. Fault-tolerant by design: a
// failed write is logged and reflected in allWritesSucceeded, but never
// aborts the remaining sidecars after publication admission. Invalid bindings
// are rejected before publication starts. Career progression is stricter:
// it advances only after the complete core artifact set publishes its receipt.
inline SessionOutcomeResult writeSessionOutcome(SessionOutcomeInput in) {
    SessionOutcomeResult out{};
    bool& ok = out.allWritesSucceeded;

    // Replay is a read-only review of a prior recording. It may recreate
    // gameplay summaries in memory for the HUD/exit text, but those derived
    // values must never replace the last live-session sidecars in sessionDir.
    // Load the career only so the caller can display truthful existing
    // progression; do not stamp, merge, or write any durable artifact.
    const std::string careerPath = in.sessionDir + "/career.json";
    if (!isOriginatingEvaluation(in.context.interpretationKind)) {
        out.career.profile = loadCareerProfile(careerPath);
        out.writes.allSkippedForReplay = true;
        return out;
    }

    const bool recordingBound = !in.recordingPath.empty();
    const bool hasRecordingId = in.recordingSessionId != 0;
    // Path selection and recorder consistency checks must describe the same
    // binding. Check before invalidating a prior commit: malformed caller facts
    // cannot authorize replacing either recorded or rolling session evidence.
    if (recordingBound != hasRecordingId ||
        (!recordingBound && in.recordedTrackingFrames != 0)) {
        ok = false;
        out.writes.recordingBindingInvalid = true;
        out.writes.careerSkippedForUncommittedOutcome = true;
        out.career.profile = loadCareerProfile(careerPath);
        return out;
    }

    const std::string manifestPath = sessionSidecarPath(
        in.recordingPath, in.sessionDir, "outcome_last.json", ".outcome.json");
    if (!invalidateSessionOutcomeManifest(manifestPath)) {
        ok = false;
        out.writes.manifestInvalidationFailed = true;
        out.writes.careerSkippedForUncommittedOutcome = true;
        out.career.profile = loadCareerProfile(careerPath);
        return out;
    }

    const bool recordedFrameCountFitsSidecars =
        !recordingBound || in.recordedTrackingFrames <= std::numeric_limits<uint32_t>::max();
    const bool recordingFrameCountMatchesCompletedSteps =
        !recordingBound || (recordedFrameCountFitsSidecars &&
                            in.recordedTrackingFrames == in.completedSessionSteps);
    // It is safe to use this count only after the representability check. For
    // non-recording sessions it remains the completed domain-step count,
    // preserving the rolling session-directory sidecar behavior.
    const uint32_t recordingBoundFrames = recordingBound && recordedFrameCountFitsSidecars
        ? static_cast<uint32_t>(in.recordedTrackingFrames)
        : in.completedSessionSteps;

    // Keep review provenance coupled to the same final values that govern
    // this write. The app pre-populates these fields for its own finalization
    // log, while this boundary makes direct/headless callers equally honest.
    in.context.recordedTrackingFrames = recordingBound ? in.recordedTrackingFrames : 0;
    in.context.completedSessionSteps = in.completedSessionSteps;

    // 1. Domain summaries: stamp with completed rule steps, then write. They
    // must never be rewritten to imitate raw recorder count.
    in.combat.frames            = in.completedSessionSteps;
    in.combat.durationSeconds   = in.durationSeconds;
    in.movement.frames          = in.completedSessionSteps;
    in.movement.durationSeconds = in.durationSeconds;

    out.writes.combat = writeSessionSidecar(
        in.recordingPath, in.sessionDir, "combat_last.json", ".combat.json",
        "combat", [&](const std::string& p) {
            return writeCombatSummary(p, in.combat, in.recordingSessionId);
        });
    ok &= out.writes.combat;
    out.writes.movement = writeSessionSidecar(
        in.recordingPath, in.sessionDir, "movement_last.json", ".movement.json",
        "movement", [&](const std::string& p) {
            return writeMovementSummary(p, in.movement, in.recordingSessionId);
        });
    ok &= out.writes.movement;

    // 2. Derived: persist the accumulated live set as-is, bound to the same
    // finalized recorder identity as the raw summaries when one exists.
    out.writes.achievements = writeSessionSidecar(
        in.recordingPath, in.sessionDir, "achievements_last.json", ".achievements.json",
        "achievements",
        [&](const std::string& p) {
            return writeAchievements(p, in.achievements, in.recordingSessionId);
        });
    ok &= out.writes.achievements;

    // 3. App policy: preserve selected finite objectives/time bounds for
    // later review without adding them to gameplay or recorder truth.
    out.writes.context = writeSessionSidecar(
        in.recordingPath, in.sessionDir, "context_last.json", ".context.json",
        "session context", [&](const std::string& p) {
            return writeSessionRunContext(p, in.context, in.recordingSessionId);
        });
    ok &= out.writes.context;

    // A screenshot sidecar is deliberately optional and never joins the core
    // outcome manifest. It is emitted only beside a finalized recording, so
    // review can reject it against binary-header identity and frame truth.
    if (in.presentationEvidence.has_value() && recordedFrameCountFitsSidecars) {
        out.writes.presentationEvidence = writeSessionSidecar(
            in.recordingPath, in.sessionDir, "presentation_last.json", ".presentation.json",
            "presentation evidence", [&](const std::string& p) {
                return writePresentationEvidence(p, *in.presentationEvidence,
                                                 in.recordingSessionId, recordingBoundFrames);
            });
        ok &= out.writes.presentationEvidence;
    } else if (in.presentationEvidence.has_value()) {
        // Presentation evidence is bound to recorder frame truth, whose
        // existing on-disk schema is uint32. Do not truncate an overlong run.
        out.writes.presentationEvidenceSkippedForFrameCountOverflow = true;
        ok = false;
    }

    // 4. Commit record: it carries no gameplay or analytics truth. Its sole
    // job is to make the completed four-artifact set visible to review as one
    // coherent result. Do not publish it after a partial fan-out.
    if (out.writes.perRecordingArtifactsSucceeded() &&
        recordingFrameCountMatchesCompletedSteps) {
        out.writes.manifest = writeSessionSidecar(
            manifestPath,
            "session outcome", [&](const std::string& p) {
                return writeSessionOutcomeManifest(p, in.recordingSessionId,
                                                   recordingBoundFrames);
            });
        ok &= out.writes.manifest;
    } else if (out.writes.perRecordingArtifactsSucceeded()) {
        out.writes.manifestSkippedForFrameCountMismatch = true;
        ok = false;
    }

    // 5. Rolling aggregate: an incomplete, mixed-source, or uncommitted run
    // retains its local evidence for review but cannot distort cross-session
    // progression. Source continuity is app-owned provenance in `context`;
    // this boundary applies the resulting eligibility policy once, rather
    // than teaching gameplay, movement analytics, or career merge about
    // tracking-source selection.
    const CareerProfile prior = loadCareerProfile(careerPath);
    if (in.incompleteRun) {
        out.career.profile = prior;
        out.writes.careerSkippedForIncompleteRun = true;
        return out;
    }
    if (in.context.trackingSourceMixed) {
        out.career.profile = prior;
        out.writes.careerSkippedForMixedTrackingSource = true;
        return out;
    }
    // Actual block history, not merely enabling an optional capability,
    // determines whether this run used incomparable research-only mechanics.
    // A direct research host can also produce the separately typed arcade
    // event outside Basic; guard that case independently of block history.
    bool researchExecuted = in.combat.modeledCutKills != 0;
    if (in.combat.basicTraining.available) {
        const auto& training = in.combat.basicTraining;
        if (training.blockCount > kBasicTrainingMaxBlocks) researchExecuted = true;
        else for (std::uint32_t i = 0; i < training.blockCount; ++i) {
            if (training.blocks[i].policy.exercise != BasicExercise::Deflection) {
                researchExecuted = true;
                break;
            }
        }
    }
    if (researchExecuted) {
        out.career.profile = prior;
        out.writes.careerSkippedForResearchExercise = true;
        return out;
    }
    if (!out.writes.manifest) {
        out.career.profile = prior;
        out.writes.careerSkippedForUncommittedOutcome = true;
        return out;
    }
    // A pure merge is a proposal, not yet published progression. Keep the
    // previous profile and empty award flags visible if this write fails.
    const CareerMergeResult candidate =
        mergeSessionIntoCareer(prior, in.combat, in.movement, in.achievements);
    out.career.profile = prior;
    out.writes.career = writeSessionSidecar(careerPath, "career",
        [&](const std::string& p) { return writeCareerProfile(p, candidate.profile); });
    ok &= out.writes.career;
    if (out.writes.career) out.career = candidate;

    return out;
}

}  // namespace mdojo
