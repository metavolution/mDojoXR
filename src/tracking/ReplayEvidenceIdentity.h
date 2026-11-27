#pragma once

// Verified identity copied from the raw .mdojoxr header after structural and
// integrity validation.  This is evidence provenance only: it says which raw
// recording a reinterpretation consumed, never what the historical gameplay
// result was.

#include <cstdint>

namespace mdojo {

struct ReplayEvidenceIdentity {
    uint64_t sessionId = 0;
    uint32_t trackingFormatVersion = 0;
    uint32_t persistedFrameSize = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return sessionId != 0 && trackingFormatVersion != 0 && persistedFrameSize != 0;
    }
};

}  // namespace mdojo
