#include "SculptureCanonicalReleaseAdmission.h"
#include "SculptureProducerCadence.h"
#include "SculptureProductionControlPlane.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <stdexcept>
#include <string_view>
#include <vector>

using epi_sculpt::CanonicalReleaseAdmission;
using epi_sculpt::SculptureProducerCadence;
using epi_sculpt::admitCanonicalReleasedWork;

static void test_settlement(bool accepted, epi_sculpt::CanonicalPublicationResult publication) {
    using namespace epi_sculpt;
    using Events = std::vector<std::string_view>;
    Events events;
    SculptureProducerCadence<int> cadence;
    auto proposal = cadence.prepare(0.0f, 0);
    SculptureProductionControlPlane control;
    SculptureProductionScheduleSet schedules;
    const auto* schedule = control.record(schedules, {
        .route = SculptureProductionRoute::CanonicalFeedback,
        .frameSequence = 1U,
        .timing = makeProductionTiming(proposal),
        .generationIntent = 7U,
    });
    assert(schedule != nullptr);
    const auto sequence = schedule->scheduleSequence;
    std::uint64_t generation = 0U;
    settleCanonicalProduction(accepted,
        [&] {
            events.push_back("quarantine");
            cadence.defer(proposal);
            assert(control.defer(sequence, SculptureProductionDeferralReason::ProducerRejected));
            events.push_back("defer");
            events.push_back("disable");
        },
        [&] {
            events.push_back("commit");
            generation = 7U;
            cadence.commit(proposal);
            assert(control.accept(sequence, generation));
        },
        [&] {
            events.push_back("publish");
            if (publication == CanonicalPublicationResult::Published) {
                assert(control.publish(SculptureProductionRoute::CanonicalFeedback,
                    {.generation = generation}));
            }
            return publication;
        },
        [&](CanonicalPublicationResult result) {
            assert(result == publication);
            events.push_back("quarantine");
            assert(control.rejectPublication(sequence));
            events.push_back("reject");
            events.push_back("disable");
        });
    const auto* receipt = control.find(sequence);
    assert(receipt != nullptr);
    if (!accepted) {
        assert((events == Events{"quarantine", "defer", "disable"}));
        assert(generation == 0U && cadence.telemetry().totalDispatches == 0U);
        assert(receipt->attempt == SculptureProductionAttemptOutcome::Deferred);
    } else if (publication == CanonicalPublicationResult::Published) {
        assert((events == Events{"commit", "publish"}));
        assert(generation == 7U && cadence.telemetry().totalDispatches == 1U);
        assert(receipt->accepted() && receipt->published());
    } else {
        assert((events == Events{"commit", "publish", "quarantine", "reject", "disable"}));
        assert(generation == 7U && cadence.telemetry().totalDispatches == 1U);
        assert(receipt->accepted());
        assert(receipt->publicationOutcome == SculptureProductionPublicationOutcome::Rejected);
    }
}

static void test_publication_exception() {
    using namespace epi_sculpt;
    for (bool standardException : {false, true}) {
        SculptureProducerCadence<int> cadence;
        const auto proposal = cadence.prepare(0.0f, 0);
        SculptureProductionControlPlane control;
        SculptureProductionScheduleSet schedules;
        const auto* schedule = control.record(schedules, {
            .route = SculptureProductionRoute::CanonicalFeedback,
            .frameSequence = 1U, .timing = makeProductionTiming(proposal),
            .generationIntent = 7U,
        });
        assert(schedule);
        const auto sequence = schedule->scheduleSequence;
        unsigned commits = 0U, rejections = 0U;
        bool propagated = false;
        try {
            settleCanonicalProduction(true,
                [] { assert(false); },
                [&] {
                    ++commits;
                    cadence.commit(proposal);
                    assert(control.accept(sequence, 7U));
                },
                [&]() -> CanonicalPublicationResult {
                    if (standardException) throw std::runtime_error("publication failure");
                    throw 17;
                },
                [&](CanonicalPublicationResult result) noexcept {
                    assert(commits == 1U && result == CanonicalPublicationResult::Rejected);
                    ++rejections;
                    assert(control.rejectPublication(sequence));
                });
        } catch (const std::runtime_error& error) {
            propagated = standardException && std::string_view(error.what()) == "publication failure";
        } catch (int value) {
            propagated = !standardException && value == 17;
        }
        assert(propagated && commits == 1U && rejections == 1U);
        assert(cadence.telemetry().totalDispatches == 1U);
        const auto* receipt = control.find(sequence);
        assert(receipt && receipt->accepted() && !receipt->published());
        assert(receipt->publicationOutcome == SculptureProductionPublicationOutcome::Rejected);
    }
}

int main() {
    using Event = std::string_view;
    using Events = std::vector<Event>;
    SculptureProducerCadence<int> cadence;
    auto proposal = cadence.prepare(0.0f, 0);
    bool releaseAccepted = false;
    Events events;
    auto admit = [&] {
        return admitCanonicalReleasedWork(
            [&] { events.push_back("release"); return releaseAccepted; },
            [&] { events.push_back("preflight"); return cadence.canCommit(proposal); },
            [&] { events.push_back("quarantine"); },
            [&] { events.push_back("defer"); cadence.defer(proposal); },
            [&] { events.push_back("disable"); });
    };

    assert(admit() == CanonicalReleaseAdmission::ReleaseRejected);
    assert((events == Events{"release"}));
    assert(cadence.telemetry().totalDispatches == 0);
    assert(cadence.canCommit(proposal));

    events.clear();
    releaseAccepted = true;
    cadence.setPaused(true); // supersedes the pending proposal before callback
    assert(admit() == CanonicalReleaseAdmission::Stale);
    assert((events == Events{"release", "preflight", "quarantine", "defer", "disable"}));
    assert(cadence.telemetry().totalDispatches == 0);
    assert(cadence.telemetry().deferredDispatches == 1);

    events.clear();
    proposal = cadence.prepare(0.1f, 0);
    assert(admit() == CanonicalReleaseAdmission::Ready);
    assert((events == Events{"release", "preflight"}));
    assert(cadence.canCommit(proposal));
    cadence.commit(proposal); // only the producer's acceptance authorizes this
    assert(cadence.telemetry().totalDispatches == 1);
    assert(!cadence.canCommit(proposal));
    test_settlement(false, epi_sculpt::CanonicalPublicationResult::MissingDelivery);
    test_settlement(true, epi_sculpt::CanonicalPublicationResult::MissingDelivery);
    test_settlement(true, epi_sculpt::CanonicalPublicationResult::Rejected);
    test_settlement(true, epi_sculpt::CanonicalPublicationResult::Published);
    test_publication_exception();
}
