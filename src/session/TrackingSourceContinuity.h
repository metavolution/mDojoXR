#pragma once

// Review-only interpretation of already accepted canonical frames. This never
// selects a source, changes frame provenance, or alters movement analytics.

#include <cstdint>
#include <limits>

#include "tracking/TrackingFrame.h"

namespace mdojo {

class TrackingSourceContinuity {
public:
    // Returns true exactly when this accepted frame begins a new known source
    // segment. The app uses that provenance edge to sever short-lived visual
    // history and re-anchor pose-delta analytics: two source-local poses must
    // never be interpreted as one continuous swing. This remains
    // interpretation only -- it neither selects a source nor changes the
    // canonical frame.
    [[nodiscard]] bool observe(const TrackingFrame& frame) noexcept {
        if (!isKnownTrackingSourceKind(frame.sourceKind)) return false;

        const auto source = static_cast<TrackingSourceKind>(frame.sourceKind);
        if (!m_hasSource) {
            m_lastSource = source;
            m_hasSource = true;
            return false;
        }
        if (source != m_lastSource) {
            if (m_transitions != std::numeric_limits<uint32_t>::max()) {
                ++m_transitions;
            }
            m_lastSource = source;
            return true;
        }
        return false;
    }

    [[nodiscard]] uint32_t transitions() const noexcept { return m_transitions; }
    [[nodiscard]] bool mixed() const noexcept { return m_transitions != 0; }

private:
    TrackingSourceKind m_lastSource = TrackingSourceKind::LiveXR;
    uint32_t m_transitions = 0;
    bool m_hasSource = false;
};

}  // namespace mdojo
