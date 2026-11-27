#pragma once

#include <cstdint>

namespace mdojo {

enum class FlowStation : std::uint8_t {
    Centre,
    Overhead,
    Low,
    WideLeft,
    WideRight,
};

[[nodiscard]] inline const char* flowStationLabel(FlowStation station) noexcept {
    switch (station) {
        case FlowStation::Centre: return "CENTRE";
        case FlowStation::Overhead: return "REACH OVERHEAD";
        case FlowStation::Low: return "LOW GUARD";
        case FlowStation::WideLeft: return "WIDE LEFT";
        case FlowStation::WideRight: return "WIDE RIGHT";
    }
    return "";
}

// FlowGuideMode determines this once in its completed hold step. Presentation
// must not infer hand speed, tracking continuity or hold acceptance again.
enum class FlowHoldGuidance : std::uint8_t {
    None, Acquiring, Holding, Turning, HeadLost, SaberLost, OffHandLost,
    RaiseOffHand, ReturnToCentre, SteadySaber, SteadyOffHand, SteadyBoth,
};

// Completed-step exercise facts, copied into SessionReadView. A cycle earns
// completion only after its stillness hold, not after the eighth station.
// This value owns no clock, counters, scoring, or tracking inference.
struct FlowProgressModel {
    bool available = false;
    bool complete = false;
    bool holding = false;
    bool bilateralHold = false;
    bool nextIsHold = false;
    bool finalHold = false;
    bool waitingForOffHand = false;
    FlowHoldGuidance holdGuidance = FlowHoldGuidance::None;
    std::uint32_t completedCycles = 0;
    std::uint32_t cycleGoal = 0; // Zero means an open-ended session.
    std::uint32_t cycleIndex = 0;
    std::uint32_t stationNumber = 0; // One-based active station; final station during hold.
    std::uint32_t stationCount = 0;
    FlowStation nextStation = FlowStation::Centre;
    float holdProgress01 = 0.0f;
};

[[nodiscard]] inline bool flowHoldPaused(const FlowProgressModel& model) noexcept {
    return model.available && model.holding && !model.complete &&
        model.holdGuidance != FlowHoldGuidance::Holding;
}

// A current correction or continuity pause is more useful than a future route
// preview or a generic analytics nudge. This classifies completed facts only.
[[nodiscard]] inline bool flowNeedsCurrentGuidance(const FlowProgressModel& model) noexcept {
    return model.available && !model.complete &&
        (model.waitingForOffHand ||
         (model.holding && model.holdGuidance != FlowHoldGuidance::Holding));
}

} // namespace mdojo
