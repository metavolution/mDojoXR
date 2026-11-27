#include "ImplicitObservationCadence.h"
#include "ImplicitObservationSession.h"
#include "SculptureTemporalReset.h"

#include <cassert>
#include <iostream>
#include <limits>

using namespace epi_sculpt;

static ImplicitFrameRequest request(float time = 3.0f) {
    ImplicitFrameRequest result{};
    std::string diagnostic;
    assert(makeImplicitFrameRequest(SculptureProgramParams{}, time, 0.25f, 0.0f,
        1U, 640U, 480U, ImplicitCamera{}, result, diagnostic));
    return result;
}

static bool tokenControlledResetChecks() {
    using Comparison = ImplicitObservationCadence::ResetComparison;
    int failures = 0;
    const auto check = [&](bool condition, const char* message) {
        if (!condition) {
            ++failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    };
    const auto resetView = [] {
        auto view = request();
        SculptureProgramParams params{};
        params.temporalReset = true;
        view.params = gpu_abi::packProgramParams(params);
        return view;
    }();
    const auto originalParams = resetView.params;
    auto clearedView = resetView;
    clearedView.params = gpu_abi::packProgramParams(SculptureProgramParams{});
    ++clearedView.frame.generation;
    clearedView.frame.deltaSeconds = 0.01f;

    SculptureTemporalResetControl reset;
    const auto implicit = SculptureProductionRoute::ImplicitField;
    reset.request(temporalResetContribution(implicit));
    ImplicitObservationCadence cadence;
    auto attempted = reset.intent();
    check(cadence.beginAttempt(0.0, resetView, 10.0f,
                              attempted.pending(implicit), Comparison::CommandToken),
          "first token-controlled reset must be admitted");
    cadence.completeAttempt(resetView, true);
    reset.acknowledge(attempted, implicit);
    check(!reset.intent().pending(implicit), "acceptance must acknowledge this reset");
    check(!cadence.beginAttempt(1.0, clearedView, 10.0f,
                               reset.intent().pending(implicit), Comparison::CommandToken),
          "reset acknowledgment alone must not dirty a frozen implicit view");
    check(resetView.params == originalParams && resetView.params.outputScale[3] == 1.0f,
          "comparison and acceptance must retain the original reset producer payload");
    check(cadence.beginAttempt(1.0, clearedView, 10.0f),
          "accepted payload must remain raw when a caller explicitly uses legacy comparison");

    // New command identity must still force an otherwise identical view, but
    // rejected attempts retain the wall-clock retry ceiling and pending token.
    for (const auto result : {ImplicitSubmissionResult::Backpressure,
                              ImplicitSubmissionResult::Superseded,
                              ImplicitSubmissionResult::Failed}) {
        cadence.reset();
        check(cadence.beginAttempt(0.0, clearedView, 10.0f, false, Comparison::CommandToken),
              "baseline view must be admitted");
        cadence.completeAttempt(clearedView, true);
        reset.request(temporalResetContribution(implicit));
        attempted = reset.intent();
        check(cadence.beginAttempt(1.0, resetView, 10.0f,
                                  attempted.pending(implicit), Comparison::CommandToken),
              "a new pending command must force an equal observation");
        cadence.completeAttempt(resetView, result);
        check(reset.intent().pending(implicit), "rejection must not acknowledge reset");
        check(!cadence.beginAttempt(1.01, resetView, 10.0f, true, Comparison::CommandToken),
              "pending reset must not bypass retry ceiling");
        check(!cadence.beginAttempt(1.11, resetView, 10.0f, false, Comparison::CommandToken),
              "packed reset alone must not replace pending command admission");
        check(cadence.beginAttempt(1.11, resetView, 10.0f,
                                  attempted.pending(implicit), Comparison::CommandToken),
              "a rejected reset must be retryable after its wall-clock interval");
        cadence.completeAttempt(resetView, ImplicitSubmissionResult::Submitted);
        reset.acknowledge(attempted, implicit);
        check(!cadence.beginAttempt(2.0, clearedView, 10.0f,
                                   reset.intent().pending(implicit), Comparison::CommandToken),
              "retry acceptance must not create a reset-clearing follow-up");
    }

    // Boolean false is also used when a prepared frame is canceled/throws.
    cadence.reset();
    check(cadence.beginAttempt(0.0, resetView, 10.0f, true, Comparison::CommandToken),
          "canceled attempt must start normally");
    cadence.completeAttempt(resetView, false);
    check(!cadence.beginAttempt(0.01, resetView, 10.0f, true, Comparison::CommandToken),
          "canceling must retain the retry ceiling");
    check(cadence.beginAttempt(0.11, resetView, 10.0f, true, Comparison::CommandToken),
          "canceling must not consume observation acceptance");

    const auto checkDirty = [&](auto mutate) {
        ImplicitObservationCadence admission;
        check(admission.beginAttempt(0.0, clearedView, 10.0f, false, Comparison::CommandToken),
              "changed-view fixture must admit baseline");
        admission.completeAttempt(clearedView, true);
        auto changed = clearedView;
        mutate(changed);
        check(admission.beginAttempt(1.0, changed, 10.0f, false, Comparison::CommandToken),
              "only the reset lane may be excluded from token-controlled view identity");
    };
    checkDirty([](auto& v) { ++v.params.seedId; });
    checkDirty([](auto& v) { v.params.outputScale[0] += 0.1f; });
    checkDirty([](auto& v) { v.params.outputScale[1] += 0.1f; });
    checkDirty([](auto& v) { v.params.outputScale[2] += 0.1f; });
    checkDirty([](auto& v) { v.cameraPosition[0] += 1.0f; });
    checkDirty([](auto& v) { v.cameraTarget[0] += 1.0f; });
    checkDirty([](auto& v) { v.cameraUp[0] += 0.1f; });
    checkDirty([](auto& v) { v.fovYRadians += 0.1f; });
    checkDirty([](auto& v) { v.eyeSeparation += 0.1f; });
    checkDirty([](auto& v) { v.width *= 2U; });
    checkDirty([](auto& v) { v.height *= 2U; });
    checkDirty([](auto& v) { ++v.producerEpoch; });
    checkDirty([](auto& v) { v.frame.time += 0.1f; });
    checkDirty([](auto& v) { v.frame.morph += 0.1f; });

    // No command token: existing cadence and lightweight session callers keep
    // both edges of the raw reset payload significant.
    cadence.reset();
    check(cadence.beginAttempt(0.0, resetView, 10.0f), "legacy reset must admit");
    cadence.completeAttempt(resetView, true);
    check(cadence.beginAttempt(1.0, clearedView, 10.0f), "legacy reset clearing must stay dirty");
    cadence.completeAttempt(clearedView, true);
    check(cadence.beginAttempt(2.0, resetView, 10.0f), "legacy reset setting must stay dirty");

    ImplicitObservationSession session;
    auto legacy = resetView;
    legacy.frame.generation = session.nextGeneration();
    check(session.beginAttempt(0.0, legacy, 10.0f), "legacy session must accept reset payload");
    session.observer().notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                               .generation = legacy.frame.generation});
    legacy.params = clearedView.params;
    legacy.frame.generation = session.nextGeneration();
    check(session.beginAttempt(1.0, legacy, 10.0f), "legacy session must retain raw clearing semantics");
    return failures == 0;
}

int main() {
    if (!tokenControlledResetChecks()) return 1;
    // Device health is not admission. Every non-submitted result retains the
    // changed view for a later attempt, while legacy health semantics survive.
    for (const auto result : {ImplicitSubmissionResult::Backpressure,
                             ImplicitSubmissionResult::Superseded,
                             ImplicitSubmissionResult::Failed}) {
        ImplicitObservationCadence admission;
        auto pending = request();
        assert(admission.beginAttempt(0.0, pending, 10.0f));
        admission.completeAttempt(pending, result);
        pending.cameraPosition[0] = 4.0f;
        assert(!admission.beginAttempt(0.01, pending, 10.0f));
        assert(admission.beginAttempt(0.11, pending, 10.0f));
        admission.completeAttempt(pending, ImplicitSubmissionResult::Submitted);
        assert(!admission.beginAttempt(1.0, pending, 10.0f));
        assert(implicitSubmissionHealthy(result)
            == (result != ImplicitSubmissionResult::Failed));
    }
    ImplicitObservationCadence cadence;
    auto view = request();
    assert(cadence.beginAttempt(0.0, view, 10.0f));
    cadence.completeAttempt(view, true);
    // Paused output is reused despite new generation/delta bookkeeping.
    ++view.frame.generation;
    view.frame.deltaSeconds = 0.01f;
    assert(!cadence.beginAttempt(1.0, view, 10.0f));

    // Camera movement re-observes the frozen mathematical state.
    view.cameraPosition[0] = 2.0f;
    view.frame.deltaSeconds = 0.0f;
    assert(cadence.beginAttempt(1.0, view, 10.0f));
    assert(view.frame.time == 3.0f && view.frame.deltaSeconds == 0.0f);
    cadence.completeAttempt(view, true);
    assert(!cadence.beginAttempt(2.0, view, 10.0f));

    // A dropped request is not accepted. Rate-limited retries use the latest view.
    view.cameraTarget[0] = 1.0f;
    assert(cadence.beginAttempt(2.0, view, 10.0f));
    cadence.completeAttempt(view, false);
    view.cameraTarget[0] = 2.0f;
    assert(!cadence.beginAttempt(2.01, view, 10.0f));
    assert(cadence.beginAttempt(2.11, view, 10.0f));
    cadence.completeAttempt(view, true);
    assert(!cadence.beginAttempt(3.0, view, 10.0f));

    // Parameters, FOV and extent also dirty a stationary view.
    view.params.seedId++;
    assert(cadence.beginAttempt(3.0, view, 10.0f));
    cadence.completeAttempt(view, true);
    view.fovYRadians += 0.1f;
    assert(cadence.beginAttempt(3.11, view, 10.0f));
    cadence.completeAttempt(view, true);
    view.width *= 2;
    assert(cadence.beginAttempt(3.22, view, 10.0f));
    cadence.completeAttempt(view, true);

    // Rewind is a changed observation, not a wall-clock deadline reset.
    view.frame.time = 0.0f;
    assert(!cadence.beginAttempt(3.23, view, 10.0f));
    assert(cadence.beginAttempt(3.33, view, 10.0f));
    cadence.completeAttempt(view, true);
    cadence.reset();
    assert(cadence.beginAttempt(0.0, view, 10.0f));
    cadence.completeAttempt(view, true);

    // Playback speeds leave the wall-clock ceiling unchanged; a long gap
    // admits one fresh observation without replaying missed opportunities.
    int baselineCount = -1;
    for (float speed : {0.1f, 1.0f, 10.0f}) {
        cadence.reset();
        int count = 0;
        for (int frame = 0; frame < 1000; ++frame) {
            const double wall = frame / 1000.0;
            view.frame.time = static_cast<float>(wall) * speed;
            if (cadence.beginAttempt(wall, view, 30.0f)) {
                ++count;
                cadence.completeAttempt(view, true);
            }
        }
        assert(count == 30);
        if (baselineCount < 0) baselineCount = count;
        assert(count == baselineCount);
        view.frame.time = 100.0f;
        assert(cadence.beginAttempt(100.0, view, 30.0f));
        cadence.completeAttempt(view, true);
        view.frame.time += 1.0f;
        assert(!cadence.beginAttempt(100.0, view, 30.0f));
    }
    assert(!cadence.beginAttempt(std::numeric_limits<double>::quiet_NaN(), view, 30.0f));
    cadence.reset();
    assert(cadence.beginAttempt(0.0, view, 0.0f));
    cadence.completeAttempt(view, true);
    assert(!cadence.beginAttempt(0.0, view, 0.0f));
    view.frame.morph += 0.1f;
    assert(cadence.beginAttempt(0.0, view, 0.0f));

    // Lightweight frontends use the session wrapper so generation ownership
    // and outcome settlement remain outside the presentation adapter.
    ImplicitObservationSession session;
    auto sessionView = request();
    sessionView.frame.generation = session.nextGeneration();
    assert(session.beginAttempt(0.0, sessionView, 30.0f));
    assert(session.pending());
    session.observer().notify({
        .outcome = ImplicitProductionAttemptOutcome::ProducerBackpressure,
        .generation = sessionView.frame.generation,
    });
    assert(!session.pending());
    assert(session.generation() == 0U);

    // Rejection consumes attempt cadence but not mathematical generation. The
    // same generation/view can therefore be retried after the wall-clock
    // interval and becomes authoritative only after actual producer admission.
    sessionView.frame.generation = session.nextGeneration();
    assert(sessionView.frame.generation == 1U);
    assert(session.beginAttempt(1.0, sessionView, 30.0f));
    session.observer().notify({
        .outcome = ImplicitProductionAttemptOutcome::Accepted,
        .generation = sessionView.frame.generation,
    });
    assert(!session.pending());
    assert(session.generation() == 1U);
    sessionView.frame.generation = session.nextGeneration();
    assert(!session.beginAttempt(2.0, sessionView, 30.0f));

    std::cout << "Implicit observation cadence checks passed\n";
}
