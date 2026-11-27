#pragma once

// Fixed-capacity game-thread -> audio-thread handoff. A stalled device must
// never cause unbounded allocation, and retaining the newest tactical tells is
// more useful than replaying an obsolete backlog once audio recovers.

#include <array>
#include <cstddef>

#include "audio/CueAudio.h"

namespace mdojo::audio {

class BoundedPlayQueue {
public:
    static constexpr std::size_t kCapacity = 64;

    // Returns true when an older pending request was evicted. The incoming
    // request is always retained, preserving the most current combat/wellness
    // feedback after a temporary audio-thread stall.
    [[nodiscard]] bool push(const PlayRequest& request) noexcept {
        bool evicted = false;
        if (m_count == kCapacity) {
            m_head = (m_head + 1) % kCapacity;
            --m_count;
            evicted = true;
        }
        m_requests[(m_head + m_count) % kCapacity] = request;
        ++m_count;
        return evicted;
    }

    [[nodiscard]] bool pop(PlayRequest& out) noexcept {
        if (m_count == 0) return false;
        out = m_requests[m_head];
        m_head = (m_head + 1) % kCapacity;
        --m_count;
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return m_count; }
    [[nodiscard]] bool empty() const noexcept { return m_count == 0; }

private:
    std::array<PlayRequest, kCapacity> m_requests{};
    std::size_t m_head = 0;
    std::size_t m_count = 0;
};

}  // namespace mdojo::audio
