// Link the real strict producer without creating an OpenCL/Vulkan context.
#include <epi/pipeline/canonical_feedback_producer.hpp>
#include <epi/mode/visual_mode.hpp>
#include <cassert>
#include <limits>

int main() {
    epi::CanonicalFeedbackProducer::Config config{};
    config.width = 0; // invalid configuration must fail before device discovery
    epi::CanonicalFeedbackProducer producer(config);
    assert(!producer.initialize() && !producer.ready());
    assert(!producer.diagnostic().empty());
    assert(producer.clear_external_presentation_target_after_native_retirement(0));
    assert(!producer.clear_external_presentation_target_after_native_retirement(3));
    epi::FeedbackExternalSlotOwnership<3> ownership;
    epi::FeedbackExternalSubmissionRequest request{};
    request.allocationGeneration = 9;
    request.fieldGeneration = 1007;
    request.resetEpoch = 77;
    request.ticket.generation = request.fieldGeneration;
    assert(ownership.releaseFromVulkan(0, &request.ticket.epoch, request.fieldGeneration));
    assert(!producer.submit_external_feedback(request, ownership).submitted());
    assert(ownership.state(0) == epi::FeedbackExternalSlotState::VulkanReleased);
    epi::VisualMode mode{};
    assert(!producer.produce_result(mode, 0.0f, 0, 77).mathematicsAccepted);
    assert(!producer.produce_result(mode, std::numeric_limits<float>::quiet_NaN(), 1007, 77).mathematicsAccepted);
    assert(!producer.ready());
}
