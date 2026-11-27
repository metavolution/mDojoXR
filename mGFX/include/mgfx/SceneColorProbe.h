#pragma once

#include "mgfx/FrameViews.h"
#include <array>
#include <cstdint>

namespace mgfx {

enum class SceneColorProbeStatus { Completed, Unsupported, AllocationFailed, Rejected, Cancelled };

// Cold diagnostic of nine center scene pixels after scene composition and before
// temporal/post/display processing. Only mono RGBA16F is supported. A completed
// result proves graphics completion, not presentation or optical correctness.
// Queued work requires an eligible frame and completion polling to make progress;
// a host can cancel a pending request instead of waiting for such a frame.
struct SceneColorProbeResult {
    SceneColorProbeStatus status = SceneColorProbeStatus::Rejected;
    std::uint64_t submissionSerial = 0, targetGeneration = 0;
    FrameView view{};
    bool refractionEnabled = false; // Frozen frame-plan admission, not shader/pixel proof.
    std::uint32_t x = 0, y = 0;
    // Tightly packed, row-major 3x3 RGBA IEEE binary16 values, without encoding.
    std::array<std::uint16_t, 36> rgba16f{};
};

} // namespace mgfx
