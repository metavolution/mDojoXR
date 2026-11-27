#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "tracking/ReplayRecordingIdentity.h"
#include "tracking/ReplayPlaybackFailure.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class ReplayTrackingSource {
public:
    struct ReplaySample {
        TrackingFrame frame;
        double simulationTimeSeconds = 0.0;
        // Playback metadata, never persisted frame truth. EOF -> first frame
        // is not a physically continuous motion even with monotonic replay time.
        bool beginsNewLoop = false;
    };

    // Match the existing bounded offline review envelope. This is a playback
    // admission policy, not a writer/format limit; callers may explicitly
    // supply a different budget for their host's resource envelope.
    static constexpr std::uint64_t kDefaultMaxRecordingBytes = 128ULL * 1024 * 1024;
    // Sole decoded frame buffer, including its uncommitted suffix. Historical
    // prefixes are charged at sizeof(TrackingFrame), before actual expansion.
    static constexpr std::uint64_t kDefaultMaxDecodedFrameBytes = 256ULL * 1024 * 1024;

    // Replaces the current source and releases its frame storage before IO.
    // Reject oversized input before decoding rather than replaying a prefix.
    // A failed load leaves valid() false, zero frames and no sample available;
    // reader diagnostics remain inspectable. Input and decoded-frame storage
    // budgets are independent; neither is a whole-process memory limit.
    bool load(const std::string& path,
              std::uint64_t maxRecordingBytes = kDefaultMaxRecordingBytes,
              std::uint64_t maxDecodedFrameBytes = kDefaultMaxDecodedFrameBytes);

    // Loaded evidence stays identifiable after a playback-clock failure.
    bool valid() const { return !m_frames.empty(); }
    ReplayPlaybackFailure playbackFailure() const noexcept { return m_playbackFailure; }
    // error() retains cold load diagnostics; runtime clock faults are typed above.
    const std::string& error() const { return m_error; }
    const std::vector<std::string>& diagnostics() const { return m_diagnostics; }
    size_t frameCount() const { return m_frames.size(); }
    size_t cursor() const { return m_cursor; }
    const ReplayRecordingIdentity& identity() const { return m_identity; }

    // Returns frames in order. A looping caller starts at the first recorded
    // frame after EOF; a finite caller receives nullopt after the final real
    // frame. The first sample of each repeated pass carries beginsNewLoop;
    // initial playback does not. A null result with playbackFailure()!=None is
    // failure, not EOF. No cursor/clock state advances for a rejected candidate.
    std::optional<ReplaySample> nextSample();
    std::optional<ReplaySample> nextSample(bool loop);
    bool exhausted() const { return m_exhausted; }

private:
    std::vector<TrackingFrame> m_frames;
    ReplayRecordingIdentity m_identity{};
    std::vector<std::string> m_diagnostics;
    std::string m_error;
    size_t m_cursor = 0;
    uint64_t m_completedLoops = 0;
    // A finite first pass does not require a representable next-loop period.
    std::optional<double> m_loopDurationSeconds;
    std::optional<double> m_lastSimulationTimeSeconds;
    ReplayPlaybackFailure m_playbackFailure = ReplayPlaybackFailure::None;
    bool m_pendingLoopAdvance = false;
    bool m_exhausted = false;
};

}  // namespace mdojo
