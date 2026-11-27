#pragma once

// HandStepTracker — the one shared answer to "how far did this hand REALLY
// move since last frame?" over recorder truth.
//
// Three analytics/rules layers grew the same three guards independently
// (MovementCoverage's per-hand travel, FlowQuality's velocity chain,
// FlowGuideMode's stillness hold) before this component earned its place —
// the same three-real-consumers rule that earned buildCombatInput and the
// GameSystem substrate their seams. It deliberately does LESS than any
// consumer: no dt, no velocity, no policy — just trustworthy per-frame
// displacement, so each layer keeps its own meaning of the number.
//
// EDUCATIONAL — why raw tracking deltas need exactly three guards before
// they may be treated as human motion:
//  1. ANCHOR   — the first tracked sample after start (or after any gap)
//                has no predecessor; there is no step yet, only a place to
//                measure the next one from.
//  2. DROPOUT  — an untracked hand breaks continuity: the re-acquire jump
//                afterwards is where tracking RESUMED, not where the hand
//                travelled. Pause, don't penalise.
//  3. TELEPORT — a step longer than kMaxStepM in one frame (0.5 m at 60 Hz
//                would be a 30 m/s hand) is a tracking glitch; re-anchor at
//                the new position and report nothing.
// Every consumer that skips one of these guards eventually reports fiction:
// travel inflated by re-acquire jumps, "smoothness" dominated by glitch
// spikes, or a stillness hold broken by a hiccup the player never made.

#include <glm/glm.hpp>

namespace mdojo {

class HandStepTracker {
public:
    // Per-frame step longer than this is a glitch, not motion. Referenced
    // (not copied) by consumers so the teleport boundary stays one value.
    static constexpr float kMaxStepM = 0.5f;

    // Advance one frame. Returns true and writes the per-frame displacement
    // only when it is trustworthy motion: tracked this frame AND last frame,
    // and within the teleport clamp. On a teleport the anchor still advances
    // (so the next quiet frame measures from the new position), matching the
    // behavior all three original sites had converged on.
    bool step(bool tracked, const glm::vec3& position, glm::vec3& delta) {
        if (!tracked) {
            m_anchored = false;
            return false;
        }
        if (!m_anchored) {
            m_prev     = position;
            m_anchored = true;
            return false;
        }
        delta  = position - m_prev;
        m_prev = position;
        return glm::length(delta) <= kMaxStepM;
    }

    // Break continuity explicitly — for consumers that only measure inside
    // one phase of their own state machine (e.g. a hold), so a step never
    // silently spans frames the consumer wasn't looking at.
    void invalidate() { m_anchored = false; }

private:
    glm::vec3 m_prev{0.0f};
    bool      m_anchored = false;
};

}  // namespace mdojo
