#pragma once

// Live, in-session achievement tracking + the HUD banner that announces a
// fresh unlock. Extracted from DojoApp so the frame loop reads as one call.
//
// EDUCATIONAL NOTE — why accumulate live instead of evaluating once at exit:
// evaluateAchievements() (persistence/SessionAchievements.h) is a pure
// function of the *current* summaries, but its conditions are not monotonic.
// Flawless, for example, requires hitsTaken == 0 — which can be true at
// minute one, then false forever after the first hit. A player who
// meaningfully engaged before that hit genuinely earned it; an exit-time
// re-evaluation would silently take it back. The semantically correct (and
// simpler) session rule is "ever true this session": run the same pure
// evaluator every frame against the in-progress summaries and latch each id
// the first time it appears. Latching also gives the HUD a precise unlock
// *moment* to announce — a set-difference is exactly "what just happened".
//
// Header-only and Vulkan-free, like the evaluator it drives, so the latch
// semantics are testable headless (tests/achievement_tracker_contract.cpp).

#include <cstdint>
#include <cstdio>

#include "gameplay/GameSystem.h"
#include "movement/MovementCoverage.h"
#include "persistence/SessionAchievements.h"

namespace mdojo {

class AchievementTracker {
public:
    // How long a fresh unlock stays on screen. One banner slot is enough:
    // a newer unlock simply replaces the current text and restarts the
    // timer, which reads better than a queue that lags the action.
    static constexpr float kBannerSeconds = 3.0f;

    // Fold this frame's gameplay state in. `combat`/`movement` are the
    // in-progress summaries; the caller stamps frames/duration first because
    // one achievement threshold (kRangeAchievementMinSeconds) reads
    // durationSeconds. `dt` ages the banner. Pure over its inputs plus the
    // latched state — no I/O, no clock reads.
    void update(const SessionSummary& combat, const MovementSummary& movement, float dt) {
        const AchievementSet nowTrue = evaluateAchievements(combat, movement);
        for (std::size_t i = 0; i < nowTrue.count; ++i) {
            if (m_unlocked.has(nowTrue.ids[i])) continue;   // latched: once earned, kept
            m_unlocked.add(nowTrue.ids[i]);
            std::snprintf(m_bannerText, sizeof(m_bannerText),
                          "ACHIEVEMENT: %s", achievementLabel(nowTrue.ids[i]));
            m_bannerSecondsLeft = kBannerSeconds;
        }
        if (m_bannerSecondsLeft > 0.0f) m_bannerSecondsLeft -= dt;
    }

    // Everything earned so far this session ("ever true"), for the HUD and
    // for the exit-time sidecar/career write.
    const AchievementSet& unlocked() const { return m_unlocked; }

    bool bannerVisible() const { return m_bannerSecondsLeft > 0.0f; }
    const char* bannerText() const { return m_bannerText; }

private:
    AchievementSet m_unlocked;
    char  m_bannerText[64] = {};
    float m_bannerSecondsLeft = 0.0f;
};

}  // namespace mdojo
