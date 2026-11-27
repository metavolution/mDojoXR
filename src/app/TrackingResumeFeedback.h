#pragma once

// A presentation acknowledgement, never a tracking gate or a gameplay timer.
// Count only ready-to-ready intervals admitted by the completed session clock;
// the first pose after a dropout cannot explain the missing interval before it.

#include <algorithm>
#include <cmath>

#include "app/SimulationClock.h"
#include "render/TrackingResumeView.h"
#include "session/SessionReadView.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class TrackingResumeFeedback {
public:
    static constexpr double kStableSeconds = 0.3;
    static constexpr double kNoticeSeconds = 2.0;

    [[nodiscard]] static bool ready(const SessionReadView& session,
                                    const TrackingFrame& tracking) noexcept {
        return tracking.sourceKind == static_cast<uint8_t>(TrackingSourceKind::LiveXR) &&
               tracking.headsetTracked != 0 && tracking.rightControllerTracked != 0 &&
               session.basicPlayer.available && session.saberValid &&
               !session.basicPlayer.interactionPaused && !session.basicPlayer.recovering &&
               !session.runComplete;
    }

    void reset() noexcept { *this = TrackingResumeFeedback{}; }

    [[nodiscard]] TrackingResumeView observe(const SessionReadView& session,
                                            const TrackingFrame& tracking,
                                            float continuousSampleDeltaSeconds,
                                            float rulesDeltaSeconds) noexcept {
        if (!session.basicPlayer.available || session.runComplete ||
            tracking.sourceKind != static_cast<uint8_t>(TrackingSourceKind::LiveXR)) {
            reset();
            return {};
        }
        if (tracking.headsetTracked == 0 || tracking.rightControllerTracked == 0) {
            // Startup acquisition is not a return to play. Only a previously
            // observed ready Basic frame can arm this acknowledgement.
            m_pending = m_hasSeenReady;
            clearReadyHistory();
            return {};
        }
        if (!ready(session, tracking)) {
            clearReadyHistory();
            return {};
        }

        m_hasSeenReady = true;
        constexpr float kMaxInterval =
            static_cast<float>(SimulationClock::kMaxContinuousSampleGapSeconds);
        const bool continuous = std::isfinite(continuousSampleDeltaSeconds) &&
                                continuousSampleDeltaSeconds > 0.0f &&
                                continuousSampleDeltaSeconds <= kMaxInterval;
        if (!continuous) {
            m_stableSeconds = 0.0;
            m_noticeSeconds = 0.0;
        } else {
            const float noticeStep = std::isfinite(rulesDeltaSeconds)
                ? std::clamp(rulesDeltaSeconds, 0.0f, kMaxInterval) : 0.0f;
            m_noticeSeconds = std::max(0.0, m_noticeSeconds - noticeStep);
            if (m_pending && m_previousReady)
                m_stableSeconds += continuousSampleDeltaSeconds;
        }
        m_previousReady = true;
        if (m_pending && m_stableSeconds >= kStableSeconds) {
            m_pending = false;
            m_stableSeconds = 0.0;
            m_noticeSeconds = kNoticeSeconds;
            return {.visible = true, .justResumed = true};
        }
        return {.visible = m_noticeSeconds > 0.0};
    }

private:
    void clearReadyHistory() noexcept {
        m_previousReady = false;
        m_stableSeconds = 0.0;
        m_noticeSeconds = 0.0;
    }

    bool m_hasSeenReady = false;
    bool m_pending = false;
    bool m_previousReady = false;
    double m_stableSeconds = 0.0;
    double m_noticeSeconds = 0.0;
};

}  // namespace mdojo
