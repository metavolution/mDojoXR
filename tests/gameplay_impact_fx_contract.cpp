#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <vector>

#include "render/GameplayImpactFx.h"

namespace {
using namespace mdojo;
bool ok = true;
void expect(bool condition, const char* message) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); ok = false; }
}
void observe(GameplayImpactFx& fx, std::span<const PresentationCue> mode,
             std::span<const PresentationCue> combat = {}) {
    SessionReadView view;
    view.presentationCues = mode;
    view.combat.cues = combat;
    fx.observe(view);
}
void emit(GameplayImpactFx& fx, CueId id, glm::vec3 position) {
    const std::array cues{PresentationCue{id, position}};
    observe(fx, cues);
}
void admission() {
    struct Case { CueId id; GameplayImpactFxKind kind; float lifetime; float delay = 0.0f; };
    constexpr std::array cases{
        Case{CueId::PracticeTargetHit, GameplayImpactFxKind::PracticeCut, 0.20f},
        Case{CueId::BoltDeflect, GameplayImpactFxKind::BoltDeflect, 0.16f},
        Case{CueId::DroneDestroyed, GameplayImpactFxKind::DroneDestroyed, 0.28f},
        Case{CueId::ModeledArcadeCut, GameplayImpactFxKind::ModeledArcadeCut, 0.28f},
        Case{CueId::OffHandBlock, GameplayImpactFxKind::OffHandBlock, 0.18f},
        Case{CueId::MeleeStopUngraded, GameplayImpactFxKind::MeleeStop, 0.14f},
        Case{CueId::PracticeRoundComplete, GameplayImpactFxKind::PracticeRoundComplete, 0.30f},
        Case{CueId::BasicDrillComplete, GameplayImpactFxKind::BasicDrillComplete, 0.24f, 0.30f},
    };
    for (const auto& item : cases) {
        GameplayImpactFx fx;
        emit(fx, item.id, {1.0f, 2.0f, 3.0f});
        expect(fx.samples().size() == 1, "admitted cue produces one effect");
        if (fx.samples().empty()) continue;
        const auto& sample = fx.samples().front();
        expect(sample.kind == item.kind && sample.position == glm::vec3(1, 2, 3) &&
               sample.ageSeconds == 0.0f && sample.lifetimeSeconds == item.lifetime &&
               sample.delaySeconds == item.delay,
               "effect preserves expected type, position, age, lifetime and delay");
        fx.advance(item.delay);
        GameplayImpactVisual visual;
        const auto expectedAxes = item.kind == GameplayImpactFxKind::OffHandBlock
            ? glm::vec3(0.60f, 1.0f, 0.60f)
            : item.kind == GameplayImpactFxKind::ModeledArcadeCut
                ? glm::vec3(1.0f, 0.60f, 1.0f) : glm::vec3(1.0f);
        expect(resolveGameplayImpactVisual(fx.samples()[0], visual) &&
                   visual.axisScale == expectedAxes,
               "impact kind must project its expected geometry");
        fx.advance(item.lifetime * 0.5f);
        expect(fx.samples().size() == 1 &&
               std::abs(fx.samples()[0].ageSeconds - (item.delay + item.lifetime * 0.5f)) < 1e-6f,
               "effect ages before expiry");
        fx.advance(item.lifetime * 0.5f + 1e-5f);
        expect(fx.samples().empty(), "effect expires after its visible lifetime");
    }
    const std::array mode{PresentationCue{CueId::PracticeTargetHit, {1, 0, 0}}};
    const std::array combat{PresentationCue{CueId::BoltDeflect, {2, 0, 0}}};
    GameplayImpactFx fx;
    observe(fx, mode, combat);
    expect(fx.samples().size() == 2 && fx.samples()[0].position.x == 1 &&
           fx.samples()[1].position.x == 2, "mode and combat cues preserve stream order");
    for (CueId id : {CueId::TrackingResumed, CueId::BoltFire, CueId::PlayerHit,
                     static_cast<CueId>(999)}) emit(fx, id, {9, 0, 0});
    expect(fx.samples().size() == 2, "non-impact and unknown cues do not enter history");
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (float bad : {nan, inf, -inf}) {
        for (int component = 0; component < 3; ++component) {
            glm::vec3 position{4, 5, 6};
            position[component] = bad;
            for (const auto& item : cases) emit(fx, item.id, position);
        }
    }
    expect(fx.samples().size() == 2 && fx.samples()[0].position.x == 1 &&
           fx.samples()[1].position.x == 2, "invalid positions leave existing history untouched");
    emit(fx, CueId::OffHandBlock, {3, 0, 0});
    expect(fx.samples().size() == 3 && fx.samples()[2].position.x == 3,
           "valid cues are accepted after invalid ones");
    for (float dt : {0.0f, -1.0f, nan, inf, -inf}) {
        fx.advance(dt);
        expect(fx.samples().size() == 3 && fx.samples()[0].ageSeconds == 0 &&
               fx.samples()[1].ageSeconds == 0 && fx.samples()[2].ageSeconds == 0,
               "nonpositive or non-finite elapsed time leaves history unchanged");
    }
    fx.reset();
    expect(fx.samples().empty(), "reset clears history");
}
void modeledArcadeCutProjection() {
    GameplayImpactFx fx;
    const std::array cues{PresentationCue{CueId::DroneDestroyed, {1, 2, 3}},
                          PresentationCue{CueId::ModeledArcadeCut, {4, 5, 6}}};
    observe(fx, cues);
    expect(fx.samples().size() == 2, "ordinary and modeled outcomes must both have effects");
    if (fx.samples().size() != 2) return;
    for (float step : {0.0f, 0.14f}) {
        fx.advance(step);
        GameplayImpactVisual ordinary, modeled;
        expect(resolveGameplayImpactVisual(fx.samples()[0], ordinary) &&
                   resolveGameplayImpactVisual(fx.samples()[1], modeled) &&
                   modeled.radius == ordinary.radius &&
                   modeled.axisScale == glm::vec3(1.0f, 0.60f, 1.0f) &&
                   ordinary.axisScale == glm::vec3(1.0f) &&
                   modeled.tint.g > modeled.tint.r && modeled.tint.b > modeled.tint.r &&
                   ordinary.tint.r > ordinary.tint.g && ordinary.tint.g > ordinary.tint.b &&
                   modeled.tint.a == ordinary.tint.a &&
                   modeled.radius * modeled.axisScale.y <= modeled.radius,
               "modeled cut must have a distinct bounded cool shape and tint");
    }
    expect(fx.samples()[0].position == cues[0].position &&
               fx.samples()[1].position == cues[1].position &&
               cues[1].id == CueId::ModeledArcadeCut,
           "presentation must preserve cue positions and outcome identity");
    fx.advance(0.141f);
    expect(fx.samples().empty(), "modeled and ordinary bursts keep their existing lifetime");
}
void deflectionVisualStrength() {
    GameplayImpactFx fx;
    const auto check = [&](float impulse, bool motion, bool energy, bool assisted,
                           float expected) {
        fx.reset();
        PresentationCue cue{CueId::BoltDeflect, {1, 2, 3}};
        cue.impactImpulseNs = impulse;
        cue.impactMotionAvailable = motion;
        cue.impactEnergyValid = energy;
        cue.assistedContact = assisted;
        const std::array cues{cue};
        observe(fx, cues);
        expect(fx.samples().size() == 1 &&
                   std::abs(fx.samples().front().visualScale - expected) < 1e-6f,
               "deflection visual scale must use only valid bounded simulated impulse");
        expect(cue.impactImpulseNs == impulse || std::isnan(impulse),
               "visual projection must not modify the authoritative cue");
    };
    check(0.0f, true, true, false, 0.85f);
    check(0.10f, true, true, false, 1.0f);
    check(0.20f, true, true, false, 1.15f);
    check(1000.0f, true, true, false, 1.15f);
    check(0.0f, false, true, false, 1.0f);
    check(0.0f, true, false, false, 1.0f);
    check(0.0f, true, true, true, 1.0f);
    check(-1.0f, true, true, false, 1.0f);
    check(std::numeric_limits<float>::infinity(), true, true, false, 1.0f);
    check(-std::numeric_limits<float>::infinity(), true, true, false, 1.0f);
    check(std::numeric_limits<float>::quiet_NaN(), true, true, false, 1.0f);
    fx.reset();
    emit(fx, CueId::PracticeTargetHit, {0, 0, 0});
    expect(fx.samples().size() == 1 && fx.samples()[0].visualScale == 1.0f,
           "other impact kinds must retain their original scale");
}
void assistedDeflectionPresentation() {
    GameplayImpactFx fx;
    PresentationCue core{CueId::BoltDeflect, {1, 2, 3}};
    PresentationCue assisted{CueId::BoltDeflect, {4, 5, 6}};
    assisted.assistedContact = true;
    assisted.impactMotionAvailable = true;
    assisted.impactEnergyValid = true;
    assisted.impactImpulseNs = 0.2f;
    const std::array cues{core, assisted};
    observe(fx, cues);
    expect(fx.samples().size() == 2, "both deflection cues must enter the shared history");
    if (fx.samples().size() != 2) return;
    expect(fx.samples()[0].kind == GameplayImpactFxKind::BoltDeflect &&
               fx.samples()[1].kind == GameplayImpactFxKind::AssistedBoltDeflect &&
               fx.samples()[1].visualScale == 1.0f &&
               fx.samples()[1].position == assisted.position,
           "assisted fact must select its own neutral-scale presentation at the cue position");
    GameplayImpactVisual coreVisual, assistedVisual;
    const auto checkVisuals = [&] {
        expect(resolveGameplayImpactVisual(fx.samples()[0], coreVisual) &&
                   resolveGameplayImpactVisual(fx.samples()[1], assistedVisual) &&
                   coreVisual.radius == assistedVisual.radius &&
                   coreVisual.axisScale == glm::vec3(1.0f) &&
                   assistedVisual.axisScale == glm::vec3(1.0f, 0.45f, 1.0f) &&
                   assistedVisual.axisScale.x * assistedVisual.radius <= assistedVisual.radius &&
                   assistedVisual.axisScale.y * assistedVisual.radius <= assistedVisual.radius &&
                   assistedVisual.axisScale.z * assistedVisual.radius <= assistedVisual.radius &&
                   coreVisual.tint.b > coreVisual.tint.r &&
                   assistedVisual.tint.r > assistedVisual.tint.b &&
                   coreVisual.tint.a == 1.0f && assistedVisual.tint.a == 1.0f,
               "assisted burst must retain its conservative radius and distinct shape and tint");
    };
    checkVisuals();
    fx.advance(0.08f);
    checkVisuals();
    fx.advance(0.081f);
    expect(fx.samples().empty(), "both deflection presentations must expire together");
    expect(cues[1].assistedContact && cues[1].impactImpulseNs == 0.2f,
           "presentation must not alter authoritative cue facts");
}
void deflectionBrightness() {
    const auto projection = [](float impulse, bool valid, bool assisted, float elapsed) {
        GameplayImpactFx fx;
        PresentationCue cue{CueId::BoltDeflect, {1, 2, 3}};
        cue.impactMotionAvailable = valid;
        cue.impactEnergyValid = valid;
        cue.impactImpulseNs = impulse;
        cue.assistedContact = assisted;
        const std::array cues{cue};
        observe(fx, cues);
        fx.advance(elapsed);
        GameplayImpactVisual visual{};
        expect(fx.samples().size() == 1 && resolveGameplayImpactVisual(fx.samples()[0], visual),
               "valid deflection must produce a visible impact");
        return visual;
    };
    for (float elapsed : {0.0f, 0.08f}) {
        const auto weak = projection(0.0f, true, false, elapsed);
        const auto neutral = projection(0.10f, true, false, elapsed);
        const auto strong = projection(0.20f, true, false, elapsed);
        const auto clamped = projection(100.0f, true, false, elapsed);
        const auto missing = projection(0.20f, false, false, elapsed);
        const auto assisted = projection(0.20f, true, true, elapsed);
        const auto assistedNeutral = projection(0.0f, false, true, elapsed);
        expect(weak.tint.r < neutral.tint.r && weak.tint.g < neutral.tint.g &&
               weak.tint.b < neutral.tint.b && strong.tint.r > neutral.tint.r &&
               strong.tint.g > neutral.tint.g && strong.tint.b > neutral.tint.b &&
               strong.tint.r / strong.tint.b > neutral.tint.r / neutral.tint.b &&
               strong.tint.g / strong.tint.b > neutral.tint.g / neutral.tint.b,
               "simulated impulse must produce a brighter, whiter bounded core");
        expect(clamped.tint == strong.tint && missing.tint == neutral.tint &&
               assisted.tint == assistedNeutral.tint && strong.tint.a == 1.0f &&
               strong.radius <= 0.13f * 1.15f,
               "saturation, neutral fallback and assisted appearance must remain bounded");
    }
}
void visualProjection() {
    GameplayImpactFx fx;
    PresentationCue cue{CueId::BoltDeflect, {1, 2, 3}};
    cue.impactMotionAvailable = cue.impactEnergyValid = true;
    cue.impactImpulseNs = 0.2f;
    const std::array cues{cue};
    observe(fx, cues);
    GameplayImpactVisual visual;
    expect(resolveGameplayImpactVisual(fx.samples().front(), visual) &&
               std::abs(visual.radius - 0.046f) < 1e-6f && visual.tint.a == 1.0f,
           "real deflection must project scaled unit-sphere radius and opaque tint");
    const float initialBrightness = visual.tint.b;
    fx.advance(0.04f); // quarter lifetime; sqrt expansion reaches half its range
    expect(resolveGameplayImpactVisual(fx.samples().front(), visual) &&
               std::abs(visual.radius - 0.09775f) < 1e-6f && visual.tint.b < initialBrightness,
           "scaled radius must expand while tint fades");
    auto bad = fx.samples().front();
    for (float value : {std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::infinity(), -1.0f, 0.0f}) {
        bad.visualScale = value;
        expect(!resolveGameplayImpactVisual(bad, visual), "invalid scale must not reach draw preparation");
    }
    bad = fx.samples().front(); bad.ageSeconds = bad.lifetimeSeconds;
    expect(!resolveGameplayImpactVisual(bad, visual), "expired effect must not be drawn");
    bad = fx.samples().front(); bad.delaySeconds = std::numeric_limits<float>::quiet_NaN();
    expect(!resolveGameplayImpactVisual(bad, visual), "invalid delay must not reach draw preparation");
    bad = fx.samples().front(); bad.kind = static_cast<GameplayImpactFxKind>(99);
    expect(!resolveGameplayImpactVisual(bad, visual), "unknown effect kind must not be drawn");
}
void meleeStopProjection() {
    GameplayImpactFx fx;
    emit(fx, CueId::MeleeStopUngraded, {2, 1, -3});
    expect(fx.samples().size() == 1, "melee stop must produce one bounded cue");
    if (fx.samples().empty()) return;
    GameplayImpactVisual visual;
    expect(resolveGameplayImpactVisual(fx.samples().front(), visual) &&
               std::abs(visual.radius - 0.035f) < 1e-6f &&
               visual.tint.r > visual.tint.g && visual.tint.g > visual.tint.b,
           "melee stop must begin as a distinct amber pulse");
    const float initialRed = visual.tint.r;
    fx.advance(0.035f);
    expect(resolveGameplayImpactVisual(fx.samples().front(), visual) &&
               visual.radius > 0.035f && visual.radius < 0.11f && visual.tint.r < initialRed,
           "melee stop pulse expands and fades during its lifetime");
    fx.advance(0.105f);
    expect(fx.samples().empty(), "melee stop pulse expires without persistent state");
}
void offHandBlockProjection() {
    GameplayImpactFx fx;
    const std::array cues{PresentationCue{CueId::OffHandBlock, {2, 1, -3}},
                          PresentationCue{CueId::BoltDeflect, {4, 1, -3}}};
    observe(fx, cues);
    expect(fx.samples().size() == 2, "guard and saber cues must remain separate");
    if (fx.samples().size() != 2) return;
    GameplayImpactVisual guard, saber;
    for (float elapsed : {0.0f, 0.09f}) {
        fx.advance(elapsed);
        expect(resolveGameplayImpactVisual(fx.samples()[0], guard) &&
                   resolveGameplayImpactVisual(fx.samples()[1], saber) &&
                   guard.axisScale == glm::vec3(0.60f, 1.0f, 0.60f) &&
                   saber.axisScale == glm::vec3(1.0f) &&
                   guard.radius > 0.0f && guard.axisScale.y * guard.radius <= guard.radius &&
                   guard.axisScale.x * guard.radius <= guard.radius &&
                   guard.axisScale.z * guard.radius <= guard.radius,
               "guard pulse must stay upright and enclosed while saber contact stays spherical");
    }
    expect(cues[0].id == CueId::OffHandBlock && cues[0].position == glm::vec3(2, 1, -3) &&
               cues[1].id == CueId::BoltDeflect,
           "guard visualization must not alter gameplay cues");
    fx.advance(0.091f);
    expect(fx.samples().empty(), "guard and saber pulses must expire on their existing schedule");
}
void practiceRoundProjection() {
    GameplayImpactFx fx;
    const std::array cues{PresentationCue{CueId::PracticeTargetHit, {1, 2, 3}},
                          PresentationCue{CueId::PracticeRoundComplete, {1, 2, 3}}};
    observe(fx, cues);
    expect(fx.samples().size() == 2 &&
           fx.samples()[0].kind == GameplayImpactFxKind::PracticeCut &&
           fx.samples()[1].kind == GameplayImpactFxKind::PracticeRoundComplete,
           "round milestone and final cut retain their ordered separate cues");
    if (fx.samples().size() != 2) return;
    GameplayImpactVisual visual;
    expect(fx.samples()[1].delaySeconds == kPracticeTargetHitFlashSeconds &&
           !resolveGameplayImpactVisual(fx.samples()[1], visual),
           "round milestone must wait for its target flash");
    fx.advance(kPracticeTargetHitFlashSeconds - 0.001f);
    expect(fx.samples().size() == 1 && !resolveGameplayImpactVisual(fx.samples()[0], visual),
           "round milestone must remain hidden until the target flash ends");
    fx.advance(0.002f);
    expect(fx.samples().size() == 1 && resolveGameplayImpactVisual(fx.samples()[0], visual) &&
           visual.radius >= 0.075f && visual.radius < 0.09f &&
           visual.tint.r > visual.tint.g && visual.tint.g > visual.tint.b,
           "round milestone begins as a distinct gold pulse");
    const float initialRed = visual.tint.r;
    fx.advance(0.15f);
    expect(resolveGameplayImpactVisual(fx.samples()[0], visual) &&
           visual.radius > 0.075f && visual.radius < 0.20f && visual.tint.r < initialRed,
           "round milestone expands and fades");
    fx.advance(0.15f);
    expect(fx.samples().empty(), "round milestone and final cut expire");
}
void practiceRoundScheduling() {
    constexpr glm::vec3 at{1, 2, 3};
    const std::array round{PresentationCue{CueId::PracticeRoundComplete, at}};
    const std::array pairedHit{PresentationCue{CueId::PracticeTargetHit, at}};
    const std::array otherHit{PresentationCue{CueId::PracticeTargetHit, {4, 2, 3}}};
    const auto check = [&](std::span<const PresentationCue> mode,
                           std::span<const PresentationCue> combat, float delay) {
        GameplayImpactFx fx;
        observe(fx, mode, combat);
        bool found = false;
        for (const auto& sample : fx.samples()) {
            if (sample.kind != GameplayImpactFxKind::PracticeRoundComplete) continue;
            found = true;
            expect(sample.delaySeconds == delay && sample.position == at,
                   "round scheduling must follow only a co-located hit");
        }
        expect(found, "round cue was not admitted");
    };
    check(round, pairedHit, kPracticeTargetHitFlashSeconds);
    check(pairedHit, round, kPracticeTargetHitFlashSeconds);
    check(round, otherHit, 0.0f);
    check(round, {}, 0.0f);
}
void basicDrillProjection() {
    GameplayImpactFx fx;
    const std::array cues{PresentationCue{CueId::PracticeTargetHit, {1, 2, 3}},
                          PresentationCue{CueId::BasicDrillComplete, {1, 2, 3}},
                          PresentationCue{CueId::PracticeRoundComplete, {1, 2, 3}}};
    observe(fx, cues);
    expect(fx.samples().size() == 3 &&
           fx.samples()[0].kind == GameplayImpactFxKind::PracticeCut &&
           fx.samples()[1].kind == GameplayImpactFxKind::BasicDrillComplete &&
           fx.samples()[2].kind == GameplayImpactFxKind::PracticeRoundComplete,
           "drill completion must retain its own ordered cue beside other milestones");
    if (fx.samples().size() != 3) return;
    GameplayImpactVisual visual;
    expect(!resolveGameplayImpactVisual(fx.samples()[1], visual),
           "drill pulse must wait while the co-located hit and round effects are active");
    fx.advance(std::numeric_limits<float>::quiet_NaN());
    expect(fx.samples()[1].ageSeconds == 0.0f,
           "invalid elapsed time must not advance a delayed cue");
    fx.advance(kPracticeTargetHitFlashSeconds + 0.299f);
    expect(fx.samples().size() == 2 &&
           fx.samples()[0].kind == GameplayImpactFxKind::BasicDrillComplete &&
           !resolveGameplayImpactVisual(fx.samples()[0], visual),
           "drill pulse remains hidden just before the longer round effect expires");
    fx.advance(0.002f);
    expect(fx.samples().size() == 1 &&
           fx.samples()[0].kind == GameplayImpactFxKind::BasicDrillComplete &&
           resolveGameplayImpactVisual(fx.samples()[0], visual) &&
           visual.radius >= 0.065f && visual.radius < 0.08f &&
           visual.tint.b > visual.tint.r && visual.tint.r > visual.tint.g,
           "drill pulse begins after the round effect with its cool violet tint");
    if (fx.samples().size() != 1) return;
    const float initialBlue = visual.tint.b;
    fx.advance(0.12f);
    expect(resolveGameplayImpactVisual(fx.samples()[0], visual) &&
           visual.radius > 0.065f && visual.radius < 0.18f && visual.tint.b < initialBlue,
           "drill completion pulse expands and fades");
    fx.advance(0.12f);
    expect(fx.samples().empty(), "drill pulse expires after its visible lifetime");

    fx.reset();
    const std::array defense{PresentationCue{CueId::OffHandBlock, {2, 1, -3}}};
    const std::array complete{PresentationCue{CueId::BasicDrillComplete, {2, 1, -3}}};
    observe(fx, complete, defense);
    expect(fx.samples().size() == 2 &&
           fx.samples()[0].kind == GameplayImpactFxKind::BasicDrillComplete &&
           fx.samples()[1].kind == GameplayImpactFxKind::OffHandBlock &&
           fx.samples()[0].position == glm::vec3(2, 1, -3),
           "defense completion retains its event position and both effects");
    fx.advance(0.55f);
    expect(fx.samples().empty(),
           "a large elapsed step must expire delayed and immediate effects");
}

void drillCompletionOverlapTiming() {
    constexpr glm::vec3 at{2, 1, -3};
    constexpr glm::vec3 elsewhere{3, 1, -3};
    const auto verify = [&](std::span<const PresentationCue> mode,
                            std::span<const PresentationCue> combat, float expectedDelay) {
        GameplayImpactFx fx;
        observe(fx, mode, combat);
        const auto milestone = [&]() -> const GameplayImpactFxSample* {
            for (const auto& sample : fx.samples())
                if (sample.kind == GameplayImpactFxKind::BasicDrillComplete) return &sample;
            return nullptr;
        };
        const auto* sample = milestone();
        expect(sample && sample->delaySeconds == expectedDelay && sample->position == at,
               "drill milestone delay must reflect only its co-located cues");
        if (!sample) return;
        GameplayImpactVisual visual;
        fx.advance(expectedDelay - 0.001f);
        sample = milestone();
        expect(sample && !resolveGameplayImpactVisual(*sample, visual),
               "milestone must remain pending until its matching effect ends");
        fx.advance(0.002f);
        sample = milestone();
        expect(sample && resolveGameplayImpactVisual(*sample, visual),
               "milestone must appear immediately after its matching effect ends");
    };
    const std::array complete{PresentationCue{CueId::BasicDrillComplete, at}};
    const std::array target{PresentationCue{CueId::PracticeTargetHit, at}, complete[0]};
    const std::array targetRound{complete[0], PresentationCue{CueId::PracticeRoundComplete, at},
                                 PresentationCue{CueId::PracticeTargetHit, at}};
    const std::array guard{PresentationCue{CueId::OffHandBlock, at}};
    const std::array deflect{PresentationCue{CueId::BoltDeflect, at}};
    const std::array unrelated{PresentationCue{CueId::PracticeRoundComplete, elsewhere},
                               PresentationCue{CueId::BoltDeflect, at}};
    const std::array noMatch{PresentationCue{CueId::OffHandBlock, elsewhere}};
    verify(complete, guard, 0.18f);
    verify(complete, deflect, 0.16f);
    verify(target, {}, 0.25f);
    verify(targetRound, {}, kPracticeTargetHitFlashSeconds + 0.30f);
    verify(complete, unrelated, 0.16f);
    verify(complete, noMatch, 0.30f);
    verify(complete, {}, 0.30f);
    // The drill must follow the scheduled end of the actual round pulse,
    // whether that pulse starts immediately or waits for a target flash.
    for (bool withTarget : {false, true}) {
        const std::array round{PresentationCue{CueId::PracticeRoundComplete, at}};
        const std::array targetHit{PresentationCue{CueId::PracticeTargetHit, at}};
        const std::array unrelatedHit{PresentationCue{CueId::PracticeTargetHit, elsewhere}};
        GameplayImpactFx fx;
        SessionReadView view;
        const std::array mode{complete[0], round[0],
                              withTarget ? targetHit[0] : unrelatedHit[0]};
        view.presentationCues = mode;
        fx.observe(view);
        const GameplayImpactFxSample* drillSample = nullptr;
        const GameplayImpactFxSample* roundSample = nullptr;
        for (const auto& sample : fx.samples()) {
            if (sample.kind == GameplayImpactFxKind::BasicDrillComplete) drillSample = &sample;
            if (sample.kind == GameplayImpactFxKind::PracticeRoundComplete) roundSample = &sample;
        }
        expect(drillSample && roundSample &&
                   drillSample->delaySeconds == roundSample->delaySeconds + roundSample->lifetimeSeconds &&
                   roundSample->delaySeconds == (withTarget ? kPracticeTargetHitFlashSeconds : 0.0f),
               "drill timing must track the co-located round's scheduled end");
    }
    // The milestone must track the actual co-located visual lifetime, rather
    // than a second independently maintained copy of that duration.
    for (const auto id : {CueId::BoltDeflect, CueId::OffHandBlock, CueId::PracticeRoundComplete}) {
        GameplayImpactFx fx;
        const std::array effect{PresentationCue{id, at}};
        observe(fx, complete, effect);
        expect(fx.samples().size() == 2 &&
                   fx.samples()[0].delaySeconds == fx.samples()[1].lifetimeSeconds,
               "milestone delay must follow the paired visual's actual lifetime");
    }
    GameplayImpactFx targetFx;
    observe(targetFx, target);
    expect(targetFx.samples().size() == 2 &&
               targetFx.samples()[1].delaySeconds == kPracticeTargetHitFlashSeconds,
           "target milestone must wait for the gameplay target flash duration");
    // Stream ownership and the exact event facts remain with the caller.
    expect(guard[0].position == at && targetRound[0].id == CueId::BasicDrillComplete,
           "visual scheduling must not mutate mode or combat cues");
}
void eviction() {
    GameplayImpactFx fx;
    for (int i = 0; i < 17; ++i) emit(fx, CueId::PracticeTargetHit, {float(i), 0, 0});
    expect(fx.samples().size() == GameplayImpactFx::kMaxSamples, "history remains bounded");
    if (fx.samples().size() == GameplayImpactFx::kMaxSamples) {
        for (std::size_t i = 0; i < fx.samples().size(); ++i)
            expect(fx.samples()[i].position.x == float(i + 5), "equal-age eviction retains latest cues in order");
    }
    fx.reset();
    for (int i = 0; i < 4; ++i) emit(fx, CueId::DroneDestroyed, {float(i), 0, 0});
    fx.advance(0.05f);
    for (int i = 4; i < 12; ++i) emit(fx, CueId::DroneDestroyed, {float(i), 0, 0});
    emit(fx, CueId::DroneDestroyed, {12, 0, 0});
    expect(fx.samples().size() == 12 && fx.samples()[0].position.x == 1 &&
           fx.samples().back().position.x == 12, "oldest age and earliest tied insertion are evicted");
    fx.advance(0.24f);
    expect(fx.samples().size() == 9 && fx.samples().front().position.x == 4,
           "expiry compacts surviving newer samples in order");
}

void delayedEviction() {
    GameplayImpactFx fx;
    // The pending cue is older than every visible cue. Its age alone must not
    // cause eviction while a visible candidate remains in the fixed pool.
    emit(fx, CueId::BasicDrillComplete, {0, 0, 0});
    fx.advance(0.10f);
    for (std::size_t i = 1; i < GameplayImpactFx::kMaxSamples; ++i)
        emit(fx, CueId::PracticeTargetHit, {float(i), 0, 0});
    emit(fx, CueId::PracticeTargetHit, {12, 0, 0});
    expect(fx.samples().size() == GameplayImpactFx::kMaxSamples,
           "mixed overflow must keep the fixed pool bounded");
    if (fx.samples().size() != GameplayImpactFx::kMaxSamples) return;
    expect(fx.samples()[0].kind == GameplayImpactFxKind::BasicDrillComplete &&
               fx.samples()[0].position.x == 0 && fx.samples()[1].position.x == 2 &&
               fx.samples().back().position.x == 12,
           "mixed overflow must preserve the older pending cue and evict the earliest visible tie");
    GameplayImpactVisual visual;
    expect(!resolveGameplayImpactVisual(fx.samples()[0], visual),
           "preserved pending cue must remain hidden before its delay");
    fx.advance(0.201f);
    expect(fx.samples().size() == 1 &&
               fx.samples()[0].kind == GameplayImpactFxKind::BasicDrillComplete &&
               resolveGameplayImpactVisual(fx.samples()[0], visual),
           "preserved pending cue must become resolvable after its delay");

    // If all cues are pending, oldest age wins and equal-age ties preserve
    // insertion order rather than allocating an extra sequence number.
    fx.reset();
    emit(fx, CueId::BasicDrillComplete, {0, 0, 0});
    emit(fx, CueId::BasicDrillComplete, {1, 0, 0});
    fx.advance(0.05f);
    for (std::size_t i = 2; i < GameplayImpactFx::kMaxSamples; ++i)
        emit(fx, CueId::BasicDrillComplete, {float(i), 0, 0});
    emit(fx, CueId::BasicDrillComplete, {12, 0, 0});
    expect(fx.samples().size() == GameplayImpactFx::kMaxSamples &&
               fx.samples().front().position.x == 1 && fx.samples().back().position.x == 12,
           "all-pending overflow must evict the earliest oldest tie");
    emit(fx, CueId::BasicDrillComplete, {13, 0, 0});
    expect(fx.samples().size() == GameplayImpactFx::kMaxSamples &&
               fx.samples().front().position.x == 2 && fx.samples().back().position.x == 13,
           "all-pending overflow must next evict the remaining oldest cue");

    // At the delay boundary a cue is visible and may be evicted to preserve
    // newer pending completions.
    fx.reset();
    emit(fx, CueId::BasicDrillComplete, {0, 0, 0});
    fx.advance(0.30f);
    for (std::size_t i = 1; i < GameplayImpactFx::kMaxSamples; ++i)
        emit(fx, CueId::BasicDrillComplete, {float(i), 0, 0});
    expect(resolveGameplayImpactVisual(fx.samples()[0], visual),
           "cue must become visible exactly at its delay boundary");
    emit(fx, CueId::BasicDrillComplete, {12, 0, 0});
    expect(fx.samples().size() == GameplayImpactFx::kMaxSamples &&
               fx.samples().front().position.x == 1 && fx.samples().back().position.x == 12,
           "visible boundary cue must be evicted before pending cues");
}
}
int main() {
    admission();
    modeledArcadeCutProjection();
    deflectionVisualStrength();
    assistedDeflectionPresentation();
    deflectionBrightness();
    visualProjection();
    meleeStopProjection();
    offHandBlockProjection();
    practiceRoundProjection();
    practiceRoundScheduling();
    basicDrillProjection();
    drillCompletionOverlapTiming();
    eviction();
    delayedEviction();
    if (!ok) return 1;
    std::puts("gameplay impact history contract passed");
    return 0;
}
