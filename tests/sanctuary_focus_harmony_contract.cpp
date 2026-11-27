#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>

#include "training/SanctuaryFocusHarmony.h"
#include "training/TrainingFocus.h"

namespace {

int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }
}

mdojo::CareerProfile makeCareerWithFocus(
    mdojo::SessionGrade::Focus focus,
    float intensity01) {
    mdojo::CareerProfile career{};
    career.sessionsPlayed = 5;
    career.focusEstablished = true;
    career.lastFocus = static_cast<std::uint8_t>(focus);
    career.focusIntensity01 = intensity01;
    career.movementDerivationRevision = mdojo::kMovementDerivationRevision;
    return career;
}

void checkCuratedMoodPresets() {
    for (const auto& descriptor : mdojo::kSanctuaryMoodPresets) {
        const auto preset = mdojo::resolveSanctuaryMoodPreset(descriptor.name, 777ull);
        require(preset.has_value(), "known sanctuary mood preset must resolve");
        if (!preset) continue;
        require(preset->worldKind == descriptor.worldKind &&
                    preset->seed == 777ull &&
                    preset->openFrontPortal == descriptor.openFrontPortal &&
                    preset->pulsePath == descriptor.pulsePath,
                "preset must preserve world, seed, portal, and pulsePath");

        const std::string uri = mdojo::room03b2::canonicalUri(*preset);
        const auto roundTrip = mdojo::room03b2::parse(uri);
        require(roundTrip.has_value() && mdojo::room03b2::canonicalUri(*roundTrip) == uri,
                "curated sanctuary mood preset must round-trip through Room03B2 canonical URI");
    }
    require(!mdojo::resolveSanctuaryMoodPreset("unknown-mood").has_value(),
            "unknown sanctuary mood preset must return nullopt");
    require(!mdojo::resolveSanctuaryMoodPreset("").has_value(),
            "empty sanctuary mood preset must return nullopt");
}

void checkFocusHarmonizationAndRoundTrip() {
    mdojo::room03b2::Recipe base{};
    base.worldKind = mdojo::room03b2::WorldKind::ZenBotanicalDojo;
    base.seed = 424242ull;
    base.explicitTier = mdojo::room03b2::Tier::Med;

    // 1. Unconfirmed states (WarmUp, Baseline, Recalibrate) must preserve seed/tier
    //    and produce a calm, loop-pulsing court that round-trips cleanly.
    mdojo::CareerProfile warmUpCareer{};
    const mdojo::FocusPlan warmUpPlan = mdojo::planTrainingFocus(warmUpCareer);
    const auto warmUpRecipe = mdojo::harmonizeSanctuaryRecipe(base, warmUpPlan);
    const std::string warmUpUri = mdojo::room03b2::canonicalUri(warmUpRecipe);
    const auto warmUpParsed = mdojo::room03b2::parse(warmUpUri);
    require(warmUpParsed && mdojo::room03b2::canonicalUri(*warmUpParsed) == warmUpUri &&
                warmUpRecipe.seed == base.seed &&
                warmUpRecipe.explicitTier == base.explicitTier &&
                warmUpRecipe.warmth >= 0.65f &&
                warmUpRecipe.speed <= 0.85f &&
                warmUpRecipe.pulsePath == mdojo::room03b2::PulsePath::Loop,
            "warm-up focus plan must harmonize to a calm, round-trippable Room03B2 recipe");

    // 2. Confirmed ReachCoverage: opens front portal at strength >= 0.5 and increases density/wind.
    const auto reachMild = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::ReachCoverage, 0.25f)));
    const auto reachStrong = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::ReachCoverage, 0.80f)));
    require(!reachMild.openFrontPortal && reachStrong.openFrontPortal &&
                reachStrong.featureDensity > reachMild.featureDensity &&
                reachStrong.wind > reachMild.wind &&
                reachStrong.pulsePath == mdojo::room03b2::PulsePath::Loop,
            "ReachCoverage focus must scale density/wind and open front portal when strength >= 0.5");

    // 3. Confirmed Symmetry: drives architectural symmetry toward 1.0 and selects PingPong pulse.
    const auto symMild = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::Symmetry, 0.20f)));
    const auto symStrong = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::Symmetry, 1.00f)));
    require(symMild.symmetry > base.symmetry &&
                symStrong.symmetry >= symMild.symmetry &&
                std::abs(symStrong.symmetry - 1.0f) < 1e-6f &&
                symMild.pulsePath == mdojo::room03b2::PulsePath::PingPong &&
                symStrong.pulsePath == mdojo::room03b2::PulsePath::PingPong,
            "Symmetry focus must monotonically raise architectural symmetry to 1.0 and select PingPong solitons");

    // 4. Confirmed Smoothness: raises organicCurvature toward 0.90 and calms speed/wind.
    const auto smoothMild = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::Smoothness, 0.20f)));
    const auto smoothStrong = mdojo::harmonizeSanctuaryRecipe(
        base, mdojo::planTrainingFocus(
                  makeCareerWithFocus(mdojo::SessionGrade::Focus::Smoothness, 1.00f)));
    require(smoothStrong.organicCurvature > smoothMild.organicCurvature &&
                std::abs(smoothStrong.organicCurvature - 0.90f) < 1e-6f &&
                smoothStrong.speed < smoothMild.speed &&
                smoothStrong.wind < smoothMild.wind &&
                smoothStrong.pulsePath == mdojo::room03b2::PulsePath::Loop,
            "Smoothness focus must raise organic curvature to 0.90 and calm motion speed/wind");

    // 5. All focus pillars x strengths must round-trip through Room03B2 canonical URI.
    for (auto focus : {mdojo::SessionGrade::Focus::ReachCoverage,
                       mdojo::SessionGrade::Focus::Symmetry,
                       mdojo::SessionGrade::Focus::Smoothness,
                       mdojo::SessionGrade::Focus::Balanced}) {
        for (float strength : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            const auto plan = mdojo::planTrainingFocus(makeCareerWithFocus(focus, strength));
            const auto harmonized = mdojo::harmonizeSanctuaryRecipe(base, plan);
            const std::string uri = mdojo::room03b2::canonicalUri(harmonized);
            const auto parsed = mdojo::room03b2::parse(uri);
            require(parsed && mdojo::room03b2::canonicalUri(*parsed) == uri &&
                        parsed->seed == base.seed &&
                        parsed->explicitTier == base.explicitTier,
                    "every harmonized focus recipe must round-trip losslessly and preserve seed/tier");

            char buf[mdojo::kSanctuaryHarmonySummaryCap] = {};
            require(mdojo::formatSanctuaryHarmonySummary(plan, harmonized, buf, sizeof(buf)) &&
                        std::strlen(buf) > 0,
                    "formatSanctuaryHarmonySummary must fit within kSanctuaryHarmonySummaryCap");
            char tiny[16] = {};
            require(!mdojo::formatSanctuaryHarmonySummary(plan, harmonized, tiny, sizeof(tiny)),
                    "formatSanctuaryHarmonySummary must report truncation on undersized buffers");
        }
    }
}

void checkLiveFrameResonance() {
    mdojo::room03b2::Recipe base{};
    base.wind = 0.40f;
    base.intensity = 1.00f;
    base.speed = 1.00f;
    base.pulsePath = mdojo::room03b2::PulsePath::Loop;

    // 1. Quiescent when animate == false:
    auto staticRecipe = base;
    staticRecipe.animate = false;
    mdojo::SpatialCoachingIntent smoothCue{
        .cue = mdojo::SpatialCoachingCue::SmoothArc,
        .prompt = mdojo::MovementPromptId::JerkyMotion,
        .strength01 = 1.0f,
    };
    const auto quiescent = mdojo::resolveSanctuaryFrameResonance(staticRecipe, smoothCue);
    require(quiescent.wind == 0.0f && quiescent.speed == 0.0f &&
                quiescent.activeCue == mdojo::SpatialCoachingCue::None,
            "resolveSanctuaryFrameResonance must remain quiescent when baseRecipe.animate is false");

    // 2. SmoothArc cue damps speed and wind:
    const auto calmed = mdojo::resolveSanctuaryFrameResonance(base, smoothCue);
    require(calmed.speed < base.speed && calmed.wind < base.wind &&
                calmed.pulsePath == mdojo::room03b2::PulsePath::Loop,
            "SmoothArc cue must damp sanctuary speed and wind to calm jerky movement");

    // 3. OffHandMotion / OffHandGuard switches pulsePath to PingPong and lifts intensity:
    mdojo::SpatialCoachingIntent offHandCue{
        .cue = mdojo::SpatialCoachingCue::OffHandMotion,
        .prompt = mdojo::MovementPromptId::HandAsymmetry,
        .strength01 = 1.0f,
    };
    const auto bilateral = mdojo::resolveSanctuaryFrameResonance(base, offHandCue);
    require(bilateral.pulsePath == mdojo::room03b2::PulsePath::PingPong &&
                bilateral.intensity > base.intensity,
            "OffHandMotion cue must select PingPong solitons and lift intensity");

    // 4. ReachFocus with ReachExplorationArea maps sectorSlot (0..4) and band (0..3):
    mdojo::SpatialCoachingIntent reachCue{
        .cue = mdojo::SpatialCoachingCue::ReachFocus,
        .prompt = mdojo::MovementPromptId::None,
        .strength01 = 0.80f,
    };
    const auto reachRes = mdojo::resolveSanctuaryFrameResonance(
        base, reachCue, {}, mdojo::ReachExplorationArea{.band = 3, .sectorSlot = 4});
    require(reachRes.hasReachSectorHint &&
                std::abs(reachRes.sectorBias01 - 1.0f) < 1e-6f &&
                std::abs(reachRes.elevationBand01 - 1.0f) < 1e-6f &&
                reachRes.wind > base.wind &&
                reachRes.intensity > base.intensity,
            "ReachFocus cue with ReachExplorationArea must map sector/elevation bias and lift breeze");

    // 5. Mastery resonance when no corrective cue is active and FocusProgress.value01 > 0.75:
    const mdojo::FocusProgress highMastery{.value01 = 1.0f, .evidence01 = 1.0f, .ready = true};
    const auto masteryRes = mdojo::resolveSanctuaryFrameResonance(
        base, mdojo::SpatialCoachingIntent{}, highMastery);
    require(std::abs(masteryRes.masteryHarmony01 - 1.0f) < 1e-6f &&
                std::abs(masteryRes.intensity - 1.20f) < 1e-6f,
            "confirmed focus progress above 0.75 must award mastery glow resonance");

    char buf[mdojo::kSanctuaryResonanceSummaryCap] = {};
    require(mdojo::formatSanctuaryFrameResonance(masteryRes, buf, sizeof(buf)) &&
                std::strlen(buf) > 0,
            "formatSanctuaryFrameResonance must fit in kSanctuaryResonanceSummaryCap");
    char tiny[12] = {};
    require(!mdojo::formatSanctuaryFrameResonance(masteryRes, tiny, sizeof(tiny)),
            "formatSanctuaryFrameResonance must report truncation on undersized buffers");

    // 6. Hot-control projection onto room03b2::Recipe & effective wind speed:
    const auto hotRecipe = mdojo::applySanctuaryFrameResonanceToRecipe(base, bilateral);
    const std::string hotUri = mdojo::room03b2::canonicalUri(hotRecipe);
    const auto hotParsed = mdojo::room03b2::parse(hotUri);
    require(hotParsed && mdojo::room03b2::canonicalUri(*hotParsed) == hotUri &&
                hotRecipe.pulsePath == mdojo::room03b2::PulsePath::PingPong &&
                std::abs(hotRecipe.intensity - bilateral.intensity) < 1e-6f,
            "applySanctuaryFrameResonanceToRecipe must produce a round-trippable Room03B2 recipe");
    require(std::abs(mdojo::resolveSanctuaryEffectiveWindSpeed(base, reachRes, 6.0f) -
                     reachRes.wind * 6.0f) < 1e-5f &&
                mdojo::resolveSanctuaryEffectiveWindSpeed(staticRecipe, reachRes, 6.0f) == 0.0f,
            "resolveSanctuaryEffectiveWindSpeed must scale by maxAdmittedWindSpeed and return 0 when static");

    // 7. Wellness breath-and-hold & station spatial resonance:
    mdojo::FlowProgressModel holdingFlow{};
    holdingFlow.available = true;
    holdingFlow.holding = true;
    holdingFlow.bilateralHold = true;
    holdingFlow.holdProgress01 = 0.80f;
    const auto holdRes = mdojo::resolveSanctuaryFrameResonance(
        base, mdojo::SpatialCoachingIntent{}, {}, std::nullopt, holdingFlow);
    require(holdRes.wind < base.wind &&
                holdRes.speed < base.speed &&
                holdRes.intensity > base.intensity &&
                holdRes.pulsePath == mdojo::room03b2::PulsePath::PingPong &&
                std::abs(holdRes.masteryHarmony01 - 0.80f) < 1e-6f,
            "bilateral wellness hold must quiet wind/speed, lift intensity, and switch to PingPong");

    mdojo::FlowProgressModel stationFlow{};
    stationFlow.available = true;
    stationFlow.nextStation = mdojo::FlowStation::WideLeft;
    const auto stationRes = mdojo::resolveSanctuaryFrameResonance(
        base, mdojo::SpatialCoachingIntent{}, {}, std::nullopt, stationFlow);
    require(std::abs(stationRes.sectorBias01 - 0.0f) < 1e-6f &&
                std::abs(stationRes.elevationBand01 - 0.50f) < 1e-6f,
            "WideLeft wellness station must orient sectorBias01=0.0 and elevationBand01=0.50");

    mdojo::FlowProgressModel completeFlow{};
    completeFlow.available = true;
    completeFlow.complete = true;
    const auto completeRes = mdojo::resolveSanctuaryFrameResonance(
        base, mdojo::SpatialCoachingIntent{}, {}, std::nullopt, completeFlow);
    require(std::abs(completeRes.masteryHarmony01 - 1.0f) < 1e-6f &&
                completeRes.wind < base.wind &&
                completeRes.pulsePath == mdojo::room03b2::PulsePath::PingPong,
            "completed wellness flow must enter calm celebration resonance");

    // 8. End-to-end SessionReadView & room-URI composition helpers:
    mdojo::SessionReadView sessionView{};
    sessionView.flowProgress = stationFlow;
    sessionView.flowProgress.nextStation = mdojo::FlowStation::Overhead;
    mdojo::MovementSummary movement{};
    mdojo::FocusPlan focusPlan{};
    const auto sessionRes = mdojo::resolveSessionSanctuaryResonance(
        base, sessionView, movement, focusPlan, mdojo::SpatialCoachingIntent{});
    require(std::abs(sessionRes.sectorBias01 - 0.50f) < 1e-6f &&
                std::abs(sessionRes.elevationBand01 - 1.0f) < 1e-6f,
            "resolveSessionSanctuaryResonance must compose SessionReadView wellness station bias");

    require(!mdojo::resolveSanctuaryResonanceForRoomUri(
                "room03s2", sessionView, movement, focusPlan, mdojo::SpatialCoachingIntent{})
                 .has_value() &&
                !mdojo::resolveSanctuaryResonanceForRoomUri(
                    "room03b2-invalid", sessionView, movement, focusPlan, mdojo::SpatialCoachingIntent{})
                     .has_value(),
            "non-Room03B2 or malformed URI must return std::nullopt from resolveSanctuaryResonanceForRoomUri");
    const auto uriRes = mdojo::resolveSanctuaryResonanceForRoomUri(
        "procedural2B://room03b2?world=biocyber", sessionView, movement, focusPlan,
        mdojo::SpatialCoachingIntent{
            .cue = mdojo::SpatialCoachingCue::OffHandMotion,
            .prompt = mdojo::MovementPromptId::HandAsymmetry,
            .strength01 = 1.0f});
    require(uriRes.has_value() &&
                uriRes->pulsePath == mdojo::room03b2::PulsePath::PingPong &&
                std::abs(uriRes->elevationBand01 - 1.0f) < 1e-6f,
            "resolveSanctuaryResonanceForRoomUri must harmonize Room03B2 URI and project live step resonance");
}

}  // namespace

int main() {
    checkCuratedMoodPresets();
    checkFocusHarmonizationAndRoundTrip();
    checkLiveFrameResonance();
    std::cout << "sanctuary focus harmony contract: " << checks << " checks, "
              << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
