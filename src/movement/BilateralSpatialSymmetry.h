#pragma once

// Bilateral spatial symmetry answers a different question from path-rate
// symmetry: not "how much did each hand move?" but "where did each hand spend
// its observed movement time?". The left hand is mirrored across the body's
// sagittal plane before binning, so anatomically corresponding regions share a
// cell. The score is histogram overlap in [0,1].

#include <algorithm>
#include <cstdint>

#include "movement/ReachGridGeometry.h"
#include "tracking/BodyPosture.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct BilateralSpatialSymmetrySummary {
    float trackedSeconds = 0.0f;
    float symmetry01 = 0.0f;
    bool evidenceSufficient = false;
};

struct BilateralSpatialDeficit {
    bool valid = false;
    uint8_t sector = 0;       // Mirrored anatomical sector (0..7)
    uint8_t band = 0;         // Elevation band (0..3)
    float deficit01 = 0.0f;   // Positive probability mass gap: P_R(s,b) - P_L(s,b)
    glm::vec3 mirroredLeftDir{0.0f, 0.0f, -1.0f}; // Left-hand body-relative target direction
};

// ============================================================================
// [EDUCATIONAL: Sagittal-Mirrored Histogram Intersection]
// ----------------------------------------------------------------------------
// 1. Anatomical Sagittal Reflection:
//    Before classifying the left hand into `ReachGridGeometry`, its lateral
//    coordinate is reflected across the body's sagittal plane (`left.x = -left.x`).
//    Anatomically homologous reaches (e.g., right hand 45 deg outside-right and
//    left hand 45 deg outside-left) therefore map to the exact same `(sector, band)`
//    cell.
// 2. Distribution Overlap (L1 Histogram Intersection):
//    Let P_R(s,b) and P_L(s,b) be the normalized dwell-time probability mass
//    functions of the right and mirrored-left hands over the 8x4 polar grid.
//    The bilateral spatial symmetry score is the Swain-Ballard histogram
//    intersection:
//        S = \sum_{s,b} \min(P_R(s,b), P_L(s,b)) = 1 - \frac{1}{2} \|P_R - P_L\|_1 \in [0, 1]
//    Unlike path-length symmetry (which only asks whether both hands moved the
//    same total distance), S = 1 requires both hands to explore homologous
//    3D workspace regions for equal proportions of time.
// ============================================================================
class BilateralSpatialSymmetry {
public:
    static constexpr float kMaxFrameDt = 0.1f;
    static constexpr float kMinEvidenceSeconds = 10.0f;

    void update(float dt, const TrackingFrame& frame) {
        const bool observable = frame.headsetTracked && frame.leftControllerTracked &&
                                frame.rightControllerTracked;
        const bool observedInterval = observable && m_previousObservable;
        m_previousObservable = observable;
        if (!observedInterval) return;
        dt = std::clamp(dt, 0.0f, kMaxFrameDt);
        if (dt <= 0.0f) return;

        glm::vec3 right = BodyPosture::headRelativeOffset(
            frame.headsetPose, frame.rightControllerPose);
        glm::vec3 left = BodyPosture::headRelativeOffset(
            frame.headsetPose, frame.leftControllerPose);
        left.x = -left.x;  // mirror left into right-hand anatomical space

        const auto rightCell = ReachGridGeometry::classify(right);
        const auto leftCell = ReachGridGeometry::classify(left);
        m_trackedSeconds += dt;
        if (rightCell) {
            m_right[rightCell->sector][rightCell->band] += dt;
            m_rightDwell += dt;
        }
        if (leftCell) {
            m_left[leftCell->sector][leftCell->band] += dt;
            m_leftDwell += dt;
        }
    }

    void breakKinematicContinuity() noexcept { m_previousObservable = false; }

    [[nodiscard]] BilateralSpatialSymmetrySummary summary() const noexcept {
        BilateralSpatialSymmetrySummary out;
        out.trackedSeconds = m_trackedSeconds;
        out.evidenceSufficient = m_trackedSeconds >= kMinEvidenceSeconds &&
                                 m_rightDwell > 0.0f && m_leftDwell > 0.0f;
        if (!out.evidenceSufficient) return out;
        float overlap = 0.0f;
        for (int s = 0; s < ReachGridGeometry::kSectors; ++s) {
            for (int b = 0; b < ReachGridGeometry::kBands; ++b) {
                const float rp = m_right[s][b] / m_rightDwell;
                const float lp = m_left[s][b] / m_leftDwell;
                overlap += std::min(rp, lp);
            }
        }
        out.symmetry01 = std::clamp(overlap, 0.0f, 1.0f);
        return out;
    }

    // Identify the anatomical (sector, band) cell where the mirrored left hand
    // lags furthest behind the right hand's normalized dwell distribution, and
    // un-mirror the cell's centroid direction back into left-hand body space.
    [[nodiscard]] BilateralSpatialDeficit weakestLeftDeficit() const noexcept {
        BilateralSpatialDeficit out;
        if (m_trackedSeconds < kMinEvidenceSeconds ||
            m_rightDwell <= 0.0f || m_leftDwell <= 0.0f) {
            return out;
        }
        float bestDeficit = 0.0f;
        int bestS = -1;
        int bestB = -1;
        for (int s = 0; s < ReachGridGeometry::kSectors; ++s) {
            for (int b = 0; b < ReachGridGeometry::kBands; ++b) {
                const float rp = m_right[s][b] / m_rightDwell;
                const float lp = m_left[s][b] / m_leftDwell;
                const float deficit = rp - lp;
                if (deficit > bestDeficit) {
                    bestDeficit = deficit;
                    bestS = s;
                    bestB = b;
                }
            }
        }
        if (bestS >= 0 && bestB >= 0 && bestDeficit > 0.0f) {
            out.valid = true;
            out.sector = static_cast<uint8_t>(bestS);
            out.band = static_cast<uint8_t>(bestB);
            out.deficit01 = std::clamp(bestDeficit, 0.0f, 1.0f);
            glm::vec3 dir = ReachGridGeometry::centroidDirection(bestS, bestB);
            dir.x = -dir.x;  // un-mirror into left-hand body-relative space
            out.mirroredLeftDir = dir;
        }
        return out;
    }

private:
    float m_right[ReachGridGeometry::kSectors][ReachGridGeometry::kBands]{};
    float m_left[ReachGridGeometry::kSectors][ReachGridGeometry::kBands]{};
    float m_trackedSeconds = 0.0f;
    float m_rightDwell = 0.0f;
    float m_leftDwell = 0.0f;
    bool m_previousObservable = false;
};

}  // namespace mdojo
