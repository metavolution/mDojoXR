#pragma once

// Raw persistence stage of the tracking-truth pipeline:
//   canonical TrackingFrame -> BinarySessionWriter
// Canonicalization belongs to CanonicalTrackingFrameBuilder; this class only
// observes the supplied value and owns writer health/finalization.

#include "persistence/BinarySessionWriter.h"
#include "tracking/RecordingFinalization.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class TrackingRecorder {
public:
    bool begin(const std::string& sessionDir) {
        // Defense in depth for the raw-persistence owner: one recorder maps
        // to one canonical stream. Never reset a prior failure or replace an
        // active file with a second begin call.
        if (m_recordingAttempted) return false;
        m_recordingFailed = false;
        m_failureStage = RecordingFailureStage::None;
        m_completedFilePath.clear();
        m_completedSessionId = 0;
        BinarySessionWriter::Config cfg;
        cfg.outputDirectory = sessionDir;
        m_recordingAttempted = true;
        try {
            const bool started = m_writer.beginSession(cfg);
            if (!started) markFailure(RecordingFailureStage::Start);
            return started;
        } catch (...) {
            // A throwing writer start is still an attempted recording. Retain
            // its phase for shutdown without changing the caller's exception.
            markFailure(RecordingFailureStage::Start);
            throw;
        }
    }

    // Observe one already-canonical frame. A writer failure never changes the
    // supplied frame or selects another source. Exceptions remain caller-owned.
    void observe(const TrackingFrame& frame) {
        // Failure retires this evidence stream, even if a throwing writer left
        // its file open. end() still owns the remaining cleanup attempt.
        if (m_recordingFailed || !m_writer.isActive()) return;
        try {
            if (!m_writer.pushFrame(frame)) markFailure(RecordingFailureStage::Append);
        } catch (...) {
            markFailure(RecordingFailureStage::Append);
            throw;
        }
    }

    bool end() {
        try {
            if (m_writer.isActive() && !m_writer.endSession()) {
                markFailure(RecordingFailureStage::Finalize);
            }
            if (!m_recordingAttempted) return true;
            if (m_recordingFailed || m_writer.failed()) {
                markFailure(RecordingFailureStage::Unknown);
                return false;
            }
            // Closing and publishing identity are one recorder transaction:
            // a throwing path copy must not become success on a later end().
            m_completedFilePath = m_writer.filePath();
            m_completedSessionId = m_writer.sessionId();
            return true;
        } catch (...) {
            markFailure(RecordingFailureStage::Finalize);
            throw;
        }
    }

    bool recording() const { return m_writer.isActive(); }
    bool recordingAttempted() const { return m_recordingAttempted; }
    bool recordingFailed() const { return m_recordingFailed || m_writer.failed(); }
    RecordingFailureStage failureStage() const { return m_failureStage; }
    uint64_t framesWritten() const { return m_writer.framesWritten(); }
    const std::string& completedFilePath() const { return m_completedFilePath; }
    uint64_t completedSessionId() const { return m_completedSessionId; }

private:
    void markFailure(RecordingFailureStage stage) noexcept {
        m_recordingFailed = true;
        m_completedFilePath.clear();
        m_completedSessionId = 0;
        // Keep the first causal phase: later shutdown symptoms must not hide
        // the original start/append failure from the host.
        if (m_failureStage == RecordingFailureStage::None) m_failureStage = stage;
    }

    BinarySessionWriter m_writer;
    bool m_recordingAttempted = false;
    bool m_recordingFailed = false;
    RecordingFailureStage m_failureStage = RecordingFailureStage::None;
    std::string m_completedFilePath;
    uint64_t m_completedSessionId = 0;
};

}  // namespace mdojo
