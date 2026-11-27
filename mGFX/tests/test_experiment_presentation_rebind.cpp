#include "ExperimentPresentationRebind.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)

namespace {
struct Engine {};
enum class Attempt { Succeed, Reject, ThrowStandard, ThrowUnknown };
enum class Event { Namespace, Attach, Detach };

struct Host {
    Attempt attempt = Attempt::Succeed;
    std::uint64_t deviceGeneration = 1U;
    std::uint64_t acceptedScientificStep = 73U;
    bool nativeResource = false;
    std::array<Event, 3> events{};
    std::size_t eventCount = 0U;

    void record(Event event) noexcept {
        CHECK(eventCount < events.size());
        events[eventCount++] = event;
    }
    bool saw(std::initializer_list<Event> expected) const noexcept {
        return eventCount == expected.size()
            && std::equal(expected.begin(), expected.end(), events.begin());
    }

    void setPresentationDeviceGeneration(std::uint64_t generation) noexcept {
        deviceGeneration = generation;
        record(Event::Namespace);
    }
    bool rebindPresentationDevice(Engine&) {
        record(Event::Attach);
        // Allocation before failure is deliberate: return false alone cannot
        // prove that the surviving producer has shed its native device owners.
        nativeResource = true;
        switch (attempt) {
        case Attempt::Succeed: return true;
        case Attempt::Reject: return false;
        case Attempt::ThrowStandard: throw std::runtime_error("partial attachment");
        case Attempt::ThrowUnknown: throw 17;
        }
        std::abort();
    }
    void detachPresentationDevice() noexcept {
        record(Event::Detach);
        nativeResource = false;
    }
};
} // namespace

int main() {
    using epi_sculpt::tryRebindExperimentPresentation;
    Engine engine;
    Host invalid;
    invalid.nativeResource = true;
    CHECK(!tryRebindExperimentPresentation(invalid, engine, 0U));
    CHECK(invalid.eventCount == 0U && invalid.nativeResource);
    CHECK(invalid.deviceGeneration == 1U);

    Host success;
    CHECK(tryRebindExperimentPresentation(success, engine, 2U));
    CHECK(success.nativeResource && success.deviceGeneration == 2U);
    CHECK(success.saw({Event::Namespace, Event::Attach}));

    for (const auto failure : std::array{
             Attempt::Reject, Attempt::ThrowStandard, Attempt::ThrowUnknown}) {
        Host host;
        host.attempt = failure;
        CHECK(!tryRebindExperimentPresentation(host, engine, 3U));
        CHECK(!host.nativeResource && host.acceptedScientificStep == 73U);
        CHECK(host.saw({Event::Namespace, Event::Attach, Event::Detach}));
        // Retry from the clean detached state; native failure is no math reset.
        host.eventCount = 0U;
        host.attempt = Attempt::Succeed;
        CHECK(tryRebindExperimentPresentation(host, engine, 4U));
        CHECK(host.nativeResource && host.deviceGeneration == 4U);
        CHECK(host.acceptedScientificStep == 73U);
        CHECK(host.saw({Event::Namespace, Event::Attach}));
    }

    // A failed optional companion must not retire the primary attachment.
    Host companion;
    companion.attempt = Attempt::ThrowUnknown;
    CHECK(!tryRebindExperimentPresentation(companion, engine, 2U));
    CHECK(!companion.nativeResource && success.nativeResource);
    CHECK(success.acceptedScientificStep == 73U);
    std::cout << "Experiment presentation rebind failure/retry checks passed\n";
}
