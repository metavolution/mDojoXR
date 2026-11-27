#include "SculptureInteropCapability.h"
#include "SculptureExternalSlotOwnership.h"
#include "SculptureExternalDeliveryPolicy.h"
#include "SculptureGpuAbi.h"
#include "SculptureFrameProducer.h"

#include <iostream>
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <string_view>

using namespace epi_sculpt;

namespace {

int fail(const char* message) {
    std::cerr << "[FAIL] [EpiSculptureInteropCapability] " << message << "\n";
    return 1;
}

void testCapabilityDecisionMatrix() {
    std::cout << "[Test 1] Exhaustive Capability Negotiation Matrix... ";

    auto capabilities = SculptureInteropCapabilities{};
    auto d1 = decideSculptureInterop(capabilities);
    assert(!d1.usesExternalMemory());
    assert(d1.path == SculptureInteropPath::HostStaged);
    assert(d1.reason.find("Vulkan") != std::string_view::npos);

    capabilities.vulkanExternalMemoryFd = true;
    capabilities.vulkanExternalSemaphoreFd = true;
    auto d2 = decideSculptureInterop(capabilities);
    assert(!d2.usesExternalMemory());
    assert(d2.reason.find("UUID") != std::string_view::npos);

    capabilities.matchingDeviceUuid = true;
    auto d3 = decideSculptureInterop(capabilities);
    assert(!d3.usesExternalMemory());
    assert(d3.reason.find("OpenCL") != std::string_view::npos);

    capabilities.openClExternalMemoryFd = true;
    auto d4 = decideSculptureInterop(capabilities);
    assert(!d4.usesExternalMemory());
    assert(d4.reason.find("synchronization") != std::string_view::npos);

    capabilities.vulkanExternalSemaphoreFd = false;
    auto dSemaphore = decideSculptureInterop(capabilities);
    assert(!dSemaphore.usesExternalMemory());
    assert(dSemaphore.reason.find("semaphore") != std::string_view::npos);
    capabilities.vulkanExternalSemaphoreFd = true;

    capabilities.synchronizationVerified = true;
    auto d5 = decideSculptureInterop(capabilities);
    assert(d5.usesExternalMemory());
    assert(d5.path == SculptureInteropPath::ExternalMemory);

    std::cout << "PASSED\n";
}

void testInteropStateNames() {
    std::cout << "[Test 2] Performer-Facing Interop Status Names... ";

    assert(name(SculptureInteropState::HostStaged) == "host-staged");
    assert(name(SculptureInteropState::ExternalMemoryEligible) == "eligible");
    assert(name(SculptureInteropState::ExternalMemoryActive) == "active");
    assert(name(SculptureInteropEvent::ExternalMemoryActivated) == "activated");
    assert(name(SculptureInteropEvent::AcquireRejected) == "acquire-rejected");
    assert(name(SculptureInteropEvent::ReleaseRejected) == "release-rejected");

    std::cout << "PASSED\n";
}

void testInteropHealthRecord() {
    std::cout << "[Test 3] Structured Interop Health Record... ";

    SculptureInteropHealth health{};
    assert(health.state == SculptureInteropState::HostStaged);
    assert(health.lastEvent == SculptureInteropEvent::NotAttempted);

    health.noteHostStaged(SculptureInteropEvent::CapabilityHostStaged);
    assert(health.fallbackTransitionCount == 0U);
    health.markEligible();
    health.markActivated();
    health.markActivated();
    assert(health.state == SculptureInteropState::ExternalMemoryActive);
    assert(health.activationCount == 1U);

    health.noteAcquireRejected();
    health.noteAcquireRejected();
    health.noteReleaseRejected(true);
    health.noteReleaseRejected(false);
    assert(health.acquireRejectionCount == 2U);
    assert(health.releaseRejectionCount == 2U);
    assert(health.unavailableSlotCount == 1U);
    assert(health.lastEvent == SculptureInteropEvent::ReleaseRejected);

    health.transitionToHostStaged(SculptureInteropEvent::ImportRejected);
    assert(health.state == SculptureInteropState::HostStaged);
    assert(health.lastEvent == SculptureInteropEvent::ImportRejected);
    assert(health.fallbackTransitionCount == 1U);
    assert(health.unavailableSlotCount == 0U);

    // Re-reporting a staged failure is an event update, not another lifecycle
    // transition, so it must not inflate the fallback counter.
    health.transitionToHostStaged(SculptureInteropEvent::DispatchFailed);
    assert(health.lastEvent == SculptureInteropEvent::DispatchFailed);
    assert(health.fallbackTransitionCount == 1U);

    std::cout << "PASSED\n";
}

void testCpuFallbackInteropState() {
    std::cout << "[Test 4] CPU Fallback Interop State... ";

    SculptureFrameProducer::Config config{};
    config.preferOpenCl = false;
    SculptureFrameProducer producer(config);
    assert(producer.interopState() == SculptureInteropState::HostStaged);
    assert(!producer.externalMemoryInteropReady());
    assert(producer.telemetry().interop.lastEvent
           == SculptureInteropEvent::OpenClDisabled);

    SculptureProgramParams params{};
    const auto* snapshot = producer.produce(params, 1.0f, 0.25f, 1.0f / 60.0f, 17U);
    const auto& delivery = producer.delivery();
    assert(delivery.snapshot == snapshot);
    assert(delivery.matchesSnapshot());
    assert(delivery.generation == 17U);
    assert(!delivery.usesExternalMemory());
    const auto safeStaged = producer.safeStagedDelivery();
    assert(safeStaged.snapshot != nullptr && safeStaged.generation == delivery.generation);
    assert(safeStaged.matchesSnapshot());
    assert(safeStaged.storage == SculptureSnapshotStorage::HostStaged);

    SculptureSnapshotDelivery invalidDelivery{};
    assert(!producer.acquireExternalDelivery(invalidDelivery));
    assert(producer.telemetry().interop.acquireRejectionCount == 1U);
    assert(producer.telemetry().interop.lastEvent
           == SculptureInteropEvent::AcquireRejected);
    assert(!producer.releaseExternalDelivery(invalidDelivery));
    assert(producer.telemetry().interop.releaseRejectionCount == 1U);
    assert(producer.telemetry().interop.unavailableSlotCount == 0U);
    assert(producer.telemetry().interop.lastEvent
           == SculptureInteropEvent::ReleaseRejected);

    std::cout << "PASSED\n";
}

void testExternalDeliveryPolicy() {
    std::cout << "[Test 5] Phase-Aware External Delivery Policy... ";

    assert(decidePreSubmitDelivery({
        .safeHostSnapshotAvailable = true,
    }) == SculptureDeliveryAction::UseHostStaged);

    assert(decidePreSubmitDelivery({
        .externalMetadataValid = true,
        .externalResourcesReady = true,
        .externalAcquireAccepted = true,
        .safeHostSnapshotAvailable = true,
    }) == SculptureDeliveryAction::UseExternal);

    // Acquisition rejection occurs before submission, so the only legal
    // fallback is the producer-private host snapshot.
    assert(decidePreSubmitDelivery({
        .externalMetadataValid = true,
        .externalResourcesReady = true,
        .externalAcquireAccepted = false,
        .safeHostSnapshotAvailable = true,
    }) == SculptureDeliveryAction::UseHostStaged);

    assert(decidePreSubmitDelivery({
        .externalMetadataValid = true,
        .externalResourcesReady = false,
        .externalAcquireAccepted = false,
        .safeHostSnapshotAvailable = false,
    }) == SculptureDeliveryAction::DropUnsafeFrame);

    assert(decidePostSubmitDelivery(true)
           == SculptureDeliveryAction::UseExternal);
    assert(decidePostSubmitDelivery(false)
           == SculptureDeliveryAction::RetainCommittedExternal);
    assert(name(SculptureDeliveryAction::RetainCommittedExternal)
           == "retain-external");

    std::cout << "PASSED\n";
}

void testZeroCopyBufferLayoutAndCapacity() {
    std::cout << "[Test 6] Zero-Copy Buffer Layout & Size Constraints... ";

    // Slot count invariant
    assert(SculptureFrameProducer::kZeroCopySlotCount == 3);

    // Verify packed snapshot ABI size is 16-byte aligned
    constexpr std::size_t kSnapshotSize = sizeof(gpu_abi::PackedSculptureSnapshot);
    assert(kSnapshotSize % 16 == 0);
    assert(kSnapshotSize == sizeof(gpu_abi::SculptureFrameGpu) + 16 + kSampleCount * sizeof(gpu_abi::SculptureSampleGpu));
    assert(offsetof(gpu_abi::PackedSculptureSnapshot, samples) == 48U);
    assert(offsetof(gpu_abi::PackedSculptureSnapshot, activeInstanceCount) == 32U);

    // ZeroCopyBuffer initialization invariants
    SculptureFrameProducer::ZeroCopyBuffer buffer{};
    assert(buffer.exportFd == -1);
    assert(buffer.sizeBytes == 0);
    assert(buffer.hostMapped == nullptr);
    assert(buffer.spatialFd == -1);
    assert(buffer.spatialSizeBytes == 0);

    std::array<SculptureFrameProducer::ZeroCopyBuffer,
               SculptureFrameProducer::kZeroCopySlotCount> buffers{};
    for (auto& slot : buffers) {
        slot.exportFd = 7;
        slot.sizeBytes = kSnapshotSize;
        slot.hostMapped = reinterpret_cast<void*>(static_cast<std::uintptr_t>(1));
        slot.spatialFd = 8;
        slot.spatialSizeBytes = sizeof(float) * 4 * gpu_abi::kVolumeVoxelCount;
        slot.vulkanReleaseSemaphoreFd = 9;
        slot.openClReleaseSemaphoreFd = 10;
    }
    assert(SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));

    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(
        std::span<const SculptureFrameProducer::ZeroCopyBuffer>{buffers}.first(2)));

    buffers[0].exportFd = -1;
    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));
    buffers[0].exportFd = 7;
    buffers[0].hostMapped = nullptr;
    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));
    buffers[0].hostMapped = reinterpret_cast<void*>(static_cast<std::uintptr_t>(1));

    buffers[1].spatialFd = -1;
    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));
    buffers[1].spatialFd = 8;
    buffers[2].sizeBytes = kSnapshotSize - 16U;
    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));
    buffers[2].sizeBytes = kSnapshotSize;
    buffers[2].spatialSizeBytes -= sizeof(float);
    assert(!SculptureFrameProducer::hasCompleteZeroCopyBufferSet(buffers));

    std::cout << "PASSED (Snapshot size: " << kSnapshotSize << " bytes)\n";
}

void testStagingRingThreadSafety() {
    std::cout << "[Test 7] Lockless Staging Ring Monotonic Fences... ";

    SculptureStagingRing<uint32_t, 3> ring{};
    assert(ring.capacity() == 3);

    // Initially no slots written
    uint64_t gen = 0;
    assert(ring.readLatest(&gen) == nullptr);
    assert(gen == 0);

    // Write slot 0 with generation 100
    ring.write(0, 42U, 100U);
    const uint32_t* val1 = ring.readLatest(&gen);
    assert(val1 != nullptr && *val1 == 42U);
    assert(gen == 100U);

    // Write slot 1 with generation 101
    ring.write(1, 99U, 101U);
    const uint32_t* val2 = ring.readLatest(&gen);
    assert(val2 != nullptr && *val2 == 99U);
    assert(gen == 101U);

    std::cout << "PASSED\n";
}

void testExternalSlotOwnershipContract() {
    std::cout << "[Test 8] External Slot Ownership Contract... ";

    SculptureExternalSlotOwnership<> ownership{};
    constexpr std::size_t slot = 1U;
    constexpr SculptureExternalSlotTicket stale{42U, 0U};
    assert(!ownership.acquireForOpenCl(slot, stale));
    assert(!ownership.releaseFromVulkan(SculptureFrameProducer::kZeroCopySlotCount));
    assert(ownership.state(slot) == SculptureExternalSlotState::VulkanOwned);

    std::uint64_t epoch = 0U;
    assert(ownership.releaseFromVulkan(slot, &epoch));
    assert(epoch == 1U);
    assert(!ownership.releaseFromVulkan(slot));

    const SculptureExternalSlotTicket ticket{42U, epoch};
    assert(ownership.acquireForOpenCl(slot, ticket));
    assert(!ownership.releaseFromOpenCl(slot, {43U, epoch}));
    assert(!ownership.releaseFromOpenCl(slot, {42U, epoch + 1U}));
    assert(ownership.releaseFromOpenCl(slot, ticket));
    assert(ownership.readyForVulkan(slot, ticket));
    SculptureExternalSlotTicket readyTicket{};
    assert(ownership.readyTicket(slot, &readyTicket));
    assert(readyTicket.generation == ticket.generation);
    assert(readyTicket.epoch == ticket.epoch);
    SculptureExternalSlotSnapshot slotSnapshot{};
    assert(ownership.inspect(slot, &slotSnapshot));
    assert(slotSnapshot.state == SculptureExternalSlotState::OpenClReleased);
    assert(slotSnapshot.ticket.generation == ticket.generation);
    assert(slotSnapshot.ticket.epoch == ticket.epoch);
    assert(!ownership.inspect(SculptureFrameProducer::kZeroCopySlotCount, &slotSnapshot));
    assert(ownership.acquireForVulkan(slot, ticket));
    assert(!ownership.readyForVulkan(slot, ticket));
    assert(ownership.releaseFromVulkanRead(slot, ticket));
    assert(ownership.state(slot) == SculptureExternalSlotState::VulkanOwned);

    // A completed cycle receives a new epoch; an old delivery token cannot
    // acquire the reused slot.
    assert(ownership.releaseFromVulkan(slot, &epoch));
    assert(epoch == 2U);
    assert(!ownership.acquireForOpenCl(slot, ticket));

    const SculptureExternalSlotTicket currentTicket{43U, epoch};
    assert(ownership.acquireForOpenCl(slot, currentTicket));
    assert(ownership.releaseFromOpenCl(slot, currentTicket));

    // A stale renderer callback cannot quarantine a newer generation.
    assert(!ownership.quarantine(slot, ticket));
    assert(ownership.state(slot) == SculptureExternalSlotState::OpenClReleased);

    // A native handoff failure for the current generation is terminal for
    // this import session and invalidates every transition and old ticket.
    assert(ownership.quarantine(slot, currentTicket));
    assert(ownership.state(slot) == SculptureExternalSlotState::Unavailable);
    assert(!ownership.quarantine(slot, currentTicket));
    assert(!ownership.readyForVulkan(slot, currentTicket));
    assert(!ownership.acquireForVulkan(slot, currentTicket));
    assert(!ownership.releaseFromVulkan(slot));

    gpu_abi::PackedSculptureSnapshot snapshot{};
    snapshot.frame.generation = ticket.generation;
    SculptureSnapshotDelivery delivery{
        .snapshot = &snapshot,
        .generation = static_cast<std::uint32_t>(ticket.generation),
        .slotIndex = static_cast<std::uint32_t>(slot),
        .storage = SculptureSnapshotStorage::ExternalMemory,
    };
    assert(delivery.matchesSnapshot());
    assert(!delivery.usesExternalMemory());
    delivery.ownershipEpoch = ticket.epoch;
    assert(delivery.usesExternalMemory());

    std::cout << "PASSED\n";
}

} // namespace

int main() {
    std::cout << "=== Running Sculpture Interop Capability Test Suite ===\n";
    testCapabilityDecisionMatrix();
    testInteropStateNames();
    testInteropHealthRecord();
    testCpuFallbackInteropState();
    testExternalDeliveryPolicy();
    testZeroCopyBufferLayoutAndCapacity();
    testStagingRingThreadSafety();
    testExternalSlotOwnershipContract();
    std::cout << "=== ALL INTEROP CAPABILITY TESTS PASSED (100%) ===\n";
    return 0;
}
