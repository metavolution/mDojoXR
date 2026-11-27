// Host-only validation test for external slot ownership lifecycle.
// Verifies semaphore tracking and lease lifecycle.

#include "../../3dEpiSculpTMorph/SculptureExternalSlotOwnership.h"
#include <cassert>
#include <cstdint>
#include <iostream>

using namespace epi_sculpt;

void test_initial_state() {
    SculptureExternalSlotOwnership<3> ownership;
    SculptureExternalSlotSnapshot snapshot;
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::VulkanOwned);
    assert(snapshot.ticket.generation == 0);
    assert(snapshot.ticket.epoch == 0);
}

void test_successful_lifecycle() {
    SculptureExternalSlotOwnership<3> ownership;
    std::uint64_t epoch = 0;
    assert(ownership.releaseFromVulkan(0, &epoch));
    
    SculptureExternalSlotSnapshot snapshot;
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::VulkanReleased);
    assert(epoch == 1);
    assert(snapshot.ticket.epoch == 1);
    
    SculptureExternalSlotTicket ticket{42U, epoch};
    assert(ownership.acquireForOpenCl(0, ticket));
    
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::OpenClWriting);
    
    assert(ownership.releaseFromOpenCl(0, ticket));
    
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::OpenClReleased);
    
    assert(ownership.readyForVulkan(0, ticket));
    
    assert(ownership.acquireForVulkan(0, ticket));
    
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::VulkanReading);
    
    assert(ownership.releaseFromVulkanRead(0, ticket));
    
    assert(ownership.inspect(0, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::VulkanOwned);
}

void test_quarantine_and_recovery() {
    SculptureExternalSlotOwnership<3> ownership;
    std::uint64_t epoch = 0;
    assert(ownership.releaseFromVulkan(1, &epoch));
    
    SculptureExternalSlotTicket ticket{99U, epoch};
    assert(ownership.acquireForOpenCl(1, ticket));
    
    // Simulate failure, quarantine the slot
    assert(ownership.quarantine(1, ticket));
    
    SculptureExternalSlotSnapshot snapshot;
    assert(ownership.inspect(1, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::Unavailable);
    
    // Invalid operations should fail
    assert(!ownership.releaseFromOpenCl(1, ticket));
    assert(!ownership.acquireForVulkan(1, ticket));
    
    // Recover
    assert(ownership.recoverQuarantined(1));
    assert(ownership.inspect(1, &snapshot));
    assert(snapshot.state == SculptureExternalSlotState::VulkanOwned);
    assert(snapshot.ticket.epoch == epoch + 2); // Epoch should have been incremented during quarantine and recovery
}

void test_invalid_transitions() {
    SculptureExternalSlotOwnership<3> ownership;
    std::uint64_t epoch = 0;
    assert(ownership.releaseFromVulkan(2, &epoch));
    
    // Cannot release twice
    assert(!ownership.releaseFromVulkan(2, &epoch));
    
    SculptureExternalSlotTicket ticket{77U, epoch};
    SculptureExternalSlotTicket wrongTicket{77U, epoch - 1};
    
    // Wrong epoch
    assert(!ownership.acquireForOpenCl(2, wrongTicket));
    
    assert(ownership.acquireForOpenCl(2, ticket));
    
    // Cannot acquire for vulkan while OpenCl is writing
    assert(!ownership.acquireForVulkan(2, ticket));
    
    assert(ownership.releaseFromOpenCl(2, ticket));
    
    // Cannot release from OpenCl twice
    assert(!ownership.releaseFromOpenCl(2, ticket));
}

int main() {
    test_initial_state();
    test_successful_lifecycle();
    test_quarantine_and_recovery();
    test_invalid_transitions();
    std::cout << "[PASS] external slot ownership lifecycle contract\n";
    return 0;
}
