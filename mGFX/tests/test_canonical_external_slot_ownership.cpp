// Host-only ownership contract for one canonical OpenCL -> Vulkan field slot.
// Native semaphores stay outside this test; the shared state machine is the
// authority that prevents either API from reusing a generation too early.

#include "../../3dEpiSculpTMorph/SculptureExternalSlotOwnership.h"

#include <cassert>
#include <cstdint>
#include <iostream>

namespace {

using epi_sculpt::SculptureExternalSlotOwnership;
using epi_sculpt::SculptureExternalSlotSnapshot;
using epi_sculpt::SculptureExternalSlotState;
using epi_sculpt::SculptureExternalSlotTicket;

void test_exact_canonical_handoff_order() {
    SculptureExternalSlotOwnership<3U> ownership;
    std::uint64_t epoch = 0U;

    assert(ownership.releaseFromVulkan(1U, &epoch));
    const SculptureExternalSlotTicket ticket{.generation = 101U, .epoch = epoch};
    assert(ticket.epoch != 0U);
    assert(ownership.acquireForOpenCl(1U, ticket));
    assert(!ownership.acquireForVulkan(1U, ticket));

    assert(ownership.releaseFromOpenCl(1U, ticket));
    assert(ownership.readyForVulkan(1U, ticket));
    assert(ownership.acquireForVulkan(1U, ticket));
    assert(!ownership.releaseFromOpenCl(1U, ticket));
    assert(ownership.releaseFromVulkanRead(1U, ticket));
    assert(ownership.state(1U) == SculptureExternalSlotState::VulkanOwned);
}

void test_stale_and_duplicate_tickets_cannot_advance_a_slot() {
    SculptureExternalSlotOwnership<3U> ownership;
    std::uint64_t epoch = 0U;
    assert(ownership.releaseFromVulkan(0U, &epoch));

    const SculptureExternalSlotTicket current{.generation = 202U, .epoch = epoch};
    const SculptureExternalSlotTicket staleGeneration{.generation = 201U, .epoch = epoch};
    const SculptureExternalSlotTicket staleEpoch{.generation = 202U, .epoch = epoch + 1U};
    // A Vulkan-released slot deliberately has no generation yet: the producer
    // chooses it at OpenCL acquisition. Epoch is therefore the only valid
    // pre-acquisition guard.
    assert(!ownership.acquireForOpenCl(0U, staleEpoch));
    assert(ownership.acquireForOpenCl(0U, current));
    assert(!ownership.acquireForOpenCl(0U, current));
    assert(!ownership.releaseFromOpenCl(0U, staleGeneration));
    assert(ownership.releaseFromOpenCl(0U, current));
    assert(!ownership.releaseFromVulkanRead(0U, current));
    assert(ownership.acquireForVulkan(0U, current));
    assert(!ownership.acquireForVulkan(0U, current));
    assert(ownership.releaseFromVulkanRead(0U, current));
}

void test_quarantine_is_precise_and_invalidates_old_ticket() {
    SculptureExternalSlotOwnership<3U> ownership;
    std::uint64_t epoch = 0U;
    assert(ownership.releaseFromVulkan(2U, &epoch));
    const SculptureExternalSlotTicket ticket{.generation = 303U, .epoch = epoch};
    assert(ownership.acquireForOpenCl(2U, ticket));

    // A delayed failure for a different generation cannot quarantine the live
    // slot. The matching failure invalidates only this slot's epoch.
    assert(!ownership.quarantine(2U, {.generation = 302U, .epoch = epoch}));
    assert(ownership.state(2U) == SculptureExternalSlotState::OpenClWriting);
    assert(ownership.quarantine(2U, ticket));
    assert(ownership.state(2U) == SculptureExternalSlotState::Unavailable);
    assert(!ownership.releaseFromOpenCl(2U, ticket));

    SculptureExternalSlotSnapshot recovered{};
    assert(ownership.recoverQuarantined(2U));
    assert(ownership.inspect(2U, &recovered));
    assert(recovered.state == SculptureExternalSlotState::VulkanOwned);
    assert(recovered.ticket.epoch != ticket.epoch);

    // Other canonical field slots remain independently usable.
    std::uint64_t otherEpoch = 0U;
    assert(ownership.releaseFromVulkan(1U, &otherEpoch));
    const SculptureExternalSlotTicket other{.generation = 304U, .epoch = otherEpoch};
    assert(ownership.acquireForOpenCl(1U, other));
    assert(ownership.releaseFromOpenCl(1U, other));
    assert(ownership.acquireForVulkan(1U, other));
    assert(ownership.releaseFromVulkanRead(1U, other));
}

void test_same_mathematical_generation_can_retry_on_another_slot() {
    SculptureExternalSlotOwnership<3U> ownership;
    std::uint64_t epoch0 = 0U;
    std::uint64_t epoch1 = 0U;
    constexpr std::uint64_t generation = 404U;

    // Generation identifies accepted mathematical work, while slot + epoch
    // identify one native ownership attempt. Retrying the same proposed
    // generation on a different slot is therefore legal and must not require
    // fabricating a new mathematical generation.
    assert(ownership.releaseFromVulkan(0U, &epoch0));
    assert(ownership.acquireForOpenCl(0U, {generation, epoch0}));
    assert(ownership.quarantine(0U, {generation, epoch0}));

    assert(ownership.releaseFromVulkan(1U, &epoch1));
    const SculptureExternalSlotTicket retry{generation, epoch1};
    assert(ownership.acquireForOpenCl(1U, retry));
    assert(ownership.releaseFromOpenCl(1U, retry));
    assert(ownership.acquireForVulkan(1U, retry));
    assert(ownership.releaseFromVulkanRead(1U, retry));
}

void test_untracked_release_blocks_rebuild_even_after_reset() {
    SculptureExternalSlotOwnership<3U> ownership;
    assert(ownership.readyForRebuild());
    ownership.noteUntrackedVulkanRelease();
    assert(ownership.hasUntrackedVulkanRelease());
    // The health snapshot must carry uncertainty beyond the slot counters.
    assert(ownership.health().untrackedVulkanRelease);
    assert(!ownership.health().readyForRebuild());
    assert(!ownership.readyForRebuild());
    ownership.forceReset();
    assert(!ownership.readyForRebuild());
    SculptureExternalSlotOwnership<3U> replacement;
    assert(!replacement.hasUntrackedVulkanRelease());
    assert(replacement.readyForRebuild());
}

void test_quarantined_native_work_blocks_rebuild_even_after_reset() {
    SculptureExternalSlotOwnership<3U> ownership;
    std::uint64_t epoch = 0U;
    assert(ownership.releaseFromVulkan(0U, &epoch));
    const SculptureExternalSlotTicket ticket{.generation = 505U, .epoch = epoch};
    assert(ownership.acquireForOpenCl(0U, ticket));

    // A stale ticket must not alter either the live slot or its health.
    assert(!ownership.quarantine(0U, {.generation = 504U, .epoch = epoch}));
    assert(ownership.state(0U) == SculptureExternalSlotState::OpenClWriting);
    assert(!ownership.health().quarantinedNativeWork);

    assert(ownership.quarantine(0U, ticket));
    // The native transport records this fact after successful quarantine;
    // the renderer-neutral slot transition alone does not imply native work.
    ownership.noteQuarantinedNativeWork();
    assert(ownership.health().inFlightCount() == 0U);
    assert(ownership.health().quarantinedNativeWork);
    assert(!ownership.readyForRebuild());
    assert(!ownership.quarantine(0U, ticket));

    // Host-side slot recovery and reset cannot establish native completion.
    assert(ownership.recoverQuarantined(0U));
    assert(!ownership.readyForRebuild());
    ownership.forceReset();
    assert(ownership.health().quarantinedNativeWork);
    assert(!ownership.readyForRebuild());

    SculptureExternalSlotOwnership<3U> replacement;
    assert(!replacement.health().quarantinedNativeWork);
    assert(replacement.readyForRebuild());
}

} // namespace

int main() {
    test_exact_canonical_handoff_order();
    test_stale_and_duplicate_tickets_cannot_advance_a_slot();
    test_quarantine_is_precise_and_invalidates_old_ticket();
    test_same_mathematical_generation_can_retry_on_another_slot();
    test_untracked_release_blocks_rebuild_even_after_reset();
    test_quarantined_native_work_blocks_rebuild_even_after_reset();
    std::cout << "[PASS] canonical external slot ownership contract\n";
    return 0;
}
