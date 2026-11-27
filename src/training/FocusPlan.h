#pragma once

// Value vocabulary for one already-resolved cross-session training focus.
//
// Keep this separate from TrainingFocus.h's CareerProfile interpretation and
// live movement-progress helpers. Composition, session planning, host config,
// and finalization only need the stable result; they should not inherit the
// persistence and movement-analysis machinery that produced it.

#include <cstddef>
#include <cstdint>
#include <string>

#include "movement/SessionGrade.h"

namespace mdojo {

// Per-pillar training emphasis in [0,1]. 0 = authored/default behavior;
// 1 = strongest admitted extra bias for that pillar.
struct FocusEmphasis {
    float reach = 0.0f;
    float symmetry = 0.0f;
    float smoothness = 0.0f;
};

enum class FocusPlanState : std::uint8_t {
    WarmUp,
    Baseline,
    Recalibrate,
    Confirmed,
};

[[nodiscard]] inline constexpr const char* trainingFocusPlanStateName(
    FocusPlanState state) noexcept {
    switch (state) {
        case FocusPlanState::WarmUp: return "warm-up";
        case FocusPlanState::Baseline: return "baseline";
        case FocusPlanState::Recalibrate: return "recalibrate";
        case FocusPlanState::Confirmed: return "confirmed";
    }
    return "baseline";
}

// Stable provenance vocabulary; deliberately distinct from HUD/coaching prose.
[[nodiscard]] inline constexpr const char* trainingFocusContextName(
    SessionGrade::Focus focus) noexcept {
    switch (focus) {
        case SessionGrade::Focus::ReachCoverage: return "reach";
        case SessionGrade::Focus::Symmetry: return "symmetry";
        case SessionGrade::Focus::Smoothness: return "smoothness";
        case SessionGrade::Focus::Balanced: return "balanced";
    }
    return "balanced";
}

inline constexpr std::size_t kFocusTitleCap = 24;

struct FocusPlan {
    SessionGrade::Focus focus = SessionGrade::Focus::Balanced;
    char title[kFocusTitleCap] = {};          // e.g. "FOCUS: REACH"
    std::string directive;                    // session-opening coaching line
    FocusEmphasis emphasis;                   // bounded game-rule bias
    FocusPlanState state = FocusPlanState::Baseline;
    float strength01 = 0.0f;                  // evidence-backed intensity
    bool warmUp = false;
    bool hasConfirmedFocus = false;
    std::uint32_t sessionNumber = 1;          // 1-based upcoming session index
};

}  // namespace mdojo
