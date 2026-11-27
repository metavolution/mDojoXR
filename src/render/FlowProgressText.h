#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "gameplay/wellness/FlowProgressModel.h"

namespace mdojo {

// Both HUDs use bounded ASCII and the same exercise vocabulary. Fail closed
// on truncation rather than submitting a partial action or completion claim.
[[nodiscard]] inline bool formatFlowProgress(
    const FlowProgressModel& model, char* text, std::size_t capacity) noexcept {
    if (text == nullptr || capacity == 0) return false;
    text[0] = '\0';
    if (!model.available) return false;

    int written;
    if (model.complete) {
        written = std::snprintf(text, capacity, "FLOW COMPLETE: %u CYCLES + HOLDS",
                                model.completedCycles);
    } else {
        char cycle[32];
        if (model.cycleGoal > 0)
            std::snprintf(cycle, sizeof(cycle), "CYCLE %u/%u", model.cycleIndex, model.cycleGoal);
        else
            std::snprintf(cycle, sizeof(cycle), "CYCLE %u", model.cycleIndex);
        if (model.holding) {
            const float progress = std::isfinite(model.holdProgress01)
                ? std::clamp(model.holdProgress01, 0.0f, 1.0f) : 0.0f;
            written = std::snprintf(text, capacity, "%s | HOLD %s%u%%", cycle,
                                    flowHoldPaused(model) ? "PAUSED " : "",
                                    static_cast<unsigned>(100.0f * progress));
        } else {
            written = std::snprintf(text, capacity, "%s | STATION %u/%u", cycle,
                                    model.stationNumber, model.stationCount);
        }
    }
    if (written < 0 || static_cast<std::size_t>(written) >= capacity) {
        text[0] = '\0';
        return false;
    }
    return true;
}

[[nodiscard]] inline bool formatFlowNextAction(
    const FlowProgressModel& model, char* text, std::size_t capacity) noexcept {
    if (text == nullptr || capacity == 0) return false;
    text[0] = '\0';
    if (!model.available || model.complete) return false;
    const char* action;
    if (model.holding && model.finalHold)
        action = "FLOW COMPLETE";
    else if (model.nextIsHold)
        action = model.bilateralHold ? "HOLD BOTH HANDS STILL" : "HOLD STILL AT CENTRE";
    else
        action = flowStationLabel(model.nextStation);
    if (action[0] == '\0') return false;
    const int written = std::snprintf(text, capacity, "THEN: %s", action);
    if (written < 0 || static_cast<std::size_t>(written) >= capacity) {
        text[0] = '\0';
        return false;
    }
    return true;
}

// Immediate mode-owned corrections replace the route preview; normal observed
// stillness keeps that preview. No tracking or physical-motion policy lives here.
[[nodiscard]] inline bool formatFlowGuidance(
    const FlowProgressModel& model, char* text, std::size_t capacity) noexcept {
    if (text == nullptr || capacity == 0) return false;
    text[0] = '\0';
    if (!model.available || model.complete) return false;
    const char* instruction = nullptr;
    if (model.holding) {
        switch (model.holdGuidance) {
            case FlowHoldGuidance::None:
            case FlowHoldGuidance::Acquiring: instruction = "PAUSED: ACQUIRING STILLNESS"; break;
            case FlowHoldGuidance::Turning: instruction = "PAUSED: FINISH TURNING"; break;
            case FlowHoldGuidance::HeadLost: instruction = "PAUSED: HEAD TRACKING LOST"; break;
            case FlowHoldGuidance::SaberLost: instruction = "PAUSED: SABER TRACKING LOST"; break;
            case FlowHoldGuidance::OffHandLost: instruction = "PAUSED: LEFT TRACKING LOST"; break;
            case FlowHoldGuidance::RaiseOffHand: instruction = "NOW: RAISE OFFHAND"; break;
            case FlowHoldGuidance::ReturnToCentre: instruction = "NOW: RETURN TO CENTRE"; break;
            case FlowHoldGuidance::SteadySaber: instruction = "NOW: STEADY SABER"; break;
            case FlowHoldGuidance::SteadyOffHand: instruction = "NOW: STEADY OFFHAND"; break;
            case FlowHoldGuidance::SteadyBoth: instruction = "NOW: STEADY BOTH HANDS"; break;
            case FlowHoldGuidance::Holding: break;
            default: return false;
        }
    } else if (model.waitingForOffHand) {
        instruction = "NOW: RAISE OFFHAND";
    }
    if (instruction == nullptr) return formatFlowNextAction(model, text, capacity);
    const int written = std::snprintf(text, capacity, "%s", instruction);
    if (written < 0 || static_cast<std::size_t>(written) >= capacity) {
        text[0] = '\0';
        return false;
    }
    return true;
}

} // namespace mdojo
