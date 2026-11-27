#include "ImplicitDeliveryRing.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace epi_sculpt;

int main() {
    ImplicitDeliveryRing<3> ring;
    assert(ring.pendingCount() == 0U);
    assert(!ring.deliveredIndex());

    const auto slot10 = ring.acquireForProduction(10U);
    const auto slot11 = ring.acquireForProduction(11U);
    const auto slot12 = ring.acquireForProduction(12U);
    assert(slot10 && slot11 && slot12);
    assert(ring.pendingCount() == 3U);
    assert(!ring.acquireForProduction(13U));
    assert(!ring.markReady(99U));

    // Completion order is deliberately different from generation order.
    assert(ring.markReady(*slot11));
    assert(ring.markReady(*slot10));
    const auto delivered11 = ring.deliverNewestReady();
    assert(delivered11 && *delivered11 == *slot11);
    assert(ring.deliveredGeneration() == 11U);
    assert(ring.slot(*slot11).state == ImplicitSlotState::Delivered);
    assert(ring.slot(*slot10).state == ImplicitSlotState::Free);
    assert(ring.pendingCount() == 1U);

    const auto slot13 = ring.acquireForProduction(13U);
    assert(slot13);
    assert(ring.markReady(*slot12));
    assert(ring.markReady(*slot13));
    const auto delivered13 = ring.deliverNewestReady();
    assert(delivered13 && *delivered13 == *slot13);
    assert(ring.deliveredGeneration() == 13U);
    assert(ring.slot(*slot11).state == ImplicitSlotState::Free);
    assert(ring.slot(*slot12).state == ImplicitSlotState::Free);

    // A late older completion is reclaimed and must never regress delivery.
    const auto late12 = ring.acquireForProduction(12U);
    assert(late12 && ring.markReady(*late12));
    assert(!ring.deliverNewestReady());
    assert(ring.deliveredGeneration() == 13U);
    assert(ring.slot(*late12).state == ImplicitSlotState::Free);

    // Generation comparison remains monotonic across uint32 wraparound.
    ImplicitDeliveryRing<2> wrapRing;
    const auto oldSlot = wrapRing.acquireForProduction(0xffffffffU);
    assert(oldSlot && wrapRing.markReady(*oldSlot));
    assert(wrapRing.deliverNewestReady());
    const auto wrappedSlot = wrapRing.acquireForProduction(0U);
    assert(wrappedSlot && wrapRing.markReady(*wrappedSlot));
    assert(wrapRing.deliverNewestReady());
    assert(wrapRing.deliveredGeneration() == 0U);

    const auto abandoned = ring.acquireForProduction(14U);
    assert(abandoned);
    assert(ring.abandon(*abandoned));
    assert(ring.slot(*abandoned).state == ImplicitSlotState::Free);
    assert(!ring.abandon(*delivered13));

    std::cout << "[PASS] implicit delivery ownership and newest-generation policy\n";
    return 0;
}
