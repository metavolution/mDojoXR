#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <type_traits>
#include <utility>
#include <vector>

namespace mgfx {

// Bounded, submission-serial-qualified ownership queue for GPU-visible state.
//
// A resource may be replaced on the CPU immediately after a new generation is
// published, but destruction must wait until the last graphics submission that
// could still reference the previous generation has completed.  This helper is
// deliberately unaware of Vulkan objects/fences: FrameLoop converts fence
// completion into a monotonic submission serial, while resource owners move the
// retired payload into this queue.
//
// configureCapacity() reserves the complete storage budget up front.  retire()
// is therefore a no-allocation commit-boundary operation as long as callers
// preflight canRetire(); violating that invariant terminates rather than leaving
// a half-published generation.
template <typename Payload>
class SubmissionRetirementQueue {
    static_assert(std::is_nothrow_move_constructible_v<Payload>,
                  "retired GPU payloads must be nothrow movable");
    static_assert(std::is_nothrow_move_assignable_v<Payload>,
                  "retired GPU payloads must be nothrow move-assignable");

public:
    struct Entry {
        std::uint64_t generation = 0;
        std::uint64_t retireAfterSubmission = 0;
        Payload payload{};
    };

    void configureCapacity(std::size_t capacity) {
        // Reserve before publishing the admission limit. If allocation fails,
        // canRetire() must continue to describe the already-reserved storage;
        // retire() is noexcept and cannot recover from a later allocation.
        entries_.reserve(capacity);
        capacity_ = capacity;
    }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    [[nodiscard]] bool canRetire() const noexcept {
        return entries_.size() < capacity_;
    }

    void retire(std::uint64_t generation,
                std::uint64_t retireAfterSubmission,
                Payload&& payload) noexcept {
        if (!canRetire()) {
            // Publication callers promise that retirement capacity was checked
            // before crossing their no-fail commit boundary.  Continuing after
            // an overflow would either leak or destroy GPU-visible state early.
            std::terminate();
        }
        entries_.push_back(Entry{
            .generation = generation,
            .retireAfterSubmission = retireAfterSubmission,
            .payload = std::move(payload),
        });
    }

    std::size_t collectCompleted(std::uint64_t completedSubmission) noexcept {
        const std::size_t before = entries_.size();
        std::erase_if(entries_, [completedSubmission](const Entry& entry) {
            return entry.retireAfterSubmission <= completedSubmission;
        });
        return before - entries_.size();
    }

    void clear() noexcept { entries_.clear(); }

private:
    std::vector<Entry> entries_{};
    std::size_t capacity_ = 0;
};

} // namespace mgfx
