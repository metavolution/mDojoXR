#include "tracking/ReplayTrackingSource.h"

#include <cmath>
#include <limits>
#include <utility>

#include "persistence/BinarySessionReader.h"

namespace mdojo {

bool ReplayTrackingSource::load(const std::string& path,
                                std::uint64_t maxRecordingBytes,
                                std::uint64_t maxDecodedFrameBytes) {
    // A load attempt replaces the previous source. Retire playback before
    // reading so failure cannot expose either stale frames or a rejected
    // recording's verified prefix through valid()/nextSample().
    // clear() retains capacity: release the retired recording before allocating
    // the replacement reader's chunk scratch and accumulated decoded frames.
    std::vector<TrackingFrame>().swap(m_frames);
    m_identity = {};
    m_diagnostics.clear();
    m_error.clear();
    m_cursor = 0;
    m_completedLoops = 0;
    m_loopDurationSeconds.reset();
    m_lastSimulationTimeSeconds.reset();
    m_playbackFailure = ReplayPlaybackFailure::None;
    m_pendingLoopAdvance = false;
    m_exhausted = false;

    BinarySessionReadResult result = readBinarySessionFrames(
        path, maxRecordingBytes, maxDecodedFrameBytes);
    m_diagnostics = std::move(result.diagnostics);
    m_error = std::move(result.error);
    if (!result.ok) return false;
    if (result.frames.empty()) {
        m_error = "replay session has no verified frames: " + path;
        return false;
    }
    // Finite raw timestamps do not imply a representable elapsed timeline.
    // Admit that range before publishing a frame/identity as playback-ready.
    const double span = result.frames.back().appTimeSeconds - result.frames.front().appTimeSeconds;
    if (!std::isfinite(span) || span < 0.0) {
        m_playbackFailure = ReplayPlaybackFailure::TimelineUnrepresentable;
        m_error = "replay elapsed timeline is not representable: " + path;
        return false;
    }
    double duration = 1.0 / 90.0;
    if (result.frames.size() > 1 && span > 0.0) {
        duration = span + span / static_cast<double>(result.frames.size() - 1);
    }
    // Cache this once, but keep finite-only playback available when padding
    // the final offset would overflow or round back onto that final offset.
    if (std::isfinite(duration) && duration > span) m_loopDurationSeconds = duration;
    // Only verified, nonempty, elapsed-time-admitted frames become playback state.
    // A recovered truncated tail is still admitted with its diagnostics.
    m_frames = std::move(result.frames);
    m_identity = result.identity;
    return true;
}

std::optional<ReplayTrackingSource::ReplaySample> ReplayTrackingSource::nextSample() {
    return nextSample(true);
}

std::optional<ReplayTrackingSource::ReplaySample> ReplayTrackingSource::nextSample(bool loop) {
    if (m_frames.empty() || m_exhausted || m_playbackFailure != ReplayPlaybackFailure::None) {
        return std::nullopt;
    }

    // Prepare the next iteration locally. In particular, do not wrap the
    // counter or consume a source frame before clock admission has succeeded.
    const bool beginsNewLoop = m_pendingLoopAdvance;
    std::uint64_t candidateLoops = m_completedLoops;
    if (beginsNewLoop) {
        if (candidateLoops == std::numeric_limits<std::uint64_t>::max()) {
            m_playbackFailure = ReplayPlaybackFailure::LoopLimitReached;
            return std::nullopt;
        }
        ++candidateLoops;
    }
    const TrackingFrame& frame = m_frames[m_cursor];
    double replayTime = frame.appTimeSeconds - m_frames.front().appTimeSeconds;
    if (candidateLoops != 0) {
        if (!m_loopDurationSeconds) {
            m_playbackFailure = ReplayPlaybackFailure::LoopDurationUnrepresentable;
            return std::nullopt;
        }
        replayTime += static_cast<double>(candidateLoops) * *m_loopDurationSeconds;
    }
    if (!std::isfinite(replayTime) || replayTime < 0.0) {
        m_playbackFailure = ReplayPlaybackFailure::ClockOverflow;
        return std::nullopt;
    }
    const bool sourceAdvanced = beginsNewLoop ||
        (m_cursor != 0 && frame.appTimeSeconds > m_frames[m_cursor - 1].appTimeSeconds);
    if (m_lastSimulationTimeSeconds &&
        (replayTime < *m_lastSimulationTimeSeconds ||
         (sourceAdvanced && replayTime <= *m_lastSimulationTimeSeconds))) {
        m_playbackFailure = ReplayPlaybackFailure::ClockPrecisionExhausted;
        return std::nullopt;
    }

    // Publish only the admitted playback state. Duplicate source timestamps
    // may remain duplicate; advancing source/loop time may never silently stall.
    m_completedLoops = candidateLoops;
    m_lastSimulationTimeSeconds = replayTime;
    m_pendingLoopAdvance = false;
    ++m_cursor;
    if (m_cursor >= m_frames.size()) {
        if (loop) {
            m_cursor = 0;
            m_pendingLoopAdvance = true;
        } else {
            m_exhausted = true;
        }
    }

    return ReplaySample{
        .frame = frame,
        .simulationTimeSeconds = replayTime,
        .beginsNewLoop = beginsNewLoop,
    };
}

}  // namespace mdojo
