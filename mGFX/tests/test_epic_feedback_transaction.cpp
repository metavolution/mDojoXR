#include <epi/presentation/vulkan_feedback_external_transport.hpp>
#include "mgfx/vk/Context.h"
#include <cassert>
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <stdexcept>
#include <type_traits>

extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(
    VkPhysicalDevice, VkPhysicalDeviceProperties2* properties) {
    auto* ids = static_cast<VkPhysicalDeviceIDProperties*>(properties->pNext);
    ids->deviceUUID[0] = 7;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(
    VkPhysicalDevice, VkFormat, VkFormatProperties* properties) {
    properties->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
        | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
}

namespace {
using namespace epi;
using Transport = presentation::VulkanFeedbackExternalTransport;
Transport::Config config() { return {13, 7, FeedbackFieldFormat::Rgba16Linear, 9}; }
void resetExports() {
    feedback_fixture::exportCalls = feedback_fixture::failExport = 0;
    feedback_fixture::throwExport = false;
    feedback_fixture::exports.clear();
}
void allExportsClosed() {
    for (int fd : feedback_fixture::exports) {
        errno = 0;
        assert(::fcntl(fd, F_GETFD) == -1 && errno == EBADF);
    }
}
FeedbackFieldDelivery delivery(std::uint64_t generation,
    FeedbackFieldExternalLease lease) {
    FeedbackFieldDelivery field{};
    field.descriptor.width = 13;
    field.descriptor.height = 7;
    field.descriptor.generation = generation;
    field.descriptor.resetEpoch = 77;
    field.descriptor.format = FeedbackFieldFormat::Rgba16Linear;
    field.descriptor.sourceStateId = "fixture";
    field.transport = FeedbackFieldTransport::ExternalMemory;
    field.externalLease = lease;
    return field;
}
void exportContract(mgfx::vk::Context& context) {
    Transport transport(context, config());
    assert(feedback_fixture::usages.back() ==
        (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    resetExports();
    assert(!transport.export_producer_import(3));
    assert(feedback_fixture::exportCalls == 0);
    {
        auto exported = transport.export_producer_import(1);
        assert(exported && exported->valid());
        assert(exported->texture.allocation_size > UINT32_MAX);
        ExternalTextureImportExpected expected{};
        expected.width = 13; expected.height = 7;
        expected.context_device.valid = true;
        expected.context_device.uuid[0] = 7;
        expected.allocation_identity = 9;
        expected.image_identity = exported->texture.image_identity;
        assert(validateExternalTextureImport(exported->texture, expected)
            == ExternalTextureValidationError::None);
        auto moved = std::move(*exported);
        assert(!exported->valid() && moved.valid());
        // A successful first import consumes its FD; subsequent failure must
        // close only the two still exported descriptors.
        ::close(moved.texture.fds.releaseMemory());
        moved.close_remaining();
        moved.close_remaining();
    }
    allExportsClosed();
    for (int failure : {1, 2, 3}) for (bool throws : {false, true}) {
        resetExports();
        feedback_fixture::failExport = failure;
        feedback_fixture::throwExport = throws;
        assert(!transport.export_producer_import(0));
        assert(feedback_fixture::exportCalls == failure);
        allExportsClosed();
    }
    resetExports();
}
// Execute the production native submission helper against the transport's
// actual owner. Native counters deliberately differ from host publication IDs.
auto acceptedWrite(const FeedbackExternalSubmissionRequest& host,
    FeedbackExternalSlotOwnership<3>& owner, int& operations, int failAt = 0) {
    auto native = host;
    native.fieldGeneration = 17;
    native.resetEpoch = 4;
    const FeedbackExternalSubmissionBinding binding{
        host.allocationGeneration, 17, 4, true, host.fieldGeneration};
    auto operation = [&] {
        ++operations;
        assert(owner.state(host.slotIndex) == FeedbackExternalSlotState::OpenClWriting);
        return operations != failAt;
    };
    return submitExternalFeedback(native, binding, owner,
        operation, operation,
        [&] { if (!operation()) throw std::runtime_error("copy failed"); },
        operation, operation, operation);
}
void successfulHandoff(mgfx::vk::Context& context) {
    Transport transport(context, config());
    FeedbackExternalSlotTicket ticket{};
    assert(transport.markVulkanReleaseSubmitted(1, 1007, &ticket));
    assert(transport.health().vulkanReleased == 1);
    assert(transport.health().openClWriting == 0);
    assert(!transport.markOpenClWriteComplete(1, ticket));
    int calls = 0;
    auto submit = [&](const auto& request, auto& owner) {
        assert(request.fieldGeneration == 1007 && request.resetEpoch == 77);
        assert(request.allocationGeneration == 9 && request.slotIndex == 1);
        return acceptedWrite(request, owner, calls);
    };
    auto stale = ticket; ++stale.epoch;
    assert(!transport.submitOpenClWrite(1, 1007, 77, stale, submit));
    assert(calls == 0 && transport.health().vulkanReleased == 1);
    auto lease = transport.submitOpenClWrite(1, 1007, 77, ticket, submit);
    assert(lease && calls == 6);
    assert(lease->allocationGeneration == 9 && lease->readySerial == ticket.epoch);
    assert(!transport.submitOpenClWrite(1, 1007, 77, ticket, submit));
    assert(calls == 6 && !transport.health().quarantinedNativeWork);
    auto field = delivery(1007, *lease);
    assert(transport.probeVulkanRead(field) == Transport::VulkanReadState::Ready);
    assert(!transport.descriptorFor(field));
    assert(transport.beginVulkanRead(field) == Transport::VulkanReadState::Ready);
    assert(transport.beginVulkanRead(field) == Transport::VulkanReadState::Resident);
    assert(transport.descriptorFor(field)->imageLayout == VK_IMAGE_LAYOUT_GENERAL);
    ++field.externalLease->allocationGeneration;
    assert(!transport.descriptorFor(field));
    assert(transport.markVulkanReleaseSubmitted(1, 1008, &ticket));
    assert(transport.quarantine(1, ticket)); // cancellation before CL acquire
    assert(transport.slotUnavailable(1));
    assert(!transport.readyForRebuild());
    assert(!transport.findWritableSlot());
}
void failedHandoffs(mgfx::vk::Context& context) {
    for (int phase = 1; phase <= 6; ++phase) {
        Transport transport(context, config());
        FeedbackExternalSlotTicket ticket{};
        assert(transport.markVulkanReleaseSubmitted(0, 1007, &ticket));
        int calls = 0;
        assert(!transport.submitOpenClWrite(0, 1007, 77, ticket,
            [&](const auto& request, auto& owner) {
                return acceptedWrite(request, owner, calls, phase);
            }));
        assert(calls == phase);
        assert(transport.health().quarantinedNativeWork);
        assert(!transport.findWritableSlot() && !transport.readyForRebuild());
    }
    for (bool throws : {false, true}) {
        Transport transport(context, config());
        FeedbackExternalSlotTicket ticket{};
        assert(transport.markVulkanReleaseSubmitted(0, 1007, &ticket));
        assert(!transport.submitOpenClWrite(0, 1007, 77, ticket,
            [&](const auto& request, auto&) -> FeedbackExternalSubmissionResult {
                if (throws) throw std::runtime_error("before CL enqueue");
                // A return value without actual owner transitions is no proof.
                FeedbackExternalSubmissionResult result{request};
                result.status = FeedbackExternalSubmissionStatus::Submitted;
                return result;
            }));
        assert(transport.slotUnavailable(0));
        assert(!transport.findWritableSlot() && !transport.readyForRebuild());
    }
}
}
int main() {
    static_assert(!std::is_copy_constructible_v<Transport::ProducerImport>);
    int descriptors[2];
    assert(::pipe(descriptors) == 0);
    feedback_fixture::anchor = descriptors[0];
    mgfx::vk::Context context;
    exportContract(context);
    successfulHandoff(context);
    failedHandoffs(context);
    auto unsupported = config();
    unsupported.fieldFormat = FeedbackFieldFormat::Rgba32Linear;
    bool refused = false;
    try { Transport invalid(context, unsupported); }
    catch (const std::invalid_argument&) { refused = true; }
    assert(refused && feedback_fixture::liveImages == 0);
    ::close(descriptors[0]); ::close(descriptors[1]);
    std::cout << "PASS actual transport export, shared transaction, identity and failure contracts\n";
}
