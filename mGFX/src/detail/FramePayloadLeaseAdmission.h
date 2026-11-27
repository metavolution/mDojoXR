#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mgfx::detail {

// Borrow Engine's private slot and distinct public request type without pulling
// native renderer headers into this host-only operation. This helper owns no
// ledger, recording policy or resource lifetime; Engine supplies all three.
template<class Ledger, class Request>
[[nodiscard]] bool retainFramePayloadBatch(
    Ledger& slot, std::span<const Request> requests,
    std::size_t maxOwners, std::uint64_t maxBytes, std::size_t maxRequests) {
    using Lease = typename std::remove_reference_t<decltype(slot.owners)>::value_type;
    static_assert(!std::is_same_v<Lease, Request>);
    if (requests.size() > maxRequests) return false;
    bool bytesFit = slot.bytes <= maxBytes;
    std::uint64_t remaining = bytesFit ? maxBytes - slot.bytes : 0U;
    std::uint64_t additionalBytes = 0U;
    std::size_t additionalCount = 0U;
    for (std::size_t i = 0U; i < requests.size(); ++i) {
        const auto& request = requests[i];
        if (!request.owner) return false;
        bool known = false;
        for (const auto& lease : slot.owners) {
            if (lease.owner.get() != request.owner.get()) continue;
            if (lease.bytes != request.retainedBytes)
                throw std::invalid_argument("frame payload owner changed its byte accounting");
            known = true;
            break;
        }
        if (!known) {
            for (std::size_t j = 0U; j < i; ++j) {
                if (requests[j].owner.get() != request.owner.get()) continue;
                if (requests[j].retainedBytes != request.retainedBytes)
                    throw std::invalid_argument("frame payload owner changed its byte accounting");
                known = true;
                break;
            }
        }
        if (known) continue;
        ++additionalCount;
        // Continue validating duplicate contracts even after budget pressure.
        // Subtraction bounds every accepted addition without uint64 overflow.
        if (bytesFit && request.retainedBytes <= remaining) {
            additionalBytes += request.retainedBytes;
            remaining -= request.retainedBytes;
        } else {
            bytesFit = false;
        }
    }
    // Already acquired owners stay usable even after live limits are reduced.
    if (additionalCount == 0U) return true;
    if (!bytesFit || slot.owners.size() > maxOwners
        || additionalCount > maxOwners - slot.owners.size()) return false;

    // Distinct request/row types prevent reserve from invalidating requests.
    // Reserve is the last throwing operation: no callbacks run during commit.
    static_assert(noexcept(Lease{
        std::declval<const std::shared_ptr<const void>&>(), std::uint64_t{}}));
    static_assert(std::is_nothrow_move_constructible_v<Lease>);
    slot.owners.reserve(slot.owners.size() + additionalCount);
    for (const auto& request : requests) {
        bool known = false;
        for (const auto& lease : slot.owners) {
            if (lease.owner.get() != request.owner.get()) continue;
            known = true;
            break;
        }
        if (!known) slot.owners.push_back({request.owner, request.retainedBytes});
    }
    slot.bytes += additionalBytes;
    return true;
}

} // namespace mgfx::detail
