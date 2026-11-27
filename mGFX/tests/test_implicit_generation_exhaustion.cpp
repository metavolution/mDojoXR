// Exercises the production application methods with controlled presentation
// edges and the real cadence, request, callback and production ledger types.
#include "ImplicitObservationCadence.h"
#include "ImplicitProductionAttempt.h"
#include "SculptureProductionControlPlane.h"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace mgfx { struct Camera {}; }

namespace epi_sculpt {
struct ImplicitFrameIdentity {
    std::uint32_t generation = 0;
    std::uint32_t slotIndex = SculptureProductionPublicationIdentity::kNoSlot;
    std::uint64_t allocationGeneration = 0;
    bool externalMemory = false;
    bool valid() const noexcept { return generation != 0U; }
};
struct ResetIntent {
    std::uint64_t sequence = 1U;
    bool pending(SculptureProductionRoute) const noexcept { return true; }
};
struct ResetOwner {
    unsigned acknowledgements = 0U;
    void acknowledge(const ResetIntent&, SculptureProductionRoute) noexcept {
        ++acknowledgements;
    }
};
struct SculptureFramePlan {
    struct World { float time = 1.0f; float morph = 0.0f; };
    bool presentationOwnership() const noexcept { return true; }
    int paramsForProduction(SculptureProductionRoute) const noexcept { return 0; }
    World worldState() const noexcept { return {}; }
    ResetIntent temporalReset() const noexcept { return {}; }
    std::uint64_t frameSequence() const noexcept { return 1U; }
};
bool includesImplicitField(bool selected) noexcept { return selected; }

struct FakeDirector {
    ImplicitFrameIdentity published{};
    ImplicitFrameIdentity publishOnPrepare{};
    ImplicitFrameIdentity publishOnSubmit{};
    ImplicitProductionAttemptOutcome outcome = ImplicitProductionAttemptOutcome::ProducerRejected;
    ImplicitProductionAttemptObserver pendingObserver{};
    std::uint32_t prepared = 0U;
    std::uint32_t submitted = 0U;
    unsigned prepareCount = 0U;
    unsigned submitCount = 0U;
    bool ready = true;
    bool deferCallback = false;
    bool prepareImplicitObservation(const mgfx::Camera&, int, float, float, float,
                                    std::uint32_t generation, ImplicitFrameRequest& request) {
        ++prepareCount;
        prepared = generation;
        request.frame.generation = generation;
        request.frame.time = 1.0f;
        if (publishOnPrepare.valid()) published = publishOnPrepare;
        return ready;
    }
    ImplicitFrameIdentity implicitPublishedFrame() const noexcept { return published; }
    float implicitUpdateHz() const noexcept { return 0.0f; }
    void submitImplicitObservation(const ImplicitFrameRequest& request,
                                   ImplicitProductionAttemptObserver observer) {
        ++submitCount;
        submitted = request.frame.generation;
        if (publishOnSubmit.valid()) published = publishOnSubmit;
        if (deferCallback) pendingObserver = observer;
        else observer.notify({.outcome = outcome, .generation = submitted});
    }
};
struct Bindings {
    FakeDirector value;
    FakeDirector& director() noexcept { return value; }
};
class SculptureApplication {
public:
    struct FrameContext {
        SculptureFramePlan frame;
        SculptureProductionScheduleSet productionSchedules;
        float deltaSeconds = 0.01f;
        const SculptureFramePlan& plan() const noexcept { return frame; }
    };
    struct PendingImplicitProduction {
        std::uint64_t scheduleSequence = 0U;
        ImplicitFrameRequest request{};
        ResetIntent temporalReset{};
        bool matches(std::uint64_t sequence) const noexcept {
            return scheduleSequence != 0U && scheduleSequence == sequence;
        }
        void clear() noexcept { *this = {}; }
    };
    void observeImplicitProductionPublication(const ImplicitFrameIdentity&) noexcept;
    static void observeImplicitProductionAttempt(void*, std::uint64_t,
                                                  const ImplicitProductionAttemptReport&) noexcept;
    void settleImplicitProductionAttempt(std::uint64_t,
                                          const ImplicitProductionAttemptReport&) noexcept;
    void prepareImplicitProduction(FrameContext&, const mgfx::Camera&);
    std::uint32_t implicitGeneration_ = 0U;
    Bindings bindings;
    Bindings* presentationBindings_ = &bindings;
    ImplicitObservationCadence implicitObservationCadence_;
    SculptureProductionControlPlane productionControl_;
    struct { ResetOwner temporalReset; } appState_;
    std::array<PendingImplicitProduction, SculptureProductionScheduleSet::kCapacity>
        pendingImplicitProductions_{};
};

#include "implicit_generation_methods.inc"
} // namespace epi_sculpt

namespace {
using namespace epi_sculpt;

std::uint64_t acceptEarlier(SculptureApplication& app, std::uint32_t generation) {
    SculptureProductionScheduleSet schedules;
    const auto* schedule = app.productionControl_.record(schedules, {
        .route = SculptureProductionRoute::ImplicitField,
        .frameSequence = 1U,
        .timing = {.submit = true, .cadenceDue = true},
        .generationIntent = generation,
    });
    assert(schedule);
    const auto sequence = schedule->scheduleSequence;
    assert(app.productionControl_.accept(sequence, generation));
    app.implicitGeneration_ = generation;
    return sequence;
}

void checkPublication(const SculptureApplication& app, std::uint32_t generation,
                      std::uint64_t sequence) {
    const auto* receipt = app.productionControl_.findPublished(
        SculptureProductionRoute::ImplicitField, generation);
    assert(receipt && receipt->scheduleSequence == sequence);
    assert(receipt->publication.transport == SculptureProductionTransport::HostStaged);
}

void testPreparationPollBeforeRejectedRequest() {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    app.bindings.value.publishOnPrepare.generation = 7U;
    app.bindings.value.ready = false;
    SculptureApplication::FrameContext frame;
    app.prepareImplicitProduction(frame, {});
    checkPublication(app, 7U, previous);
    assert(app.bindings.value.submitCount == 0U);
    assert(frame.productionSchedules.empty());
    assert(app.implicitGeneration_ == 7U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
    assert(app.productionControl_.latest()->scheduleSequence == previous);

    // Re-observation changes no acceptance, schedule, or reset state.
    SculptureApplication::FrameContext repeated;
    app.prepareImplicitProduction(repeated, {});
    checkPublication(app, 7U, previous);
    assert(app.productionControl_.latest()->scheduleSequence == previous);
    assert(app.implicitGeneration_ == 7U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
}

void testSubmissionPoll(ImplicitProductionAttemptOutcome outcome) {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    app.bindings.value.publishOnSubmit.generation = 7U;
    app.bindings.value.outcome = outcome;
    SculptureApplication::FrameContext frame;
    app.prepareImplicitProduction(frame, {});
    assert(app.bindings.value.submitCount == 1U);
    assert(app.bindings.value.submitted == 8U);
    checkPublication(app, 7U, previous);
    const auto* current = app.productionControl_.latest();
    assert(current && current->scheduleSequence != previous);
    if (outcome == ImplicitProductionAttemptOutcome::Accepted) {
        assert(current->accepted() && current->committedGeneration == 8U);
        assert(app.implicitGeneration_ == 8U);
        assert(app.appState_.temporalReset.acknowledgements == 1U);
    } else {
        assert(current->deferred());
        assert(current->deferralReason == SculptureProductionDeferralReason::ProducerRejected);
        assert(app.implicitGeneration_ == 7U);
        assert(app.appState_.temporalReset.acknowledgements == 0U);
    }
    assert(!app.productionControl_.findPublished(SculptureProductionRoute::ImplicitField, 8U));
}

void testDeferredSettlement(ImplicitProductionAttemptOutcome outcome) {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    app.bindings.value.publishOnSubmit.generation = 7U;
    app.bindings.value.deferCallback = true;
    SculptureApplication::FrameContext frame;
    app.prepareImplicitProduction(frame, {});
    checkPublication(app, 7U, previous);
    const auto sequence = app.productionControl_.latest()->scheduleSequence;
    assert(app.productionControl_.find(sequence)->pending());
    assert(app.implicitGeneration_ == 7U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
    const auto callback = app.bindings.value.pendingObserver;
    callback.notify({.outcome = outcome, .generation = 8U});
    const auto* current = app.productionControl_.find(sequence);
    if (outcome == ImplicitProductionAttemptOutcome::Accepted) {
        assert(current->accepted() && app.implicitGeneration_ == 8U);
        assert(app.appState_.temporalReset.acknowledgements == 1U);
    } else {
        assert(current->deferred() && app.implicitGeneration_ == 7U);
        assert(app.appState_.temporalReset.acknowledgements == 0U);
    }
    const auto settledAttempt = current->attempt;
    callback.notify({.outcome = outcome, .generation = 8U});
    assert(app.productionControl_.find(sequence)->attempt == settledAttempt);
    assert(app.appState_.temporalReset.acknowledgements ==
           (outcome == ImplicitProductionAttemptOutcome::Accepted ? 1U : 0U));
}

void testPendingAttemptBlocksDuplicateGeneration(ImplicitProductionAttemptOutcome outcome) {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    app.bindings.value.deferCallback = true;
    SculptureApplication::FrameContext first;
    app.prepareImplicitProduction(first, {});
    assert(app.bindings.value.submitCount == 1U && app.bindings.value.submitted == 8U);
    const auto sequence = app.productionControl_.latest()->scheduleSequence;
    const auto callback = app.bindings.value.pendingObserver;
    assert(app.productionControl_.find(sequence)->pending());

    // The renderer may publish the preceding field during preparation even
    // while the new attempt is awaiting its submission callback.
    app.bindings.value.publishOnPrepare.generation = 7U;
    SculptureApplication::FrameContext whilePending;
    app.prepareImplicitProduction(whilePending, {});
    checkPublication(app, 7U, previous);
    assert(app.bindings.value.prepareCount == 2U && app.bindings.value.submitCount == 1U);
    assert(whilePending.productionSchedules.empty());
    assert(app.productionControl_.latest()->scheduleSequence == sequence);
    assert(app.productionControl_.find(sequence)->pending());
    assert(app.implicitGeneration_ == 7U && app.appState_.temporalReset.acknowledgements == 0U);

    callback.notify({.outcome = outcome, .generation = 8U});
    const bool accepted = outcome == ImplicitProductionAttemptOutcome::Accepted;
    assert(app.implicitGeneration_ == (accepted ? 8U : 7U));
    assert(app.appState_.temporalReset.acknowledgements == (accepted ? 1U : 0U));
    SculptureApplication::FrameContext retry;
    app.prepareImplicitProduction(retry, {});
    assert(app.bindings.value.submitCount == 2U);
    assert(app.bindings.value.submitted == (accepted ? 9U : 8U));
    const auto retrySequence = app.productionControl_.latest()->scheduleSequence;
    assert(retrySequence != sequence && app.productionControl_.find(retrySequence)->pending());
    const auto retryCallback = app.bindings.value.pendingObserver;
    callback.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted, .generation = 8U});
    assert(app.productionControl_.find(retrySequence)->pending());
    assert(app.implicitGeneration_ == (accepted ? 8U : 7U));
    retryCallback.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                          .generation = accepted ? 9U : 8U});
    assert(app.implicitGeneration_ == (accepted ? 9U : 8U));
}

void testMismatchedDeferredCallback() {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    app.bindings.value.publishOnSubmit.generation = 7U;
    app.bindings.value.deferCallback = true;
    SculptureApplication::FrameContext frame;
    app.prepareImplicitProduction(frame, {});
    const auto sequence = app.productionControl_.latest()->scheduleSequence;
    app.bindings.value.pendingObserver.notify({
        .outcome = ImplicitProductionAttemptOutcome::Accepted, .generation = 9U});
    const auto* receipt = app.productionControl_.find(sequence);
    assert(receipt && receipt->deferred());
    assert(receipt->deferralReason == SculptureProductionDeferralReason::TransportRejected);
    assert(app.implicitGeneration_ == 7U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
    checkPublication(app, 7U, previous);
}

void testFrameScheduleAdmission() {
    SculptureProductionControlPlane control;
    SculptureProductionScheduleSet schedules;
    const auto* first = control.record(schedules, {
        .route = SculptureProductionRoute::CanonicalFeedback,
        .frameSequence = 42U,
        .timing = {.submit = true},
        .generationIntent = 1U,
    });
    assert(first && first->scheduleSequence == 1U);
    assert(!control.record(schedules, {
        .route = SculptureProductionRoute::CanonicalFeedback,
        .frameSequence = 42U,
        .timing = {.submit = true},
        .generationIntent = 2U,
    }));
    assert(!control.record(schedules, {
        .route = SculptureProductionRoute::ImplicitField,
        .frameSequence = 43U,
        .timing = {.submit = true},
        .generationIntent = 1U,
    }));
    assert(schedules.size() == 1U && control.find(1U)->pending());
    const auto* second = control.record(schedules, {
        .route = SculptureProductionRoute::ImplicitField,
        .frameSequence = 42U,
        .timing = {.submit = true},
        .generationIntent = 1U,
    });
    assert(second && second->scheduleSequence == 2U && schedules.size() == 2U);
    assert(schedules.find(SculptureProductionRoute::CanonicalFeedback) == first);
    assert(schedules.find(SculptureProductionRoute::ImplicitField) == second);
    assert(!schedules.add({.route = SculptureProductionRoute::ImplicitField,
                           .frameSequence = 42U}));
    assert(!schedules.add({.route = SculptureProductionRoute::DedicatedWorld,
                           .frameSequence = 43U}));
    assert(schedules.size() == 2U);

    schedules.clear();
    assert(control.record(schedules, {
        .route = SculptureProductionRoute::CanonicalFeedback,
        .frameSequence = 43U,
        .timing = {.submit = false},
    }));
    assert(!control.record(schedules, {
        .route = SculptureProductionRoute::CanonicalFeedback,
        .frameSequence = 43U,
        .timing = {.submit = true},
    }));
    const auto* next = control.record(schedules, {
        .route = SculptureProductionRoute::CompactInstances,
        .frameSequence = 43U,
        .timing = {.submit = true},
        .generationIntent = 1U,
    });
    assert(next && next->scheduleSequence == 3U);
}

void testEvictedPublicationIsUnknown() {
    SculptureApplication app;
    const auto previous = acceptEarlier(app, 7U);
    for (unsigned i = 0; i < 128U; ++i) {
        SculptureProductionScheduleSet schedules;
        const auto* schedule = app.productionControl_.record(schedules, {
            .route = SculptureProductionRoute::ImplicitField,
            .frameSequence = 2U,
            .timing = {.submit = true, .cadenceDue = true},
            .generationIntent = 100U + i,
        });
        assert(schedule);
        assert(app.productionControl_.defer(schedule->scheduleSequence,
                                            SculptureProductionDeferralReason::ProducerRejected));
    }
    assert(!app.productionControl_.find(previous));
    app.bindings.value.publishOnPrepare.generation = 7U;
    app.bindings.value.ready = false;
    SculptureApplication::FrameContext frame;
    app.prepareImplicitProduction(frame, {});
    assert(!app.productionControl_.findPublished(SculptureProductionRoute::ImplicitField, 7U));
    assert(app.bindings.value.submitCount == 0U);
    assert(app.implicitGeneration_ == 7U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
}
} // namespace

int main() {
    using namespace epi_sculpt;
    constexpr auto max = std::numeric_limits<std::uint32_t>::max();
    SculptureApplication app;
    mgfx::Camera camera;
    app.implicitGeneration_ = max - 1U;

    SculptureApplication::FrameContext rejected;
    app.prepareImplicitProduction(rejected, camera);
    assert(app.bindings.value.submitted == max);
    assert(app.implicitGeneration_ == max - 1U);
    assert(app.appState_.temporalReset.acknowledgements == 0U);
    const auto* rejectedReceipt = app.productionControl_.latest();
    assert(rejectedReceipt && rejectedReceipt->attempt == SculptureProductionAttemptOutcome::Deferred);
    assert(rejectedReceipt->deferralReason == SculptureProductionDeferralReason::ProducerRejected);

    app.bindings.value.outcome = ImplicitProductionAttemptOutcome::Accepted;
    SculptureApplication::FrameContext accepted;
    app.prepareImplicitProduction(accepted, camera);
    assert(app.bindings.value.submitted == max);
    assert(app.implicitGeneration_ == max);
    assert(app.appState_.temporalReset.acknowledgements == 1U);
    const auto* acceptedReceipt = app.productionControl_.latest();
    assert(acceptedReceipt && acceptedReceipt->accepted());
    const auto sequence = acceptedReceipt->scheduleSequence;

    // The final accepted result becomes available in the preparation poll.
    app.bindings.value.published.generation = max;
    SculptureApplication::FrameContext exhausted;
    app.prepareImplicitProduction(exhausted, camera);
    assert(app.bindings.value.prepareCount == 3U);
    assert(app.bindings.value.prepared == max);
    assert(app.bindings.value.submitCount == 2U);
    assert(app.implicitGeneration_ == max);
    assert(app.appState_.temporalReset.acknowledgements == 1U);
    assert(exhausted.productionSchedules.empty());
    assert(app.productionControl_.latest()->scheduleSequence == sequence);
    const auto* published = app.productionControl_.findPublished(
        SculptureProductionRoute::ImplicitField, max);
    assert(published && published->scheduleSequence == sequence);

    // No producer/output and no accepted receipt must remain unknown, and the
    // exhausted call must not advance the cadence's retry clock.
    SculptureApplication missing;
    missing.implicitGeneration_ = max;
    missing.bindings.value.published.generation = max;
    SculptureApplication::FrameContext unavailable;
    missing.prepareImplicitProduction(unavailable, camera);
    assert(missing.bindings.value.submitCount == 0U);
    assert(missing.productionControl_.latest() == nullptr);
    assert(!missing.productionControl_.findPublished(SculptureProductionRoute::ImplicitField, max));
    assert(missing.appState_.temporalReset.acknowledgements == 0U);
    ImplicitFrameRequest probe{};
    assert(missing.implicitObservationCadence_.beginAttempt(0.0, probe, 1.0f, true));

    SculptureApplication noProducer;
    noProducer.implicitGeneration_ = max;
    noProducer.bindings.value.ready = false;
    SculptureApplication::FrameContext noOutput;
    noProducer.prepareImplicitProduction(noOutput, camera);
    assert(noProducer.bindings.value.submitCount == 0U);
    assert(noProducer.productionControl_.latest() == nullptr);
    assert(noOutput.productionSchedules.empty());

    testFrameScheduleAdmission();
    testPreparationPollBeforeRejectedRequest();
    testSubmissionPoll(ImplicitProductionAttemptOutcome::Accepted);
    testSubmissionPoll(ImplicitProductionAttemptOutcome::ProducerRejected);
    testDeferredSettlement(ImplicitProductionAttemptOutcome::Accepted);
    testDeferredSettlement(ImplicitProductionAttemptOutcome::FrameSubmissionRejected);
    testPendingAttemptBlocksDuplicateGeneration(ImplicitProductionAttemptOutcome::Accepted);
    testPendingAttemptBlocksDuplicateGeneration(ImplicitProductionAttemptOutcome::FrameSubmissionRejected);
    testMismatchedDeferredCallback();
    testEvictedPublicationIsUnknown();
}
