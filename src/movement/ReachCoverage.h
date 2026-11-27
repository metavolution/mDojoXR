#pragma once

// ReachCoverage — live spatial reach analytics: WHERE around the body the
// saber hand has trained, and where it never goes. The in-runtime mirror of
// tools/reach_map.py (schema mdojoxr.reachMap.v2), and the first consumer of
// the vision's "analytics-driven target warping" layer: its focus hint tells
// a game mode which neglected region to pull the next target toward.
//
// Position in the one-way flow (vision §9):
//     Raw Capture -> [THIS: Derived Analytics] -> Rules/Training -> ...
// It reads recorder truth (TrackingFrame) only and owns no gameplay state;
// a mode reads focusHint() and applies its own placement policy. Analytics
// suggests, rules decide — the arrow never points backwards.
//
// MovementCoverage (same directory) answers "has a reach REGION gone unused
// lately?" with a HUD nudge; this answers the finer spatial question "which
// CELL of the envelope has the least lifetime dwell?" with a direction. Two
// consumers of the same truth at different granularity, kept separate so
// each stays small (charter: small focused classes).
//
// EDUCATIONAL — the grid, in one paragraph: every tracked frame we take the
// hand's offset from the head and rotate it by the inverse of the head's
// yaw, so "-Z" always means "where the player faces" even after they turn.
// The offset is then binned by azimuth (8 sectors of 45°) and elevation
// (4 bands: low / mid / high / overhead) and the frame's dt accumulates in
// that bin — a polar dwell-time histogram around the body, built from plain
// trigonometry. Cells and thresholds intentionally match tools/reach_map.py
// so the live hint and the post-session review describe the same space.
//
// Performance contract: fixed arrays, no allocations, a handful of
// transcendentals per frame (charter §6: no per-frame heap, bounded hot
// data). Deterministic: driven purely by dt + TrackingFrame, so a replay
// reproduces the identical hint sequence.

#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

#include "movement/ReachGridGeometry.h"
#include "movement/ReachExplorationModel.h"
#include "tracking/BodyPosture.h"
#include "tracking/TrackingFrame.h"
#include "tracking/TrackingPoseMath.h"

namespace mdojo {

// Where a mode should place its next training stimulus, and how sure the
// analytics is. `direction` is a unit vector in WORLD space (already rotated
// back out of the yaw-normalized grid frame), anchored at `head`.
struct ReachFocusHint {
    glm::vec3 direction{0.0f, 0.0f, -1.0f};  // world-space, unit length
    glm::vec3 head{0.0f};                    // world-space anchor (last head pos)
    float     confidence = 0.0f;             // 0 = ignore me, 1 = fully warmed up
    bool      valid      = false;
    // Body-relative grid cell that produced direction. This is descriptive
    // analytics metadata for presentation; rules continue to use direction
    // and confidence only.
    uint8_t   sector     = 0;
    uint8_t   band       = 1;
};

// The one place a reach hint's trust becomes a bias magnitude.
//
// Every adaptive consumer of the hint — SimpleDojoMode's target warp,
// the immortal LevelDirector's arc rotation, and any future one — must apply
// the SAME gate before it biases anything: ignore an invalid or not-yet-warmed
// hint, honour the mode's authored `strength` (0 disables adaptation outright),
// and fade the bias in with the hint's warmup `confidence`. Keeping that gate
// here means the fault-tolerance lives in one spot, the two warp geometries
// stay independent (they only share the scalar, not the placement math), and
// future carry-over tuning (e.g. TrainingFocus's per-pillar emphasis) has a
// single factor to scale: reachBiasFactor(hint, strength * emphasis.reach).
//
// Returns 0 when adaptation is off/untrusted, else strength * confidence,
// clamped to [0, strength] — defensive should confidence ever stray outside
// [0, 1]. Header-only, branch-light, no allocation (charter §6).
inline float reachBiasFactor(const ReachFocusHint& hint, float strength) {
    if (!hint.valid || strength <= 0.0f) return 0.0f;
    const float f = strength * hint.confidence;
    return f < 0.0f ? 0.0f : (f > strength ? strength : f);
}

class ReachCoverage {
public:
    // Grid shape — keep in sync with tools/reach_map.py (AZIMUTH_NAMES /
    // ELEVATION_EDGES_DEG) so runtime hints and review heatmaps agree.
    static constexpr int kSectors = ReachGridGeometry::kSectors;
    static constexpr int kBands   = ReachGridGeometry::kBands;
    // Offsets shorter than this are "hand at rest", not reach.
    static constexpr float kMinReachM = ReachGridGeometry::kMinReachM;
    // dt clamp: a hitch/pause must not pour minutes into one cell.
    static constexpr float kMaxFrameDt = 0.1f;
    // Tracked time before the hint reaches full confidence. Early in a
    // session almost every cell is "dead" — biasing then would just be
    // noise, so confidence ramps linearly over this warmup.
    static constexpr float kWarmupSeconds = 20.0f;
    // The same observation horizon is also the minimum for treating envelope
    // coverage as a session-level human-performance verdict. Keeping the alias
    // here lets adaptation confidence and grade evidence share one owner.
    static constexpr float kVerdictSeconds = kWarmupSeconds;
    // A front-envelope cell with at least this much dwell is "visited";
    // the hint always points at the least-visited cell below it.
    static constexpr float kVisitedSeconds = 0.5f;
    // Front training envelope — the 5 forward sectors {L, FL, F, FR, R}.
    // Spawning a target behind the player is a neck hazard, not training;
    // the same reasoning makes only these cells count toward coverage.
    static constexpr int kEnvelopeSectors[5] = {6, 7, 0, 1, 2};
    static constexpr int kEnvelopeCells = 5 * kBands;  // 20

    // Advance one frame from recorder truth. Evidence time belongs to the
    // interval BETWEEN two samples, so both endpoints must have observable
    // head + lead-hand poses. A reacquisition sample re-anchors observation
    // but cannot retroactively prove the preceding interval was tracked.
    void update(float dt, const TrackingFrame& frame) {
        const bool observable = frame.headsetTracked && frame.rightControllerTracked;
        const bool observedInterval = observable && m_previousObservable;
        m_previousObservable = observable;
        if (!observedInterval) return;
        if (!std::isfinite(dt)) return;
        dt = dt < 0.0f ? 0.0f : (dt > kMaxFrameDt ? kMaxFrameDt : dt);
        if (dt <= 0.0f) return;

        // Preserve the provenance of accumulated evidence, not just the
        // current frame. Unknown sources remain explicitly unlabelled.
        m_sourceMask |= isKnownTrackingSourceKind(frame.sourceKind)
            ? static_cast<uint8_t>(1u << frame.sourceKind) : uint8_t{0x10};

        const glm::vec3 head = posePosition(frame.headsetPose);
        m_lastHead    = head;
        m_lastHeadYaw = BodyPosture::headYawRadians(frame.headsetPose);
        m_trackedSeconds += dt;

        // Head-relative, then into the shared body frame. This uses the same
        // yaw convention as live prompt selection, so a turned player's
        // lateral reach cannot be classified differently by grid and HUD.
        const glm::vec3 local = BodyPosture::headRelativeOffset(
            frame.headsetPose, frame.rightControllerPose);

        const auto cell = ReachGridGeometry::classify(local);
        if (!cell) return;
        m_dwell[cell->sector][cell->band] += dt;
    }

    // A source hand-off can leave individually valid endpoint poses in two
    // unrelated coordinate spaces. The next accepted sample is therefore an
    // anchor, not a measured interval, even when tracking remains "true".
    void breakKinematicContinuity() noexcept { m_previousObservable = false; }

    // The least-visited cell of the front training envelope, as a
    // world-space direction from the head. Invalid until anything tracked;
    // confidence ramps with observed time so consumers can fade the bias in.
    // Deterministic: ties break toward the earliest envelope cell.
    ReachFocusHint focusHint() const {
        ReachFocusHint hint;
        if (m_trackedSeconds <= 0.0f) return hint;

        // Front envelope only (kEnvelopeSectors — see the note at its
        // definition for why the back sectors are excluded).
        int bestSector = 0, bestBand = 1;
        float bestDwell = 1.0e9f;
        for (int si = 0; si < 5; ++si) {
            for (int b = 0; b < kBands; ++b) {
                const float dwell = m_dwell[kEnvelopeSectors[si]][b];
                if (dwell < bestDwell) {
                    bestDwell  = dwell;
                    bestSector = kEnvelopeSectors[si];
                    bestBand   = b;
                }
            }
        }
        if (bestDwell >= kVisitedSeconds) return hint;  // envelope well covered

        // Cell centroid direction in the grid frame, rotated back to world
        // with R_y(-yaw) — the exact inverse of update()'s R_y(+yaw).
        const glm::vec3 local = ReachGridGeometry::centroidDirection(
            static_cast<uint8_t>(bestSector), static_cast<uint8_t>(bestBand));
        const float c = std::cos(m_lastHeadYaw);
        const float s = std::sin(m_lastHeadYaw);

        hint.direction  = glm::vec3(c * local.x - s * local.z,
                                    local.y,
                                    s * local.x + c * local.z);
        hint.head       = m_lastHead;
        hint.confidence = glm::clamp(m_trackedSeconds / kWarmupSeconds, 0.0f, 1.0f);
        hint.valid      = true;
        hint.sector     = static_cast<uint8_t>(bestSector);
        hint.band       = static_cast<uint8_t>(bestBand);
        return hint;
    }

    float trackedSeconds() const { return m_trackedSeconds; }
    bool evidenceSufficient() const { return m_trackedSeconds >= kVerdictSeconds; }
    float dwellSeconds(int sector, int band) const { return m_dwell[sector][band]; }

    // Coverage queries over the same front envelope the hint searches —
    // grid knowledge stays with the grid, so the persistence layer never
    // re-derives which cells count. A cell is "covered" past
    // kVisitedSeconds of dwell, mirroring focusHint()'s visited test.
    int envelopeDeadCellCount() const {
        int dead = 0;
        for (int si = 0; si < 5; ++si) {
            for (int b = 0; b < kBands; ++b) {
                if (m_dwell[kEnvelopeSectors[si]][b] < kVisitedSeconds) ++dead;
            }
        }
        return dead;
    }
    float envelopeCoverage01() const {
        return static_cast<float>(kEnvelopeCells - envelopeDeadCellCount()) /
               static_cast<float>(kEnvelopeCells);
    }

    [[nodiscard]] ReachExplorationModel explorationModel() const noexcept {
        static_assert(kBands == ReachExplorationModel::kBands);
        static_assert(kEnvelopeCells == ReachExplorationModel::kCells);
        ReachExplorationModel model;
        model.available = m_trackedSeconds > 0.0f;
        model.ready = evidenceSufficient();
        model.sourceMask = m_sourceMask;
        for (int b = 0; b < kBands; ++b) {
            for (int si = 0; si < ReachExplorationModel::kSectorsPerBand; ++si) {
                if (m_dwell[kEnvelopeSectors[si]][b] >= kVisitedSeconds)
                    model.coveredMask |= uint32_t{1} <<
                        (b * ReachExplorationModel::kSectorsPerBand + si);
            }
        }
        return model;
    }

private:
    float m_dwell[kSectors][kBands] = {};
    float m_trackedSeconds = 0.0f;
    float m_lastHeadYaw    = 0.0f;
    glm::vec3 m_lastHead{0.0f};
    bool m_previousObservable = false;
    uint8_t m_sourceMask = 0;
};

}  // namespace mdojo
