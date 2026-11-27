#include "ImplicitObservationSession.h"

#include <cstdio>
#include <cstdlib>

using namespace epi_sculpt;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "Implicit mode settlement: %s\n", message);
        std::exit(1);
    }
}

ImplicitFrameRequest request(std::uint32_t generation) {
    ImplicitFrameRequest value{};
    value.frame.generation = generation;
    value.width = 640;
    value.height = 480;
    return value;
}

void checkResetBeforeAcceptance() {
    ImplicitObservationSession session;
    const auto first = request(session.nextGeneration());
    require(session.beginAttempt(10.0, first, 30.0f), "initial attempt rejected");
    const auto oldObserver = session.observer();
    session.reset();
    session.reset();
    require(session.pending(), "reset discarded pending attempt");
    require(!session.beginAttempt(11.0, first, 30.0f), "reset admitted concurrent attempt");

    oldObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                        .generation = first.frame.generation});
    require(!session.pending() && session.generation() == 1U && session.nextGeneration() == 2U,
            "accepted callback did not settle generation exactly once");
    // Same view and wall time: admission proves the deferred reset cleared
    // both view reuse and the previous attempt's rate-limit deadline.
    const auto second = request(session.nextGeneration());
    require(session.beginAttempt(10.0, second, 30.0f), "reset did not admit re-entry");
    const auto currentObserver = session.observer();
    oldObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                        .generation = first.frame.generation});
    require(session.pending() && session.generation() == 1U,
            "stale callback affected the new attempt");
    currentObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                            .generation = second.frame.generation});
    currentObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                            .generation = second.frame.generation});
    require(!session.pending() && session.generation() == 2U,
            "duplicate callback changed accepted generation");
    require(!session.beginAttempt(11.0, request(session.nextGeneration()), 30.0f),
            "accepted unchanged view was not retained");
}

void checkResetBeforeNonAcceptance(ImplicitProductionAttemptOutcome outcome,
                                   std::uint32_t reportedGeneration) {
    ImplicitObservationSession session;
    const auto first = request(session.nextGeneration());
    require(session.beginAttempt(10.0, first, 30.0f), "initial retry fixture rejected");
    const auto oldObserver = session.observer();
    session.reset();
    session.reset();
    oldObserver.notify({.outcome = outcome, .generation = reportedGeneration});
    require(!session.pending() && session.generation() == 0U && session.nextGeneration() == 1U,
            "nonacceptance advanced generation or stayed pending");
    const auto retry = request(session.nextGeneration());
    require(session.beginAttempt(10.0, retry, 30.0f), "reset did not admit same-generation retry");
    const auto retryObserver = session.observer();
    // Both attempts have generation 1: only the observer token distinguishes
    // a late callback from the current retry.
    oldObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                        .generation = retry.frame.generation});
    require(session.pending() && session.generation() == 0U,
            "stale callback settled same-generation retry");
    retryObserver.notify({.outcome = ImplicitProductionAttemptOutcome::Accepted,
                          .generation = retry.frame.generation});
    require(!session.pending() && session.generation() == 1U,
            "retry acceptance was not committed");
}
} // namespace

int main() {
    checkResetBeforeAcceptance();
    for (const auto outcome : {ImplicitProductionAttemptOutcome::ProducerBackpressure,
                               ImplicitProductionAttemptOutcome::ProducerRejected,
                               ImplicitProductionAttemptOutcome::FrameSubmissionRejected,
                               ImplicitProductionAttemptOutcome::TransportBackpressure,
                               ImplicitProductionAttemptOutcome::TransportRejected}) {
        checkResetBeforeNonAcceptance(outcome, 1U);
    }
    checkResetBeforeNonAcceptance(ImplicitProductionAttemptOutcome::Accepted, 2U);
    checkResetBeforeNonAcceptance(ImplicitProductionAttemptOutcome::Accepted, 0U);
    std::puts("Implicit deferred mode settlement checks passed");
}
