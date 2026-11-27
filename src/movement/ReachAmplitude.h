#pragma once

// Calibration-aware reach-amplitude evidence.
//
// ReachCoverage answers *where* the lead hand trained. ReachAmplitude answers
// a narrower question: *how far from the tracked head did the lead grip reach,
// and was there an explicit source-owned scale that makes that distance
// comparable across bodies/synthetic models?*
//
// The class preserves two truths separately:
//   1. raw maximum radius in metres, available whenever head + lead hand were
//      continuously observable;
//   2. maximum radius/reference ratio, available only while explicit canonical
//      BodyCalibration evidence was present at both ends of the interval.
//
// It never estimates a denominator from observed extrema. That prevents an
// under-reaching session from defining its own "100%" and avoids silently
// turning tracking behaviour into anthropometry.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "tracking/BodyCalibration.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct ReachAmplitudeSummary {
    double maxRadiusM = 0.0;
    double maxReferenceRatio = 0.0;  // intentionally not clamped to 1
    float calibratedTrackedSeconds = 0.0f;
    float referenceMinM = 0.0f;
    float referenceMaxM = 0.0f;
    uint32_t calibrationTransitions = 0;
    uint8_t calibrationSourceMask = 0;
    bool evidenceSufficient = false;
};

class ReachAmplitude {
public:
    static constexpr float kMaxFrameDt = 0.1f;
    static constexpr float kMinVerdictSeconds = 5.0f;

    void update(float dt, const TrackingFrame& frame) noexcept {
        const bool observable = frame.headsetTracked && frame.rightControllerTracked;
        const bool observedInterval = observable && m_previousObservable;
        const bool calibrationAvailable = reachReferenceAvailable(frame.bodyCalibration);
        // A denominator change is a calibration boundary, not a continuous
        // normalized interval. The raw metre radius remains observable, but
        // the elapsed interval belongs to neither calibration identity. Wait
        // for the next same-calibration sample before accumulating normalized
        // evidence again.
        const bool sameCalibration = calibrationAvailable && m_previousCalibrationAvailable &&
            m_haveCalibrationIdentity && sameCalibrationIdentity(frame.bodyCalibration,
                                                                  m_lastCalibration);
        const bool calibratedInterval = observedInterval && sameCalibration;

        m_previousObservable = observable;
        m_previousCalibrationAvailable = calibrationAvailable;

        dt = std::clamp(dt, 0.0f, kMaxFrameDt);
        if (!observedInterval || dt <= 0.0f) {
            rememberCalibration(frame.bodyCalibration, calibrationAvailable);
            return;
        }

        // Euclidean length is invariant under head-yaw rotation. Promote before
        // subtraction: opposite finite float endpoints can exceed float range,
        // and squaring even a representable float offset can overflow/underflow.
        // Their squared norm and division by any positive float reference fit
        // in double, preserving evidence without a synthetic reference floor.
        const double dx = static_cast<double>(frame.rightControllerPose.position[0]) -
                          frame.headsetPose.position[0];
        const double dy = static_cast<double>(frame.rightControllerPose.position[1]) -
                          frame.headsetPose.position[1];
        const double dz = static_cast<double>(frame.rightControllerPose.position[2]) -
                          frame.headsetPose.position[2];
        const double radiusM = std::sqrt(dx * dx + dy * dy + dz * dz);
        m_maxRadiusM = std::max(m_maxRadiusM, radiusM);

        if (calibratedInterval) {
            const float referenceM = frame.bodyCalibration.reachReferenceM;
            m_calibratedTrackedSeconds += dt;
            m_maxReferenceRatio = std::max(m_maxReferenceRatio, radiusM / referenceM);
            if (m_referenceMinM <= 0.0f) {
                m_referenceMinM = referenceM;
                m_referenceMaxM = referenceM;
            } else {
                m_referenceMinM = std::min(m_referenceMinM, referenceM);
                m_referenceMaxM = std::max(m_referenceMaxM, referenceM);
            }
            const auto source = static_cast<BodyCalibrationSource>(frame.bodyCalibration.source);
            if (source != BodyCalibrationSource::None) {
                const uint8_t bit = static_cast<uint8_t>(source) - 1u;
                if (bit < 8u) m_calibrationSourceMask |= static_cast<uint8_t>(1u << bit);
            }
        }

        rememberCalibration(frame.bodyCalibration, calibrationAvailable);
    }

    void breakKinematicContinuity() noexcept {
        m_previousObservable = false;
        m_previousCalibrationAvailable = false;
        m_haveCalibrationIdentity = false;
    }

    [[nodiscard]] ReachAmplitudeSummary summary() const noexcept {
        return ReachAmplitudeSummary{
            .maxRadiusM = m_maxRadiusM,
            // Preserve the measured value independently of whether enough
            // observation exists for a verdict. Callers must use the paired
            // evidenceSufficient flag rather than interpreting structural 0
            // as "poor reach" or suppressing scientifically useful evidence.
            .maxReferenceRatio = m_maxReferenceRatio,
            .calibratedTrackedSeconds = m_calibratedTrackedSeconds,
            .referenceMinM = m_referenceMinM,
            .referenceMaxM = m_referenceMaxM,
            .calibrationTransitions = m_calibrationTransitions,
            .calibrationSourceMask = m_calibrationSourceMask,
            .evidenceSufficient = evidenceSufficient(),
        };
    }

    [[nodiscard]] bool evidenceSufficient() const noexcept {
        return m_calibratedTrackedSeconds >= kMinVerdictSeconds;
    }

private:
    [[nodiscard]] static bool sameCalibrationIdentity(
        const BodyCalibration& a, const BodyCalibration& b) noexcept {
        return a.source == b.source &&
               a.flags == b.flags &&
               a.protocolRevision == b.protocolRevision &&
               a.reachReferenceM == b.reachReferenceM;
    }

    void rememberCalibration(const BodyCalibration& calibration, bool available) noexcept {
        if (!available) {
            m_haveCalibrationIdentity = false;
            return;
        }

        if (m_haveCalibrationIdentity &&
            !sameCalibrationIdentity(calibration, m_lastCalibration)) {
            ++m_calibrationTransitions;
        }
        m_lastCalibration = calibration;
        m_haveCalibrationIdentity = true;
    }

    double m_maxRadiusM = 0.0;
    double m_maxReferenceRatio = 0.0;
    float m_calibratedTrackedSeconds = 0.0f;
    float m_referenceMinM = 0.0f;
    float m_referenceMaxM = 0.0f;
    uint32_t m_calibrationTransitions = 0;
    uint8_t m_calibrationSourceMask = 0;

    BodyCalibration m_lastCalibration{};
    bool m_previousObservable = false;
    bool m_previousCalibrationAvailable = false;
    bool m_haveCalibrationIdentity = false;
};

}  // namespace mdojo
