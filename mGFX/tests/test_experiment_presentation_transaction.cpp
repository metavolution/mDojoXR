#include "ExperimentCausalFrameHistory.h"
#include "ExperimentPresentationReceipt.h"
#include "ExperimentRuntimeCoordinator.h"
#include "ExperimentRouteFactory.h"

#include <cassert>
#include <array>
#include <cstdint>
#include <span>
#include <type_traits>

static_assert(!std::is_copy_constructible_v<
    epi_sculpt::ExperimentRuntimeCoordinator::PresentationFrameTransaction>);
static_assert(std::is_nothrow_move_constructible_v<
    epi_sculpt::ExperimentRuntimeCoordinator::PresentationFrameTransaction>);
static_assert(std::is_nothrow_move_assignable_v<
    epi_sculpt::ExperimentRuntimeCoordinator::PresentationFrameTransaction>);

int main() {
    using epi_sculpt::ExperimentPresentationAttemptState;
    using epi_sculpt::ExperimentPresentationReceipt;
    using epi_sculpt::ExperimentResourceTransport;
    using mgfx::vk::FrameOutcome;

    // A frame can select a scientific publication and still abort before a
    // truthful native FrameOutcome exists. Selection remains observable, but it
    // must never be promoted into submission/presentation evidence.
    ExperimentPresentationReceipt aborted{};
    aborted.frameSequence = 17U;
    aborted.selectPublication(
        9U, 3U, 41U, ExperimentResourceTransport::ExternalMemory, 0x5U);
    aborted.recordNativeNamespace(4U, 7U, 11U);
    aborted.abort(4U, 8U, 12U);

    assert(aborted.completed());
    assert(aborted.aborted());
    assert(!aborted.settled());
    assert(aborted.attemptState == ExperimentPresentationAttemptState::Aborted);
    assert(aborted.selected());
    assert(!aborted.frameSubmitted());
    assert(!aborted.submitted());
    assert(!aborted.presentationConfirmed());
    assert(aborted.submissionSerial == 0U);
    // The namespace captured at selection is stronger than post-failure values.
    assert(aborted.deviceGeneration == 4U);
    assert(aborted.surfaceGeneration == 7U);
    assert(aborted.swapchainGeneration == 11U);

    // Completed aborts belong in causal history too.  They tell tooling that a
    // presentation attempt existed without inventing a native skip outcome.
    epi_sculpt::ExperimentCausalContributionInput causalInput{};
    causalInput.kind = epi_sculpt::ExperimentCausalContributionKind::Primary;
    causalInput.experimentId = "transaction-test";
    causalInput.presentation = aborted;
    const std::array causalInputs{causalInput};
    const auto snapshot = epi_sculpt::ExperimentCausalFrameProjector::project(
        1U, aborted.frameSequence, 0, std::span{causalInputs});
    assert(snapshot.valid());
    assert(snapshot.primary() != nullptr);
    assert(snapshot.primary()->hasPresentation);
    assert(snapshot.primary()->presentation.aborted());
    assert(!snapshot.primary()->presentation.presentationConfirmed());

    // Normal settlement preserves the existing native evidence contract.
    ExperimentPresentationReceipt presented{};
    presented.frameSequence = 18U;
    presented.selectPublication(
        10U, 3U, 42U, ExperimentResourceTransport::HostStaged, 0U);
    presented.settle(
        FrameOutcome::SubmittedPresented,
        123U, 5U, 8U, 13U);

    assert(presented.completed());
    assert(presented.settled());
    assert(!presented.aborted());
    assert(presented.attemptState == ExperimentPresentationAttemptState::Settled);
    assert(presented.frameSubmitted());
    assert(presented.submitted());
    assert(presented.presentationConfirmed());
    assert(presented.submissionSerial == 123U);
    assert(presented.deviceGeneration == 5U);
    assert(presented.surfaceGeneration == 8U);
    assert(presented.swapchainGeneration == 13U);

    // Completion is idempotent: once a native outcome exists, a later cleanup
    // path cannot rewrite it as aborted.
    presented.abort(99U, 99U, 99U);
    assert(presented.settled());
    assert(presented.submissionSerial == 123U);
    assert(presented.deviceGeneration == 5U);

    return 0;
}
