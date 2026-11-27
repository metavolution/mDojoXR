// Production session methods with controlled device-facing edges. The real
// request packing/validation and observer contract run without a GPU.
#include "ImplicitFrameRequest.h"
#include "ImplicitProductionAttempt.h"
#include "ImplicitSubmissionResult.h"

#include <cassert>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

struct VkExtent2D { std::uint32_t width; std::uint32_t height; };
namespace mgfx {
struct Vec3 { float x, y, z; };
struct Camera {
    Vec3 eye{0.0f, 0.0f, 5.0f};
    Vec3 target{0.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    float fovYRad = 1.0f;
};
struct Swapchain { VkExtent2D extent() const { return {32U, 18U}; } };
struct Engine { Swapchain swapchain() const { return {}; } };
}

namespace epi_sculpt {
struct ImplicitExternalColorSlot {
    static constexpr std::uint32_t kInvalidSlot = std::numeric_limits<std::uint32_t>::max();
};
struct ImplicitFrameIdentity {
    std::uint32_t generation = 0U;
    std::uint32_t slotIndex = ImplicitExternalColorSlot::kInvalidSlot;
    std::uint64_t allocationGeneration = 0U;
    bool externalMemory = false;
    bool valid() const noexcept { return generation != 0U; }
};
struct ImplicitExternalFrameView {
    std::uint32_t generation = 0U;
    std::uint32_t slotIndex = ImplicitExternalColorSlot::kInvalidSlot;
    std::uint64_t allocationGeneration = 0U;
    bool valid() const noexcept { return generation != 0U; }
};
struct FakeProducer {
    struct Telemetry { std::uint32_t deliveredGeneration = 0U; } telemetry_;
    ImplicitExternalFrameView external{};
    std::string message = "controlled producer failure";
    std::uint32_t completeOnPoll = 0U;
    std::uint32_t completeOnSubmit = 0U;
    unsigned polls = 0U;
    unsigned submissions = 0U;
    bool pollSuccess = true;
    ImplicitSubmissionResult submitResult = ImplicitSubmissionResult::Submitted;
    bool pollCompleted() {
        ++polls;
        if (completeOnPoll) telemetry_.deliveredGeneration = completeOnPoll;
        return pollSuccess;
    }
    ImplicitSubmissionResult submitRequest(const ImplicitFrameRequest&) {
        ++submissions;
        // Models a prior completion in the producer's submit-time poll.
        if (completeOnSubmit) telemetry_.deliveredGeneration = completeOnSubmit;
        return submitResult;
    }
    bool hasValidOutput() const { return telemetry_.deliveredGeneration != 0U; }
    const Telemetry& telemetry() const { return telemetry_; }
    ImplicitExternalFrameView externalFrameView() const { return external; }
    const std::string& diagnostic() const { return message; }
    std::uint32_t width() const { return 32U; }
    std::uint32_t height() const { return 18U; }
};
struct Gate { bool halted = false; bool stopped() const { return halted; } };
class SculptureImplicitObservationSession {
public:
    ImplicitFrameIdentity implicitPublishedFrame() const noexcept;
    bool prepareImplicitObservation(const mgfx::Camera&, const SculptureProgramParams&,
        float, float, float, std::uint32_t, ImplicitFrameRequest&);
    void submitImplicitObservation(const ImplicitFrameRequest&, ImplicitProductionAttemptObserver);
    bool ensureImplicitExtent(VkExtent2D) { return extentReady; }
    mgfx::Engine engine_;
    std::unique_ptr<FakeProducer> implicitProducer_ = std::make_unique<FakeProducer>();
    bool implicitExternalTransport_ = false;
    Gate implicitRetirementGate_;
    bool extentReady = true;
    std::string implicitResizeDiagnostic_;
    std::uint64_t implicitProducerEpoch_ = 42U;
};
#include "implicit_session_methods.inc"
} // namespace epi_sculpt

using namespace epi_sculpt;
struct Observation {
    SculptureImplicitObservationSession* session;
    unsigned calls = 0U;
    ImplicitProductionAttemptReport report{};
    std::uint32_t publishedAtCallback = 0U;
    static void capture(void* context, std::uint64_t, const ImplicitProductionAttemptReport& report) noexcept {
        auto& state = *static_cast<Observation*>(context);
        ++state.calls;
        state.report = report;
        state.publishedAtCallback = state.session->implicitPublishedFrame().generation;
    }
    ImplicitProductionAttemptObserver observer() {
        return {.handler = &capture, .context = this, .token = 12U};
    }
};

int main() {
    const SculptureProgramParams params{};
    mgfx::Camera camera;
    SculptureImplicitObservationSession session;
    auto& producer = *session.implicitProducer_;
    ImplicitFrameRequest request{};

    // An old completion must remain observable even when the new camera is invalid.
    producer.completeOnPoll = 7U;
    camera.eye = camera.target;
    assert(!session.prepareImplicitObservation(camera, params, 1.0f, 0.0f, 0.01f, 8U, request));
    assert(producer.polls == 1U && producer.submissions == 0U);
    assert(session.implicitPublishedFrame().generation == 7U);
    assert(!session.implicitResizeDiagnostic_.empty());

    camera.eye = {0.0f, 0.0f, 5.0f};
    assert(session.prepareImplicitObservation(camera, params, 1.0f, 0.0f, 0.01f, 8U, request));
    assert(request.frame.generation == 8U && request.producerEpoch == 42U);
    producer.completeOnSubmit = 7U;
    for (const auto result : {ImplicitSubmissionResult::Submitted,
                              ImplicitSubmissionResult::Backpressure,
                              ImplicitSubmissionResult::Superseded,
                              ImplicitSubmissionResult::Failed}) {
        producer.submitResult = result;
        session.implicitResizeDiagnostic_ = "stale";
        Observation observation{.session = &session};
        session.submitImplicitObservation(request, observation.observer());
        assert(observation.calls == 1U && observation.report.generation == 8U);
        assert(observation.publishedAtCallback == 7U);
        const auto expected = result == ImplicitSubmissionResult::Submitted
            ? ImplicitProductionAttemptOutcome::Accepted
            : (result == ImplicitSubmissionResult::Backpressure
                ? ImplicitProductionAttemptOutcome::ProducerBackpressure
                : ImplicitProductionAttemptOutcome::ProducerRejected);
        assert(observation.report.outcome == expected);
        assert((result == ImplicitSubmissionResult::Submitted) == session.implicitResizeDiagnostic_.empty());
    }

    // Failed polling blocks preparation and preserves the producer diagnostic.
    producer.pollSuccess = false;
    assert(!session.prepareImplicitObservation(camera, params, 1.0f, 0.0f, 0.01f, 9U, request));
    assert(session.implicitResizeDiagnostic_ == producer.message);
    const auto previousPolls = producer.polls;
    assert(!session.prepareImplicitObservation(camera, params, 1.0f, 0.0f, 0.01f, 0U, request));
    assert(producer.polls == previousPolls);

    // Selection identity remains transport-qualified; no output is unknown.
    session.implicitExternalTransport_ = true;
    assert(!session.implicitPublishedFrame().valid());
    producer.external = {.generation = 10U, .slotIndex = 2U, .allocationGeneration = 4U};
    const auto external = session.implicitPublishedFrame();
    assert(external.valid() && external.externalMemory && external.slotIndex == 2U);
    assert(external.generation == 10U && external.allocationGeneration == 4U);
    session.implicitExternalTransport_ = false;
    session.implicitProducer_.reset();
    assert(!session.implicitPublishedFrame().valid());
    Observation missing{.session = &session};
    session.submitImplicitObservation(request, missing.observer());
    assert(missing.calls == 1U && missing.report.outcome == ImplicitProductionAttemptOutcome::ProducerRejected);
    assert(missing.publishedAtCallback == 0U);
}
