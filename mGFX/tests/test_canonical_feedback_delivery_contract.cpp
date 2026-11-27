// Host-only contract test for the camera-independent canonical-feedback path.
// It deliberately exercises control/data contracts only: no OpenCL dispatch,
// Vulkan device, or per-eye rendering is required.

#include "../../3dEpiSculpTMorph/EpiFeedbackFieldDelivery.h"
#include "../../3dEpiSculpTMorph/CanonicalFeedbackFrameSelection.h"
#include "../../3dEpiSculpTMorph/SculptureLearnMode.h"
#include "../../3dEpiSculpTMorph/SculptureProductionRoute.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

using epi_sculpt::EpiFeedbackFieldDelivery;
using epi_sculpt::EpiFeedbackFieldDeliveryRing;
using epi_sculpt::EpiFeedbackFieldExternalLease;
using epi_sculpt::EpiFeedbackFieldFormat;
using epi_sculpt::EpiFeedbackFieldTransport;
using epi_sculpt::RenderStrategy;
using epi_sculpt::SculpturePresentationOwnership;
using epi_sculpt::SculptureProductionRoute;

EpiFeedbackFieldDelivery externalDelivery(std::uint64_t generation,
                                          std::uint64_t resetEpoch,
                                          std::uint32_t slotIndex,
                                          std::uint64_t readySerial) {
    EpiFeedbackFieldDelivery delivery{};
    delivery.descriptor.generation = generation;
    delivery.descriptor.resetEpoch = resetEpoch;
    delivery.descriptor.width = 64U;
    delivery.descriptor.height = 32U;
    delivery.descriptor.format = EpiFeedbackFieldFormat::Rgba16Linear;
    delivery.transport = EpiFeedbackFieldTransport::ExternalMemory;
    delivery.externalLease = EpiFeedbackFieldExternalLease{
        .slotIndex = slotIndex,
        .allocationGeneration = 7U,
        .readySerial = readySerial,
    };
    return delivery;
}

EpiFeedbackFieldDelivery stagedDelivery(std::uint64_t generation,
                                        std::uint64_t resetEpoch) {
    EpiFeedbackFieldDelivery delivery{};
    delivery.descriptor.generation = generation;
    delivery.descriptor.resetEpoch = resetEpoch;
    delivery.descriptor.width = 2U;
    delivery.descriptor.height = 2U;
    delivery.transport = EpiFeedbackFieldTransport::HostStaged;
    delivery.hostLinearRgba.assign(16U, 1.0F);
    return delivery;
}

void test_delivery_is_a_single_shared_observation() {
    EpiFeedbackFieldDeliveryRing ring;
    assert(ring.publish(externalDelivery(41U, 3U, 1U, 12U)));

    // Both view requests must retain the same completed delivery; neither
    // receives an eye-specific feedback buffer or producer generation.
    const EpiFeedbackFieldDelivery* const leftEyeField = ring.latest();
    const EpiFeedbackFieldDelivery* const rightEyeField = ring.latest();
    assert(leftEyeField != nullptr);
    assert(leftEyeField == rightEyeField);
    assert(leftEyeField->isConsumable());
    assert(leftEyeField->descriptor.generation == 41U);
    assert(leftEyeField->descriptor.resetEpoch == 3U);
    assert(leftEyeField->externalLease);
    assert(leftEyeField->externalLease->slotIndex == 1U);
    assert(leftEyeField->externalLease->readySerial == 12U);

    // The delivery ring is monotonic within a reset epoch, so an old completed
    // field cannot replace what either view observes.
    assert(!ring.publish(externalDelivery(40U, 3U, 2U, 13U)));
    assert(ring.latest() == leftEyeField);
}

void test_frame_selection_seals_one_field_for_every_view() {
    EpiFeedbackFieldDeliveryRing ring;
    assert(ring.publish(externalDelivery(52U, 4U, 2U, 21U)));

    const auto selection = epi_sculpt::CanonicalFeedbackFrameSelection::capture(
        true, ring.latest());
    assert(selection.requested());
    assert(selection.ready());
    const EpiFeedbackFieldDelivery* const left = selection.fieldForView(0U);
    const EpiFeedbackFieldDelivery* const right = selection.fieldForView(1U);
    assert(left != nullptr);
    assert(left == right);
    assert(left->descriptor.generation == 52U);
    assert(left->descriptor.resetEpoch == 4U);
    assert(left->externalLease && left->externalLease->readySerial == 21U);

    const auto lineage = selection.lineage();
    assert(lineage);
    assert(lineage->generation == 52U);
    assert(lineage->resetEpoch == 4U);
    assert(lineage->width == 64U && lineage->height == 32U);
    assert(lineage->transport == EpiFeedbackFieldTransport::ExternalMemory);
    assert(lineage->externalLease && lineage->externalLease->slotIndex == 2U);

    // A missing or invalid field remains an explicit waiting state; selection
    // does not invent host-side feedback for either view.
    const auto unavailable = epi_sculpt::CanonicalFeedbackFrameSelection::capture(
        true, nullptr);
    assert(unavailable.requested());
    assert(!unavailable.ready());
    assert(unavailable.fieldForView(0U) == nullptr);
    assert(unavailable.fieldForView(1U) == nullptr);
    assert(!unavailable.lineage());
}

void test_frame_selection_rejects_disabled_and_malformed_candidates() {
    const auto valid = stagedDelivery(61U, 5U);
    const auto disabled = epi_sculpt::CanonicalFeedbackFrameSelection::capture(
        false, &valid);
    assert(!disabled.requested());
    assert(!disabled.ready());
    assert(disabled.fieldForView(0U) == nullptr);
    assert(disabled.fieldForView(1U) == nullptr);

    auto zeroGeneration = externalDelivery(0U, 5U, 0U, 1U);
    assert(!zeroGeneration.isConsumable());
    const auto zeroGenerationSelection =
        epi_sculpt::CanonicalFeedbackFrameSelection::capture(true, &zeroGeneration);
    assert(!zeroGenerationSelection.ready());

    auto invalidExtent = stagedDelivery(62U, 5U);
    invalidExtent.descriptor.width = 0U;
    assert(!invalidExtent.isConsumable());
    const auto invalidExtentSelection =
        epi_sculpt::CanonicalFeedbackFrameSelection::capture(true, &invalidExtent);
    assert(!invalidExtentSelection.ready());

    auto invalidLease = externalDelivery(63U, 5U, 0U, 0U);
    assert(!invalidLease.isConsumable());
    const auto invalidLeaseSelection =
        epi_sculpt::CanonicalFeedbackFrameSelection::capture(true, &invalidLease);
    assert(!invalidLeaseSelection.ready());
}

void test_delivery_rejects_incomplete_transport_payloads() {
    EpiFeedbackFieldDeliveryRing ring;

    auto missingLease = externalDelivery(1U, 1U, 0U, 1U);
    missingLease.externalLease.reset();
    assert(!missingLease.isConsumable());
    assert(!ring.publish(std::move(missingLease)));

    auto missingPixels = stagedDelivery(2U, 1U);
    missingPixels.hostLinearRgba.clear();
    assert(!missingPixels.isConsumable());
    assert(!ring.publish(std::move(missingPixels)));

    // A completed generation has exactly one owner. A host-staged payload
    // must not carry a native lease, and an external lease must not smuggle
    // a host copy across the OpenCL/Vulkan ownership boundary.
    auto mixedHostAndLease = stagedDelivery(3U, 1U);
    mixedHostAndLease.externalLease = EpiFeedbackFieldExternalLease{
        .slotIndex = 0U,
        .allocationGeneration = 7U,
        .readySerial = 3U,
    };
    assert(!mixedHostAndLease.isConsumable());
    assert(!ring.publish(std::move(mixedHostAndLease)));

    auto mixedExternalAndPixels = externalDelivery(4U, 1U, 0U, 4U);
    mixedExternalAndPixels.hostLinearRgba.assign(4U, 1.0F);
    assert(!mixedExternalAndPixels.isConsumable());
    assert(!ring.publish(std::move(mixedExternalAndPixels)));

    assert(ring.publish(stagedDelivery(5U, 1U)));
    assert(ring.latest());
    assert(ring.latest()->transport == EpiFeedbackFieldTransport::HostStaged);
}

void test_publication_preserves_the_producer_transport_lane() {
    EpiFeedbackFieldDeliveryRing ring;

    assert(!epi_sculpt::publishCanonicalFeedbackDelivery(
        ring, stagedDelivery(1U, 1U), EpiFeedbackFieldTransport::ExternalMemory));
    assert(!ring.latest());

    assert(epi_sculpt::publishCanonicalFeedbackDelivery(
        ring, stagedDelivery(2U, 1U), EpiFeedbackFieldTransport::HostStaged));
    assert(ring.latest());
    assert(ring.latest()->descriptor.generation == 2U);

    assert(epi_sculpt::publishCanonicalFeedbackDelivery(
        ring, externalDelivery(3U, 1U, 1U, 9U),
        EpiFeedbackFieldTransport::ExternalMemory));
    assert(ring.latest());
    assert(ring.latest()->transport == EpiFeedbackFieldTransport::ExternalMemory);
}

void test_route_selection_preserves_producer_ownership() {
    using Ownership = SculpturePresentationOwnership;

    assert(epi_sculpt::resolveProductionRoute(
               Ownership::CanonicalFeedback, RenderStrategy::PointInstances, true)
           == SculptureProductionRoute::CanonicalFeedback);
    assert(epi_sculpt::resolveProductionRoute(
               Ownership::CanonicalFeedback, RenderStrategy::PointInstances, false)
           == SculptureProductionRoute::CanonicalFeedbackUnavailable);
    assert(epi_sculpt::resolveProductionRoute(
               Ownership::CompactInstances, RenderStrategy::ReliefChamber, true)
           == SculptureProductionRoute::CanonicalFeedback);
    assert(epi_sculpt::resolveProductionRoute(
               Ownership::CompactInstances, RenderStrategy::PointInstances, true)
           == SculptureProductionRoute::CompactInstances);
    assert(epi_sculpt::resolveProductionRoute(
               Ownership::DedicatedWorld, RenderStrategy::ReliefChamber, true)
           == SculptureProductionRoute::DedicatedWorld);
    assert(epi_sculpt::resolveProductionRoute(
               Ownership::ImplicitField, RenderStrategy::ReliefChamber, true)
           == SculptureProductionRoute::ImplicitField);
}

void test_sparse_render_strategy_ids_cycle_in_declared_order() {
    assert(epi_sculpt::nextRenderStrategy(RenderStrategy::PointInstances)
           == RenderStrategy::ReliefChamber);
    assert(epi_sculpt::nextRenderStrategy(RenderStrategy::ReliefChamber)
           == RenderStrategy::PointInstances);
    assert(epi_sculpt::nextRenderStrategy(static_cast<RenderStrategy>(1U))
           == RenderStrategy::PointInstances);
}

void test_learn_mode_explains_shared_field_invariant() {
    const auto explanation =
        epi_sculpt::learn_mode::canonicalFeedbackDeliveryExplanation();
    assert(explanation.find("one camera-independent feedback field")
           != std::string_view::npos);
    assert(explanation.find("same field") != std::string_view::npos);
    assert(explanation.find("CPU-generated visual data") != std::string_view::npos);

    const std::string report =
        epi_sculpt::learn_mode::formatFullPedagogicalReport(
            epi_sculpt::learn_mode::kAllStages);
    assert(report.find("CANONICAL FEEDBACK DELIVERY CONTRACT")
           != std::string::npos);
    assert(report.find(explanation) != std::string::npos);
}

} // namespace

int main() {
    test_delivery_is_a_single_shared_observation();
    test_frame_selection_seals_one_field_for_every_view();
    test_frame_selection_rejects_disabled_and_malformed_candidates();
    test_delivery_rejects_incomplete_transport_payloads();
    test_publication_preserves_the_producer_transport_lane();
    test_route_selection_preserves_producer_ownership();
    test_sparse_render_strategy_ids_cycle_in_declared_order();
    test_learn_mode_explains_shared_field_invariant();
    std::cout << "[PASS] canonical feedback delivery and route contract\n";
    return 0;
}
