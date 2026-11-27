#pragma once

// SanctuaryFocusHarmony — deterministic bridge between the player's cross-session
// movement training thread (`FocusPlan`) and `Room03B2` (`Procedural 2B.2`)
// living-sanctuary aesthetics & motion recipes (`room03b2::Recipe`).
//
// Design principles (aligned with `docu/project-vision.txt` & `TrainingFocus.h`):
//   1. One-way, pure, deterministic derivation: `FocusPlan` + base `room03b2::Recipe`
//      -> harmonized `room03b2::Recipe`. No RNG, no IO, no hidden global state.
//   2. Provenance & identity honesty: `seed` and `explicitTier` on the base recipe
//      are preserved untouched, and every harmonized recipe is guaranteed to
//      serialize to a canonical `procedural2B://room03b2?...` URI that round-trips
//      through `room03b2::parse(...)` with zero loss.
//   3. Meaningful somatic-environmental correspondence:
//      - `ReachCoverage`: opens peripheral horizon (`openFrontPortal` when strength >= 0.5),
//        raises `featureDensity` and `wind`, and uses `PulsePath::Loop` to invite
//        expansive reach into outer zones.
//      - `Symmetry`: drives architectural `symmetry` toward `1.0`, selects
//        bidirectional `PulsePath::PingPong` (out-and-back soliton return), and
//        balances `warmth` (`0.50`) for bilateral equilibrium.
//      - `Smoothness`: boosts `organicCurvature` toward `0.90`, calms `speed` and
//        `wind` for unhurried continuous arcs, and warms the court (`warmth` -> `0.75`).
//      - `Balanced` (Confirmed Flow): elevates `emissiveActivity` and `intensity`
//        harmoniously to celebrate well-rounded mastery.
//      - `WarmUp` / `Baseline` / `Recalibrate`: gentle, grounded court (`warmth=0.65`,
//        `speed=0.85`, `breathing=true`, `pulse=true`) that welcomes natural movement.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/Room03b2RecipeGrammar.h"
#include "gameplay/wellness/FlowProgressModel.h"
#include "persistence/BoundedFormat.h"
#include "render/ReachExplorationHint.h"
#include "render/SpatialCoachingIntent.h"
#include "training/FocusPlan.h"
#include "training/TrainingFocus.h"

namespace mdojo {

enum class SanctuaryMoodPreset : std::uint8_t {
    DawnZen,
    MirrorBalance,
    SilkRiver,
    HorizonReach,
};

struct SanctuaryMoodDescriptor {
    std::string_view name;
    SanctuaryMoodPreset preset;
    room03b2::WorldKind worldKind;
    float density;
    float warmth;
    float curvature;
    float symmetry;
    float patina;
    float emission;
    float wind;
    float intensity;
    float speed;
    bool openFrontPortal;
    room03b2::PulsePath pulsePath;
};

inline constexpr std::array<SanctuaryMoodDescriptor, 4> kSanctuaryMoodPresets{{
    {"dawn-zen", SanctuaryMoodPreset::DawnZen, room03b2::WorldKind::ZenBotanicalDojo,
     1.0f, 0.75f, 0.65f, 0.80f, 0.40f, 0.45f, 0.20f, 1.0f, 0.80f, false, room03b2::PulsePath::Loop},
    {"mirror-balance", SanctuaryMoodPreset::MirrorBalance, room03b2::WorldKind::BioCyberBlend,
     1.0f, 0.50f, 0.50f, 1.00f, 0.35f, 0.70f, 0.25f, 1.15f, 1.00f, false, room03b2::PulsePath::PingPong},
    {"silk-river", SanctuaryMoodPreset::SilkRiver, room03b2::WorldKind::ForestLichtung,
     1.10f, 0.70f, 0.90f, 0.60f, 0.55f, 0.55f, 0.35f, 1.05f, 0.75f, false, room03b2::PulsePath::Loop},
    {"horizon-reach", SanctuaryMoodPreset::HorizonReach, room03b2::WorldKind::RetroHangar,
     1.25f, 0.45f, 0.55f, 0.75f, 0.45f, 0.75f, 0.45f, 1.25f, 1.10f, true, room03b2::PulsePath::PingPong},
}};

namespace sanctuary_harmony_detail {

[[nodiscard]] inline float quantizeHundredths(float value, float lo, float hi) noexcept {
    if (!std::isfinite(value)) return lo;
    const float clamped = std::clamp(value, lo, hi);
    const float rounded = std::round(clamped * 100.0f) * 0.01f;
    return std::clamp(rounded == 0.0f ? 0.0f : rounded, lo, hi);
}

[[nodiscard]] inline float lerpQuantized(float a, float b, float t, float lo, float hi) noexcept {
    const float s = std::clamp(std::isfinite(t) ? t : 0.0f, 0.0f, 1.0f);
    return quantizeHundredths(a + (b - a) * s, lo, hi);
}

}  // namespace sanctuary_harmony_detail

[[nodiscard]] inline std::optional<room03b2::Recipe> resolveSanctuaryMoodPreset(
    std::string_view name,
    std::uint64_t seed = 0x2B00D0102026ull) noexcept {
    for (const auto& d : kSanctuaryMoodPresets) {
        if (d.name == name) {
            room03b2::Recipe r{};
            r.worldKind = d.worldKind;
            r.seed = seed;
            r.featureDensity = d.density;
            r.warmth = d.warmth;
            r.organicCurvature = d.curvature;
            r.symmetry = d.symmetry;
            r.patina = d.patina;
            r.emissiveActivity = d.emission;
            r.morphologyComplexity = 1u;
            r.starfield = true;
            r.openFrontPortal = d.openFrontPortal;
            r.animate = true;
            r.breathing = true;
            r.pulse = true;
            r.wind = d.wind;
            r.intensity = d.intensity;
            r.speed = d.speed;
            r.pulsePath = d.pulsePath;
            return r;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline room03b2::Recipe harmonizeSanctuaryRecipe(
    const room03b2::Recipe& base,
    const FocusPlan& plan) noexcept {
    using sanctuary_harmony_detail::lerpQuantized;
    using sanctuary_harmony_detail::quantizeHundredths;

    room03b2::Recipe out = base;
    out.animate = true;
    out.breathing = true;
    out.pulse = true;

    if (!plan.hasConfirmedFocus || plan.state != FocusPlanState::Confirmed) {
        // Unconfirmed states (WarmUp, Baseline, Recalibrate): calm, welcoming court.
        out.warmth = quantizeHundredths(std::max(base.warmth, 0.65f), 0.0f, 1.0f);
        out.organicCurvature = quantizeHundredths(std::max(base.organicCurvature, 0.55f), 0.0f, 1.0f);
        out.wind = quantizeHundredths(std::min(base.wind, 0.25f), 0.0f, 1.0f);
        out.speed = quantizeHundredths(std::min(base.speed, 0.85f), 0.0f, 2.0f);
        out.intensity = quantizeHundredths(std::clamp(base.intensity, 0.85f, 1.0f), 0.0f, 2.0f);
        out.pulsePath = room03b2::PulsePath::Loop;
        return out;
    }

    const float s = std::clamp(
        std::isfinite(plan.strength01) ? plan.strength01 : 0.0f, 0.0f, 1.0f);

    switch (plan.focus) {
        case SessionGrade::Focus::ReachCoverage: {
            const float reach = std::max(s, std::clamp(plan.emphasis.reach, 0.0f, 1.0f));
            out.featureDensity = lerpQuantized(base.featureDensity, 1.35f, reach, 0.1f, 2.0f);
            out.organicCurvature = lerpQuantized(base.organicCurvature, 0.70f, reach, 0.0f, 1.0f);
            out.emissiveActivity = lerpQuantized(base.emissiveActivity, 0.75f, reach, 0.0f, 1.0f);
            out.wind = lerpQuantized(base.wind, 0.55f, reach, 0.0f, 1.0f);
            out.intensity = lerpQuantized(base.intensity, 1.30f, reach, 0.0f, 2.0f);
            out.speed = lerpQuantized(base.speed, 1.15f, reach, 0.0f, 2.0f);
            if (reach >= 0.5f) {
                out.openFrontPortal = true;
                out.starfield = true;
            }
            out.pulsePath = room03b2::PulsePath::Loop;
            break;
        }
        case SessionGrade::Focus::Symmetry: {
            const float sym = std::max(s, std::clamp(plan.emphasis.symmetry, 0.0f, 1.0f));
            out.symmetry = lerpQuantized(base.symmetry, 1.0f, 0.5f + 0.5f * sym, 0.0f, 1.0f);
            out.warmth = lerpQuantized(base.warmth, 0.50f, sym, 0.0f, 1.0f);
            out.emissiveActivity = lerpQuantized(base.emissiveActivity, 0.70f, sym, 0.0f, 1.0f);
            out.intensity = lerpQuantized(base.intensity, 1.20f, sym, 0.0f, 2.0f);
            out.pulsePath = room03b2::PulsePath::PingPong;
            break;
        }
        case SessionGrade::Focus::Smoothness: {
            const float smooth = std::max(s, std::clamp(plan.emphasis.smoothness, 0.0f, 1.0f));
            out.organicCurvature = lerpQuantized(base.organicCurvature, 0.90f, 0.4f + 0.6f * smooth, 0.0f, 1.0f);
            out.warmth = lerpQuantized(base.warmth, 0.75f, smooth, 0.0f, 1.0f);
            out.wind = lerpQuantized(base.wind, 0.18f, smooth, 0.0f, 1.0f);
            out.speed = lerpQuantized(base.speed, 0.70f, smooth, 0.0f, 2.0f);
            out.intensity = lerpQuantized(base.intensity, 1.05f, smooth, 0.0f, 2.0f);
            out.pulsePath = room03b2::PulsePath::Loop;
            break;
        }
        case SessionGrade::Focus::Balanced:
        default: {
            out.warmth = lerpQuantized(base.warmth, 0.60f, 0.5f, 0.0f, 1.0f);
            out.organicCurvature = lerpQuantized(base.organicCurvature, 0.65f, 0.5f, 0.0f, 1.0f);
            out.symmetry = lerpQuantized(base.symmetry, 0.75f, 0.5f, 0.0f, 1.0f);
            out.emissiveActivity = lerpQuantized(base.emissiveActivity, 0.65f, 0.5f, 0.0f, 1.0f);
            out.intensity = lerpQuantized(base.intensity, 1.15f, 0.5f, 0.0f, 2.0f);
            out.pulsePath = room03b2::PulsePath::PingPong;
            break;
        }
    }
    return out;
}

inline constexpr std::size_t kSanctuaryHarmonySummaryCap = 128;

[[nodiscard]] inline bool formatSanctuaryHarmonySummary(
    const FocusPlan& plan,
    const room03b2::Recipe& recipe,
    char* dst,
    std::size_t cap) noexcept {
    const char* focusLabel = plan.hasConfirmedFocus
        ? trainingFocusContextName(plan.focus)
        : trainingFocusPlanStateName(plan.state);
    const char* pulseMode =
        recipe.pulsePath == room03b2::PulsePath::PingPong ? "pingpong" : "loop";
    return formatInto(
        dst, cap,
        "[mdojoxr] sanctuary harmony: focus=%s curvature=%.2f symmetry=%.2f "
        "warmth=%.2f speed=%.2f portal=%u pulsepath=%s",
        focusLabel,
        static_cast<double>(recipe.organicCurvature),
        static_cast<double>(recipe.symmetry),
        static_cast<double>(recipe.warmth),
        static_cast<double>(recipe.speed),
        recipe.openFrontPortal ? 1u : 0u,
        pulseMode);
}

// Pure per-step hot presentation projection (`SanctuaryFrameResonance`).
// Bridges live `SpatialCoachingIntent`, `FocusProgress`, and `ReachExplorationArea`
// into bounded hot presentation controls (`wind`, `intensity`, `speed`, `pulsePath`,
// and normalized sector/elevation bias) without mutating cold geometry or
// affecting deterministic Quest/desktop capture evidence.
struct SanctuaryFrameResonance {
    float wind = 0.25f;
    float intensity = 1.0f;
    float speed = 1.0f;
    room03b2::PulsePath pulsePath = room03b2::PulsePath::Loop;
    SpatialCoachingCue activeCue = SpatialCoachingCue::None;
    float masteryHarmony01 = 0.0f;
    float sectorBias01 = 0.5f;      // 0.0 = left .. 0.5 = center .. 1.0 = right
    float elevationBand01 = 0.33f;  // 0.0 = low .. 1.0 = overhead
    bool hasReachSectorHint = false;
};

// Modulates a `SanctuaryFrameResonance` using completed-step Wellness Flow
// facts (`FlowProgressModel`): during breath-and-hold stillness (`flow.holding`),
// wind and speed progressively quiet down while bioluminescent intensity deepens;
// during station navigation, spatial sector/elevation bias aligns with `flow.nextStation`.
[[nodiscard]] inline SanctuaryFrameResonance applySanctuaryWellnessFlow(
    SanctuaryFrameResonance res,
    const FlowProgressModel& flow,
    bool animate = true) noexcept {
    using sanctuary_harmony_detail::quantizeHundredths;
    if (!animate || !flow.available) return res;

    if (flow.complete) {
        res.wind = quantizeHundredths(res.wind * 0.60f, 0.0f, 1.0f);
        res.speed = quantizeHundredths(res.speed * 0.75f, 0.0f, 2.0f);
        res.intensity = quantizeHundredths(res.intensity + 0.25f, 0.0f, 2.0f);
        res.masteryHarmony01 = 1.0f;
        res.pulsePath = room03b2::PulsePath::PingPong;
        res.sectorBias01 = 0.50f;
        res.elevationBand01 = 0.50f;
        return res;
    }

    if (flow.holding) {
        const float hold01 = std::clamp(
            std::isfinite(flow.holdProgress01) ? flow.holdProgress01 : 0.0f,
            0.0f, 1.0f);
        res.wind = quantizeHundredths(res.wind * (1.0f - 0.50f * hold01), 0.0f, 1.0f);
        res.speed = quantizeHundredths(res.speed * (1.0f - 0.35f * hold01), 0.0f, 2.0f);
        res.intensity = quantizeHundredths(res.intensity + 0.20f * hold01, 0.0f, 2.0f);
        res.masteryHarmony01 =
            quantizeHundredths(std::max(res.masteryHarmony01, hold01), 0.0f, 1.0f);
        if (flow.bilateralHold) {
            res.pulsePath = room03b2::PulsePath::PingPong;
            res.sectorBias01 = 0.50f;
        }
        return res;
    }

    switch (flow.nextStation) {
        case FlowStation::Centre:
            res.sectorBias01 = 0.50f;
            res.elevationBand01 = 0.50f;
            break;
        case FlowStation::Overhead:
            res.sectorBias01 = 0.50f;
            res.elevationBand01 = 1.00f;
            break;
        case FlowStation::Low:
            res.sectorBias01 = 0.50f;
            res.elevationBand01 = 0.00f;
            break;
        case FlowStation::WideLeft:
            res.sectorBias01 = 0.00f;
            res.elevationBand01 = 0.50f;
            break;
        case FlowStation::WideRight:
            res.sectorBias01 = 1.00f;
            res.elevationBand01 = 0.50f;
            break;
    }
    return res;
}

[[nodiscard]] inline SanctuaryFrameResonance resolveSanctuaryFrameResonance(
    const room03b2::Recipe& baseRecipe,
    const SpatialCoachingIntent& coaching,
    const FocusProgress& focusProgress = {},
    std::optional<ReachExplorationArea> reachHint = std::nullopt,
    const FlowProgressModel& wellnessFlow = {}) noexcept {
    using sanctuary_harmony_detail::quantizeHundredths;

    SanctuaryFrameResonance res{};
    res.pulsePath = baseRecipe.pulsePath;
    if (!baseRecipe.animate) {
        res.wind = 0.0f;
        res.intensity = quantizeHundredths(baseRecipe.intensity, 0.0f, 2.0f);
        res.speed = 0.0f;
        res.activeCue = SpatialCoachingCue::None;
        return res;
    }

    res.wind = quantizeHundredths(baseRecipe.wind, 0.0f, 1.0f);
    res.intensity = quantizeHundredths(baseRecipe.intensity, 0.0f, 2.0f);
    res.speed = quantizeHundredths(baseRecipe.speed, 0.0f, 2.0f);
    res.activeCue = coaching.cue;

    const float cueStrength = std::clamp(
        std::isfinite(coaching.strength01) ? coaching.strength01 : 0.0f, 0.0f, 1.0f);

    if (reachHint.has_value() &&
        reachHint->band < ReachExplorationModel::kBands &&
        reachHint->sectorSlot < ReachExplorationModel::kSectorsPerBand) {
        res.hasReachSectorHint = true;
        res.sectorBias01 = quantizeHundredths(
            static_cast<float>(reachHint->sectorSlot) /
                static_cast<float>(ReachExplorationModel::kSectorsPerBand - 1),
            0.0f, 1.0f);
        res.elevationBand01 = quantizeHundredths(
            static_cast<float>(reachHint->band) /
                static_cast<float>(ReachExplorationModel::kBands - 1),
            0.0f, 1.0f);
    }

    switch (coaching.cue) {
        case SpatialCoachingCue::SmoothArc:
            // Jerky motion detected: calm the sanctuary's speed and wind to invite smooth flow.
            res.speed = quantizeHundredths(res.speed * (1.0f - 0.25f * cueStrength), 0.0f, 2.0f);
            res.wind = quantizeHundredths(res.wind * (1.0f - 0.30f * cueStrength), 0.0f, 1.0f);
            res.pulsePath = room03b2::PulsePath::Loop;
            break;
        case SpatialCoachingCue::OffHandGuard:
        case SpatialCoachingCue::OffHandMotion:
            // Bilateral prompt: switch to PingPong out-and-back solitons and lift intensity.
            res.pulsePath = room03b2::PulsePath::PingPong;
            res.intensity = quantizeHundredths(res.intensity + 0.15f * cueStrength, 0.0f, 2.0f);
            break;
        case SpatialCoachingCue::TargetReach:
        case SpatialCoachingCue::ReachFocus:
            // Reach prompt: gently lift breeze and intensity toward the cold reach zone.
            res.wind = quantizeHundredths(res.wind + 0.10f * cueStrength, 0.0f, 1.0f);
            res.intensity = quantizeHundredths(res.intensity + 0.10f * cueStrength, 0.0f, 2.0f);
            break;
        case SpatialCoachingCue::None:
        default:
            // When no corrective prompt is active and live focus progress shows high mastery
            // (>= 0.75), reward the player with a subtle mastery glow resonance.
            if (focusProgress.ready && std::isfinite(focusProgress.value01) &&
                focusProgress.value01 > 0.75f) {
                res.masteryHarmony01 = quantizeHundredths(
                    (std::min(focusProgress.value01, 1.0f) - 0.75f) * 4.0f, 0.0f, 1.0f);
                res.intensity = quantizeHundredths(
                    res.intensity + 0.20f * res.masteryHarmony01, 0.0f, 2.0f);
            }
            break;
    }

    return applySanctuaryWellnessFlow(res, wellnessFlow, baseRecipe.animate);
}

// Convenience composition over a completed session step (`SessionReadView`,
// `MovementSummary`, `FocusPlan`, and `SpatialCoachingIntent`): derives
// `FocusProgress` via `measureFocusProgress`, selects the next unexplored
// reach sector via `nextReachExplorationArea`, and blends wellness flow
// (`session.flowProgress`) into one deterministic `SanctuaryFrameResonance`.
[[nodiscard]] inline SanctuaryFrameResonance resolveSessionSanctuaryResonance(
    const room03b2::Recipe& baseRecipe,
    const SessionReadView& session,
    const MovementSummary& movement,
    const FocusPlan& focusPlan,
    const SpatialCoachingIntent& coaching) noexcept {
    const FocusProgress progress = measureFocusProgress(focusPlan, movement);
    const std::optional<ReachExplorationArea> reachHint =
        nextReachExplorationArea(session.reachExploration);
    return resolveSanctuaryFrameResonance(
        baseRecipe, coaching, progress, reachHint, session.flowProgress);
}

// Resolves a complete per-step `SanctuaryFrameResonance` directly from a room
// asset URI (`roomAssetPath`), cross-session `FocusPlan`, and live step facts.
// Returns `std::nullopt` when `roomAssetPath` is not a valid `Room03B2` token/URI.
[[nodiscard]] inline std::optional<SanctuaryFrameResonance>
resolveSanctuaryResonanceForRoomUri(
    std::string_view roomAssetPath,
    const SessionReadView& session,
    const MovementSummary& movement,
    const FocusPlan& focusPlan,
    const SpatialCoachingIntent& coaching) noexcept {
    if (!room03b2::isRoomToken(roomAssetPath)) return std::nullopt;
    const auto baseRecipe = room03b2::parse(roomAssetPath);
    if (!baseRecipe) return std::nullopt;
    const room03b2::Recipe harmonized =
        harmonizeSanctuaryRecipe(*baseRecipe, focusPlan);
    return resolveSessionSanctuaryResonance(
        harmonized, session, movement, focusPlan, coaching);
}

inline constexpr std::size_t kSanctuaryResonanceSummaryCap = 128;

[[nodiscard]] inline bool formatSanctuaryFrameResonance(
    const SanctuaryFrameResonance& res,
    char* dst,
    std::size_t cap) noexcept {
    const char* pulseMode =
        res.pulsePath == room03b2::PulsePath::PingPong ? "pingpong" : "loop";
    return formatInto(
        dst, cap,
        "resonance: wind=%.2f intensity=%.2f speed=%.2f mastery=%.2f sector=%.2f pulse=%s",
        static_cast<double>(res.wind),
        static_cast<double>(res.intensity),
        static_cast<double>(res.speed),
        static_cast<double>(res.masteryHarmony01),
        static_cast<double>(res.sectorBias01),
        pulseMode);
}

// Projects a per-step `SanctuaryFrameResonance` back onto a `room03b2::Recipe`'s
// hot presentation controls (`wind`, `intensity`, `speed`, `pulsePath`) while
// leaving all cold geometry, material, seed, and tier fields untouched.
[[nodiscard]] inline room03b2::Recipe applySanctuaryFrameResonanceToRecipe(
    room03b2::Recipe recipe,
    const SanctuaryFrameResonance& res) noexcept {
    if (!recipe.animate) return recipe;
    recipe.wind = std::clamp(res.wind, 0.0f, 1.0f);
    recipe.intensity = std::clamp(res.intensity, 0.0f, 2.0f);
    recipe.speed = std::clamp(res.speed, 0.0f, 2.0f);
    recipe.pulsePath = res.pulsePath;
    return recipe;
}

// Computes the effective world-space foliage wind speed (m/s) bounded by
// `[0, maxAdmittedWindSpeed]` (defaulting to `6.0 m/s` matching `mgfx::math::kMaxAdmittedWindSpeed`).
[[nodiscard]] inline constexpr float resolveSanctuaryEffectiveWindSpeed(
    const room03b2::Recipe& recipe,
    const SanctuaryFrameResonance& res,
    float maxAdmittedWindSpeed = 6.0f) noexcept {
    if (!recipe.animate || !(maxAdmittedWindSpeed > 0.0f)) return 0.0f;
    const float w = std::clamp(res.wind, 0.0f, 1.0f);
    return w * maxAdmittedWindSpeed;
}

}  // namespace mdojo
