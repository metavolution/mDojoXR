#pragma once

// mGFX submission adapter for the standalone Quest HUD.
// Semantic priority, formatting, and bounded layout live in
// QuestHudComposition.h; this file realizes only visual tone and draw calls.

#include "mgfx/Drawable.h"
#include "render/QuestHudLayout.h"

namespace mdojo {

[[nodiscard]] inline mgfx::math::vec4 questHudToneColor(QuestHudTone tone) noexcept {
    switch (tone) {
        case QuestHudTone::Primary:
            return {0.92f, 0.98f, 1.0f, 1.0f};
        case QuestHudTone::Stats:
            return {0.76f, 0.90f, 0.96f, 1.0f};
        case QuestHudTone::StatsDamaged:
            return {1.0f, 0.54f, 0.44f, 1.0f};
        case QuestHudTone::StatsCritical:
            return {1.0f, 0.30f, 0.22f, 1.0f};
        case QuestHudTone::Health:
            return hud::kHpColor;
        case QuestHudTone::Energy:
            return hud::kEnergyColor;
        case QuestHudTone::EnergyEmpty:
            return hud::kEnergyEmptyColor;
        case QuestHudTone::RecordingWarning:
            return {1.0f, 0.45f, 0.35f, 1.0f};
        case QuestHudTone::TrackingWarning:
            return {1.0f, 0.55f, 0.35f, 1.0f};
        case QuestHudTone::Recovery:
            return {0.45f, 0.92f, 1.0f, 1.0f};
        case QuestHudTone::EnergyWarning:
            return {1.0f, 0.86f, 0.42f, 1.0f};
        case QuestHudTone::Success:
        case QuestHudTone::ReachPhase:
            return {0.55f, 1.0f, 0.75f, 1.0f};
        case QuestHudTone::FocusReach:
            return {0.58f, 1.0f, 0.78f, 1.0f};
        case QuestHudTone::Threat:
            return {1.0f, 0.66f, 0.42f, 1.0f};
        case QuestHudTone::Charge:
        case QuestHudTone::DefensePhase:
            return {1.0f, 0.82f, 0.46f, 1.0f};
        case QuestHudTone::ReturnShot:
            return {0.48f, 0.88f, 1.0f, 1.0f};
        case QuestHudTone::ResearchExercise:
            return {0.54f, 0.96f, 0.98f, 1.0f};
        case QuestHudTone::ExerciseSelection:
            return {0.64f, 0.98f, 0.90f, 1.0f};
        case QuestHudTone::MeleeRev:
            return {1.0f, 0.91f, 0.48f, 1.0f};
        case QuestHudTone::MeleeDash:
            return {1.0f, 0.38f, 0.29f, 1.0f};
        case QuestHudTone::MeleeStopped:
            return {0.76f, 0.52f, 1.0f, 1.0f};
        case QuestHudTone::ArcadeCut:
            return {0.35f, 1.0f, 0.87f, 1.0f};
        case QuestHudTone::MixedPhase:
        case QuestHudTone::FocusSmoothness:
            return {0.62f, 0.90f, 1.0f, 1.0f};
        case QuestHudTone::MovementPrompt:
            return {0.72f, 1.0f, 0.82f, 1.0f};
        case QuestHudTone::FocusSymmetry:
            return {0.86f, 0.78f, 1.0f, 1.0f};
        case QuestHudTone::ControlHint:
            return {0.68f, 0.82f, 0.90f, 1.0f};
    }
    return {1.0f, 1.0f, 1.0f, 1.0f};
}

// A slow highlight makes active combat cues easier to distinguish without
// changing their text, alpha, draw count, or the authoritative combat state.
// Source time keeps the presentation deterministic for replay and recovery.
[[nodiscard]] inline mgfx::math::vec4 questHudAnimatedToneColor(
    QuestHudTone tone, double sourceElapsedSeconds) noexcept {
    auto color = questHudToneColor(tone);
    if ((tone != QuestHudTone::Threat && tone != QuestHudTone::Charge &&
         tone != QuestHudTone::MeleeDash) || !std::isfinite(sourceElapsedSeconds)) {
        return color;
    }
    constexpr double kPeriodSeconds = 1.6;
    constexpr double kTau = 6.2831853071795864769;
    const double phase = std::fmod(sourceElapsedSeconds, kPeriodSeconds) * (kTau / kPeriodSeconds);
    const float highlight = 0.14f * static_cast<float>((1.0 - std::cos(phase)) * 0.5);
    color.r += (1.0f - color.r) * highlight;
    color.g += (1.0f - color.g) * highlight;
    color.b += (1.0f - color.b) * highlight;
    return color;
}

template <typename Draw, typename MeasureText>
inline void drawQuestHud(Draw& draw,
                         const QuestHudComposition& composition,
                         std::uint32_t outputWidth, std::uint32_t outputHeight,
                         MeasureText&& measureText, double sourceElapsedSeconds = 0.0) {
    if (outputWidth == 0 || outputHeight == 0) return;
    // The bright dojo and emissive combat cues can wash out lightly colored
    // text. A proportionally scaled dark silhouette preserves legibility without a
    // backdrop mesh, shader, additional pass or per-frame resource creation.
    // Three bounded lines => at most six desktop submissions or twelve per-eye
    // ViewLocal submissions across stereo XR (worst-case 1,524 glyphs:
    // 2 eyes * 2 * 3 * 127), inside TextPass's 4,096-glyph and 256-call
    // admission. Keep all text in the existing overlay pass.
    constexpr mgfx::math::vec4 kBackdropPill{0.008f, 0.016f, 0.028f, 0.54f};
    constexpr mgfx::math::vec4 kContrastShadow{0.004f, 0.008f, 0.014f, 0.96f};
    const auto submitRect = [&draw](mgfx::math::vec2 origin, mgfx::math::vec2 size,
                                    const mgfx::math::vec4& color) {
        if constexpr (requires {
                          draw.frameViews();
                          draw.drawOverlayRectForView(0u, origin, size, color);
                      }) {
            const auto& views = draw.frameViews();
            if (views.layout == mgfx::PresentationLayout::XR) {
                for (std::uint32_t viewSlot = 0; viewSlot < views.count; ++viewSlot) {
                    (void)draw.drawOverlayRectForView(viewSlot, origin, size, color);
                }
                return;
            }
        }
        if constexpr (requires { draw.drawOverlayRect(origin, size, color); }) {
            draw.drawOverlayRect(origin, size, color);
        }
    };
    const auto submitText = [&draw](std::string_view text, mgfx::math::vec2 anchor,
                                    float size, const mgfx::math::vec4& color) {
        if constexpr (requires {
                          draw.frameViews();
                          draw.drawTextForView(0u, text, anchor, size, color);
                      }) {
            const auto& views = draw.frameViews();
            if (views.layout == mgfx::PresentationLayout::XR) {
                for (std::uint32_t viewSlot = 0; viewSlot < views.count; ++viewSlot) {
                    (void)draw.drawTextForView(viewSlot, text, anchor, size, color);
                }
                return;
            }
        }
        draw.drawText(text, anchor, size, color);
    };
    for (std::size_t i = 0; i < composition.lineCount; ++i) {
        const QuestHudLine& line = composition.lines[i];
        if (line.text[0] == '\0') continue;
        const auto bounds = measureText(line.text.data());
        const auto placement = questHudPlacement(line, outputWidth, outputHeight, bounds);
        if (placement.size <= 0.0f) continue;
        if (bounds && bounds->hasInk && std::isfinite(bounds->left) &&
            std::isfinite(bounds->right) && bounds->right > bounds->left) {
            const float inkLeft = placement.x + bounds->left * placement.size;
            const float inkRight =
                placement.x + bounds->right * placement.size + placement.shadowOffset;
            const float padX = 0.28f * placement.size;
            const float padTop = 0.10f * placement.size;
            const float padBottom = 0.16f * placement.size + placement.shadowOffset;
            submitRect({inkLeft - padX, placement.y - padTop},
                       {(inkRight - inkLeft) + 2.0f * padX,
                        placement.size + padTop + padBottom},
                       kBackdropPill);
        }
        submitText(line.text.data(),
                   {placement.x + placement.shadowOffset,
                    placement.y + placement.shadowOffset},
                   placement.size, kContrastShadow);
        submitText(line.text.data(), {placement.x, placement.y}, placement.size,
                   questHudAnimatedToneColor(line.tone, sourceElapsedSeconds));
    }
}

}  // namespace mdojo
