#pragma once

// Reference-space changes take effect at pose-location time, not event-poll
// time. Keep this source-local bookkeeping independent of frame rendering and
// application schemas. It owns no native handles and never transforms poses.

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mgfx::vk {

class XRReferenceSpaceContinuity {
public:
    void schedule(std::int64_t changeTime) noexcept {
        if (m_coalesced) {
            includeInCoalescedRange(changeTime);
            return;
        }
        for (std::size_t i = 0; i < m_count; ++i) {
            if (m_pending[i] == changeTime) return;
        }
        if (m_count < m_pending.size()) {
            m_pending[m_count++] = changeTime;
            return;
        }

        // An event burst must not allocate or discard a possible boundary.
        // Overflow trades precision for conservative resets throughout the
        // entire pending time range, then resumes exact boundary handling.
        m_coalesced = true;
        m_earliest = m_latest = changeTime;
        for (std::size_t i = 0; i < m_count; ++i) {
            includeInCoalescedRange(m_pending[i]);
        }
        m_count = 0;
    }

    // Call only after all channels of a source sample were successfully read.
    // Several changes crossed by one sample require just one history break.
    void observe(std::int64_t sourceTime) noexcept {
        bool changed = false;
        if (m_coalesced) {
            if (sourceTime < m_earliest) return;
            changed = true;
            if (sourceTime >= m_latest) m_coalesced = false;
        } else {
            std::size_t retained = 0;
            for (std::size_t i = 0; i < m_count; ++i) {
                if (sourceTime >= m_pending[i]) {
                    changed = true;
                } else {
                    m_pending[retained++] = m_pending[i];
                }
            }
            m_count = retained;
        }
        if (changed) {
            m_generation = m_generation == std::numeric_limits<std::uint64_t>::max()
                ? 1 : m_generation + 1;
        }
    }

    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }

private:
    void includeInCoalescedRange(std::int64_t time) noexcept {
        if (time < m_earliest) m_earliest = time;
        if (time > m_latest) m_latest = time;
    }

    std::array<std::int64_t, 8> m_pending{};
    std::size_t m_count = 0;
    bool m_coalesced = false;
    std::int64_t m_earliest = 0;
    std::int64_t m_latest = 0;
    std::uint64_t m_generation = 0;
};

}  // namespace mgfx::vk
