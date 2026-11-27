#pragma once

#include <numbers>
#include <optional>
#include <stdexcept>
#include <string_view>
#include "tracking/MockQuestViewPose.h"

namespace mdojo {

// Product-owned diagnostic cases. Tracking consumes only the resolved yaw;
// presentation applies it to its own recorded stereo recipe. No live pose override.
// Acquire the normal forward room/encounter anchor, then turn before the
// 180-frame warmup ends (2.5 s at the fixed 72 Hz input clock).
inline constexpr double kQuestDiagnosticViewSettleSeconds = 1.0;

enum class QuestDiagnosticView { Legacy, Front, Rear, Left, Right, Ceiling, Floor, Botany, Emission };

[[nodiscard]] constexpr bool questDiagnosticSpatialView(QuestDiagnosticView view) {
    return view == QuestDiagnosticView::Ceiling || view == QuestDiagnosticView::Floor ||
        view == QuestDiagnosticView::Botany || view == QuestDiagnosticView::Emission;
}

[[nodiscard]] constexpr MockQuestViewPose questDiagnosticPose(QuestDiagnosticView view) {
    switch (view) {
        case QuestDiagnosticView::Ceiling: return {1.1f, 1.7f, 0, 0};
        case QuestDiagnosticView::Floor: return {-.55f, .85f, 0, 0};
        case QuestDiagnosticView::Botany: return {-.2f, 1.4f, 4.f, -3.f};
        case QuestDiagnosticView::Emission: return {0, 2.5f, 5.f, -7.f};
        default: return {};
    }
}

[[nodiscard]] constexpr std::string_view questDiagnosticViewName(QuestDiagnosticView view) {
    switch (view) {
        case QuestDiagnosticView::Legacy: return "legacy";
        case QuestDiagnosticView::Front: return "front";
        case QuestDiagnosticView::Rear: return "rear";
        case QuestDiagnosticView::Left: return "left";
        case QuestDiagnosticView::Right: return "right";
        case QuestDiagnosticView::Ceiling: return "ceiling";
        case QuestDiagnosticView::Floor: return "floor";
        case QuestDiagnosticView::Botany: return "botany";
        case QuestDiagnosticView::Emission: return "emission";
    }
    throw std::invalid_argument("invalid Quest diagnostic view");
}

[[nodiscard]] constexpr std::optional<float> questDiagnosticHeadYaw(QuestDiagnosticView view) {
    switch (view) {
        case QuestDiagnosticView::Legacy: return std::nullopt;
        case QuestDiagnosticView::Front: return 0.0f;
        case QuestDiagnosticView::Ceiling: return 0.0f;
        case QuestDiagnosticView::Floor: return 0.0f;
        case QuestDiagnosticView::Rear: return std::numbers::pi_v<float>;
        // OpenXR forward is -Z: positive yaw looks toward -X (left).
        case QuestDiagnosticView::Left: return std::numbers::pi_v<float> * 0.5f;
        case QuestDiagnosticView::Right: return -std::numbers::pi_v<float> * 0.5f;
        case QuestDiagnosticView::Botany: return -std::numbers::pi_v<float> * 0.5f;
        case QuestDiagnosticView::Emission: return -std::numbers::pi_v<float> * 0.5f;
    }
    throw std::invalid_argument("invalid Quest diagnostic view");
}

} // namespace mdojo
