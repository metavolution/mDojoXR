#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/DrawQueue.h"
#include "render/DojoRenderState.h"
#include "render/Room01sSaberGlow.h"
#include "render/Room01sTargetGlow.h"
#include "render/PracticeRoundVisual.h"
#include "render/MixedDrillGuidance.h"
#include "render/SaberTrail.h"
#include "render/SpatialCoachingIntent.h"
#include "tracking/TrackingFrameValidation.h"

namespace {

bool near(float a, float b, float eps = 1.0e-4f) {
    return std::fabs(a - b) <= eps;
}

bool nearVec3(const glm::vec3& a, const glm::vec3& b, float eps = 1.0e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

glm::vec3 translationOf(const glm::mat4& m) {
    return glm::vec3(m[3]);
}

float columnLength(const glm::mat4& m, int column) {
    return glm::length(glm::vec3(m[column]));
}

bool checkDronePresentationAdmission() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float max = std::numeric_limits<float>::max();
    const glm::vec4 ordinary = mdojo::marksmanChargeStyle(0.8f).tint(0);
    const glm::vec4 last = mdojo::marksmanChargeStyle(0.8f).tint(2);
    const glm::vec4 earlier = mdojo::marksmanChargeStyle(2.0f / 3.0f).tint(2);
    const glm::vec4 finished = mdojo::marksmanChargeStyle(1.0f).tint(2);
    if (last.r != ordinary.r || last.g <= ordinary.g || last.b <= ordinary.b ||
        last.a != 1.0f || earlier.b != 0.32f ||
        finished.b <= last.b || finished.b > 0.92f ||
        mdojo::marksmanChargeStyle(2.0f).tint(2) != finished ||
        mdojo::marksmanChargeStyle(nan).tint(2) != mdojo::marksmanChargeStyle(0.0f).tint(2) ||
        mdojo::marksmanChargeStyle(inf).tint(2) != mdojo::marksmanChargeStyle(0.0f).tint(2))
        return fail("final charge pip must brighten smoothly and remain finite and bounded");
    const float atThreshold = 2.0f / 3.0f;
    const float baseRadius = 0.034f * (0.75f + 0.45f * 0.8f);
    if (!near(mdojo::marksmanChargeStyle(0.8f).radius(0), baseRadius) ||
        !near(mdojo::marksmanChargeStyle(0.8f).radius(1), baseRadius) ||
        !near(mdojo::marksmanChargeStyle(0.8f).radius(2), baseRadius * (1.0f + 0.18f * 0.352f)) ||
        !near(mdojo::marksmanChargeStyle(atThreshold).radius(2),
              mdojo::marksmanChargeStyle(atThreshold).radius(0)) ||
        !near(mdojo::marksmanChargeStyle(1.0f).radius(2), 0.034f * 1.20f * 1.18f) ||
        mdojo::marksmanChargeStyle(2.0f).radius(2) != mdojo::marksmanChargeStyle(1.0f).radius(2) ||
        mdojo::marksmanChargeStyle(nan).radius(2) != mdojo::marksmanChargeStyle(0.0f).radius(2) ||
        mdojo::marksmanChargeStyle(inf).radius(2) != mdojo::marksmanChargeStyle(0.0f).radius(2))
        return fail("final charge pip shape must progress smoothly and remain bounded");
    // Compare every channel with the original independent formulas over the
    // full charge. One style must not leak the last-pip accent to earlier pips.
    for (int step = 0; step <= 100; ++step) {
        const float charge = static_cast<float>(step) / 100.0f;
        const float phase = glm::clamp((charge - 2.0f / 3.0f) * 3.0f, 0.0f, 1.0f);
        const float emphasis = phase * phase * (3.0f - 2.0f * phase);
        const auto style = mdojo::marksmanChargeStyle(charge);
        for (int pip = 0; pip < 3; ++pip) {
            const float accent = pip == 2 ? emphasis : 0.0f;
            const glm::vec4 tint(1.25f + charge, 0.78f + 0.55f * charge + 0.35f * accent,
                                 0.32f + 0.60f * accent, 1.0f);
            const float radius = 0.034f * (0.75f + 0.45f * charge) * (1.0f + 0.18f * accent);
            if (glm::length(style.tint(pip) - tint) > 1e-6f ||
                !near(style.radius(pip), radius, 1e-7f) ||
                !near(style.emission(pip), 0.5f * accent, 1e-7f))
                return fail("charge style must preserve each pip's original visual channels");
        }
    }
    if (!mdojo::dronePositionRenderable({1.0f, 2.0f, -3.0f}))
        return fail("finite drone position must remain drawable");
    for (float bad : {nan, inf, -inf}) {
        for (int axis = 0; axis < 3; ++axis) {
            glm::vec3 position(1.0f);
            position[axis] = bad;
            if (mdojo::dronePositionRenderable(position))
                return fail("non-finite drone position must not reach drawing");
        }
    }

    constexpr float radius = 0.297f;
    constexpr float pi = 3.14159265358979323846f;
    for (float timer : {0.0f, 0.22f, 0.45f}) {
        for (int pip = 0; pip < 3; ++pip) {
            const float angle = timer * 8.0f + float(pip) * (2.0f * pi / 3.0f);
            const glm::vec3 expected(std::cos(angle) * radius,
                                     std::sin(angle * 1.37f) * 0.075f,
                                     std::sin(angle) * radius);
            const auto offset = mdojo::marksmanChargePipOffset(timer, pip, radius);
            if (!offset || !nearVec3(*offset, expected))
                return fail("ordinary marksman charge orbit must remain unchanged");
        }
    }
    for (float bad : {nan, inf, -inf, max, max / 10.0f}) {
        if (mdojo::marksmanChargePipOffset(bad, 0, radius))
            return fail("invalid or overflowing charge phase must suppress pips");
    }
    if (mdojo::marksmanChargePipOffset(0.2f, -1, radius) ||
        mdojo::marksmanChargePipOffset(0.2f, 3, radius) ||
        mdojo::marksmanChargePipOffset(0.2f, 0, -1.0f) ||
        mdojo::marksmanChargePipOffset(0.2f, 0, nan))
        return fail("invalid pip parameters must not produce a transform");
    return true;
}

bool checkTargetArrival() {
    using namespace mdojo;
    Target target{{0.0f, 1.4f, -1.0f}};
    target.radius = 0.12f;
    const auto neutral = targetDrawState(target, 0.0f);
    for (const float value : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        target.arrival01 = value;
        const auto state = targetDrawState(target, 0.0f);
        const float expected = value * value * (3.0f - 2.0f * value);
        if (!state.visible || state.flashing ||
            !near(state.arrivalEmphasis, expected) ||
            !near(columnLength(state.model, 0), target.radius * (1.0f + 0.12f * expected)))
            return fail("target arrival must remain bounded and ease toward ordinary size");
    }
    for (const float bad : {-1.0f, std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::infinity()}) {
        target.arrival01 = bad;
        if (targetDrawState(target, 0.0f).arrivalEmphasis != 0.0f ||
            targetDrawState(target, 0.0f).model != neutral.model)
            return fail("invalid arrival must preserve the neutral target");
    }
    target.arrival01 = 2.0f;
    if (targetDrawState(target, 0.0f).arrivalEmphasis != 1.0f ||
        targetDrawState(target, 0.5f).arrivalEmphasis != 0.0f)
        return fail("arrival must clamp and yield to hit flash");
    target.alive = false;
    if (targetDrawState(target, 0.0f).arrivalEmphasis != 0.0f || targetDrawState(target, 0.0f).visible)
        return fail("arrival must never reveal a dead target");
    return true;
}

bool checkGripPoseModel() {
    mdojo::TrackingPose pose;
    pose.position[0] = 0.4f;
    pose.position[1] = 1.2f;
    pose.position[2] = -0.7f;
    pose.orientation[3] = 1.0f;

    const glm::mat4 model = mdojo::gripPoseModel(pose);
    if (!nearVec3(translationOf(model), glm::vec3(0.4f, 1.2f, -0.7f))) {
        return fail("grip pose translation mismatch");
    }
    return true;
}

bool checkPracticeRoundTargetTint() {
    const glm::vec4 base(0.7f, 0.8f, 0.9f, 0.6f);
    mdojo::PracticeRoundModel round;
    round.available = true;
    round.targetHitGoal = 5;
    for (unsigned hits : {0u, 1u, 2u, 3u, 5u, 6u}) {
        round.targetHits = hits;
        if (mdojo::practiceRoundTargetTint(base, round, false, false) != base)
            return fail("round hint must only appear one hit before the goal");
    }
    round.targetHits = 4;
    const auto hint = mdojo::practiceRoundTargetTint(base, round, false, false);
    if (!(hint.r > base.r && hint.b < base.b) || hint.a != base.a ||
        mdojo::practiceRoundTargetTint(base, round, true, false) != base ||
        mdojo::practiceRoundTargetTint(base, round, false, true) != base)
        return fail("round hint must preserve alpha and yield to flash and defense");
    // Draw tint multiplies a red target material and Room01s glow; the hint
    // must actually increase their green/red ratio for normal input tints.
    for (const glm::vec4 input : {glm::vec4(1.0f), glm::vec4(0.90f, 1.06f, 0.97f, 1.0f)}) {
        const auto warm = mdojo::practiceRoundTargetTint(input, round, false, false);
        if (!(warm.g * input.r > input.g * warm.r))
            return fail("round hint must shift the multiplied target toward amber");
    }
    round.available = false;
    if (mdojo::practiceRoundTargetTint(base, round, false, false) != base)
        return fail("unavailable round must not tint target");
    round.available = true;
    for (unsigned goal : {0u, 1u}) {
        round.targetHitGoal = goal;
        round.targetHits = 0;
        if (mdojo::practiceRoundTargetTint(base, round, false, false) != base)
            return fail("invalid or single-hit goals must not show an early hint");
    }
    return true;
}

bool checkPracticeTargetProgressPreservesAlpha() {
    using namespace mdojo;
    const glm::vec3 baseRgb(0.8f, 0.9f, 1.0f);
    PracticeRoundModel round{};
    round.available = true;
    round.targetHitGoal = 5;
    round.targetHits = 2;
    BasicDrillModel drill{};
    const auto check = [&](const glm::vec3& expectedRgb, bool flashing) {
        for (float alpha : {0.0f, 0.25f, 0.6f, 1.0f}) {
            const auto result = practiceTargetProgressTint(glm::vec4(baseRgb, alpha),
                                                            round, drill, flashing);
            if (result.a != alpha || !nearVec3(glm::vec3(result), expectedRgb))
                return false;
        }
        return true;
    };
    const glm::vec3 roundRgb = glm::mix(baseRgb, glm::vec3(0.72f, 1.16f, 0.88f),
                                        0.28f * (2.0f / 5.0f));
    if (!check(roundRgb, false) || !check(baseRgb, true))
        return fail("round progress must preserve input alpha and its established RGB blend");
    drill.available = true;
    drill.phase = BasicDrillPhase::Reach;
    drill.targetHitGoal = 5;
    drill.targetHits = 2;
    const glm::vec3 drillRgb = glm::mix(baseRgb, glm::vec3(0.68f, 1.18f, 0.92f),
                                        0.34f * (2.0f / 5.0f));
    if (!check(drillRgb, false) || !check(baseRgb, true))
        return fail("drill progress must preserve input alpha and its established RGB blend");
    drill.phase = BasicDrillPhase::Defense;
    if (!check(baseRgb * glm::vec3(0.58f, 0.62f, 0.66f), false))
        return fail("defense emphasis must preserve input alpha");
    drill.phase = BasicDrillPhase::Mixed;
    drill.defenseGoal = 2;
    drill.defenses = 2;
    const glm::vec3 mixedRgb = glm::mix(drillRgb, glm::vec3(0.62f, 1.14f, 1.30f), 0.25f);
    if (!check(mixedRgb, false))
        return fail("mixed reach guidance must preserve input alpha");
    return true;
}

bool checkMixedDefenseTargetGuidance() {
    const glm::vec4 base(0.8f, 0.9f, 1.0f, 0.6f);
    mdojo::PracticeRoundModel round;
    round.available = true;
    round.targetHitGoal = 5;
    round.targetHits = 4;
    mdojo::BasicDrillModel drill;
    drill.available = true;
    drill.phase = mdojo::BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.defenseGoal = 2;
    drill.targetHits = 3;
    drill.defenses = 1;
    const auto defense = mdojo::practiceTargetProgressTint(base, round, drill, false);
    if (!mdojo::basicDrillDefenseEmphasis(drill) ||
        mdojo::mixedDrillRemainingGoal(drill) == nullptr ||
        !near(defense.r, base.r * 0.58f) || !near(defense.g, base.g * 0.62f) ||
        !near(defense.b, base.b * 0.66f) || defense.a != base.a ||
        mdojo::practiceTargetProgressTint(base, round, drill, true) != base)
        return fail("mixed defense must subdue target and yield to hit flash");

    drill.targetHits = 2;
    drill.defenses = 2;
    if (mdojo::basicDrillDefenseEmphasis(drill) ||
        mdojo::practiceTargetProgressTint(base, round, drill, false) == defense)
        return fail("unfinished mixed reach must not receive defense emphasis");
    drill.targetHits = 3;
    if (mdojo::basicDrillDefenseEmphasis(drill))
        return fail("completed mixed model must not advertise remaining defense");
    drill.defenses = 1;
    drill.defenseGoal = 0;
    if (mdojo::basicDrillDefenseEmphasis(drill))
        return fail("invalid mixed goals must not assert defense emphasis");
    drill.phase = mdojo::BasicDrillPhase::Defense;
    if (!mdojo::basicDrillDefenseEmphasis(drill) ||
        mdojo::practiceTargetProgressTint(base, round, drill, false) != defense)
        return fail("existing defense-phase tint must remain unchanged");
    drill.available = false;
    if (mdojo::basicDrillDefenseEmphasis(drill) ||
        mdojo::practiceTargetProgressTint(base, round, drill, false) == defense)
        return fail("unavailable drill must preserve practice-round fallback");
    return true;
}

bool checkMixedReachTargetGuidance() {
    using namespace mdojo;
    const glm::vec4 base(0.8f, 0.9f, 1.0f, 0.6f);
    PracticeRoundModel round{};
    BasicDrillModel drill{};
    drill.available = true;
    drill.phase = BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.targetHits = 1;
    drill.defenseGoal = 2;
    drill.defenses = 2;
    const auto before = drill;
    const auto ordinary = practiceTargetProgressTint(base, round, drill, false, false);
    const auto reach = practiceTargetProgressTint(base, round, drill, false, true);
    if (mixedDrillRemainingObjective(drill) != MixedDrillObjective::Reach ||
        mixedDrillRemainingGoal(drill) == nullptr ||
        !(reach.b > ordinary.b && reach.g > ordinary.g && reach.r < ordinary.r) ||
        reach.a != ordinary.a || practiceTargetProgressTint(base, round, drill, true, true) != base)
        return fail("mixed reach cue must shift the target tint and yield to flash");
    const glm::vec4 prompt(0.2f, 0.5f, 1.2f, 1.0f);
    const auto activePrompt = practiceTargetPresentationTint(
        MovementPromptId::ReachOverhead, prompt, round, drill, false, true);
    const auto suppressedPrompt = practiceTargetPresentationTint(
        MovementPromptId::ReachOverhead, prompt, round, drill, false, false);
    if (activePrompt != suppressedPrompt)
        return fail("immediate reach coaching must retain priority over mixed reach tint");
    drill.defenses = 1;
    if (practiceTargetProgressTint(base, round, drill, false, true) !=
        practiceTargetProgressTint(base, round, drill, false, false))
        return fail("mixed reach tint must not appear before the defense goal is met");
    drill.defenses = 2;
    drill.targetHits = drill.targetHitGoal;
    if (practiceTargetProgressTint(base, round, drill, false, true) !=
        practiceTargetProgressTint(base, round, drill, false, false))
        return fail("completed mixed drill must not advertise remaining reach");
    drill = before;
    drill.defenseGoal = 0;
    if (practiceTargetProgressTint(base, round, drill, false, true) !=
        practiceTargetProgressTint(base, round, drill, false, false))
        return fail("invalid mixed goals must not create reach guidance");
    drill = before;
    drill.available = false;
    if (practiceTargetProgressTint(base, round, drill, false, true) !=
        practiceTargetProgressTint(base, round, drill, false, false))
        return fail("unavailable mixed drill must not create reach guidance");
    if (before.targetHits != 1 || before.defenses != 2 || before.targetHitGoal != 3)
        return fail("target presentation must not mutate the drill");
    return true;
}

bool checkFinalReachCreditTargetGuidance() {
    using namespace mdojo;
    PracticeRoundModel round{};
    BasicDrillModel drill{};
    drill.available = true;
    drill.phase = BasicDrillPhase::Reach;
    drill.targetHitGoal = 5;
    drill.targetHits = 4;
    const glm::vec4 base(0.8f, 0.9f, 1.0f, 0.6f);
    const auto plain = practiceTargetProgressTint(base, round, drill, false, false);
    const auto hint = practiceTargetProgressTint(base, round, drill, false, true);
    if (!basicDrillFinalReachCredit(drill, round, true) ||
        !(hint.g > plain.g && hint.r < plain.r) || hint.a != plain.a ||
        practiceTargetProgressTint(base, round, drill, true, true) != base)
        return fail("final reach credit must tint RGB while yielding to hit flash");
    const auto prompt = glm::vec4(0.2f, 0.5f, 1.2f, 1.0f);
    if (practiceTargetPresentationTint(MovementPromptId::ReachOverhead, prompt,
                                       round, drill, false, true) !=
        practiceTargetPresentationTint(MovementPromptId::ReachOverhead, prompt,
                                       round, drill, false, false))
        return fail("immediate target coaching must override final-credit tint");

    round.available = true;
    round.targetHitGoal = 5;
    round.targetHits = 4;
    if (basicDrillFinalReachCredit(drill, round, true) ||
        practiceTargetProgressTint(base, round, drill, false, true) !=
            practiceTargetProgressTint(base, round, drill, false, false))
        return fail("practice-round completion must retain priority");
    round.available = false;
    drill.phase = BasicDrillPhase::Mixed;
    drill.defenseGoal = 2;
    drill.defenses = 2;
    if (!basicDrillFinalReachCredit(drill, round, true))
        return fail("mixed reach remainder must admit final-credit cue");
    drill.defenses = 1;
    if (basicDrillFinalReachCredit(drill, round, true))
        return fail("unfinished mixed defense must suppress final-reach cue");
    drill.phase = BasicDrillPhase::Defense;
    if (basicDrillFinalReachCredit(drill, round, true))
        return fail("defense phase must not invite reach work");
    drill.phase = BasicDrillPhase::Reach;
    for (std::uint32_t hits : {0u, 3u, 5u, 6u}) {
        drill.targetHits = hits;
        if (basicDrillFinalReachCredit(drill, round, true))
            return fail("final credit cue must require exactly one remaining credit");
    }
    drill.targetHits = 4;
    if (basicDrillFinalReachCredit(drill, round, false))
        return fail("research guidance suppression must suppress final credit cue");
    drill.targetHitGoal = 1;
    drill.targetHits = 0;
    if (basicDrillFinalReachCredit(drill, round, true))
        return fail("single-credit goal must not appear nearly complete at startup");
    drill.targetHitGoal = std::numeric_limits<std::uint32_t>::max();
    drill.targetHits = drill.targetHitGoal - 1;
    if (!basicDrillFinalReachCredit(drill, round, true))
        return fail("final credit arithmetic must remain safe at the counter limit");
    drill.available = false;
    if (basicDrillFinalReachCredit(drill, round, true))
        return fail("unavailable drill must not advertise a final credit");
    return true;
}

bool checkTargetPresentationPriority() {
    mdojo::PracticeRoundModel round;
    round.available = true;
    round.targetHitGoal = 5;
    round.targetHits = 4;
    mdojo::BasicDrillModel drill;
    drill.available = true;
    drill.phase = mdojo::BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.targetHits = 3;
    drill.defenseGoal = 2;
    drill.defenses = 1;
    const glm::vec4 promptTint(0.2f, 0.5f, 1.2f, 0.6f);
    const glm::vec4 expectedPrompt(0.76f, 0.85f, 1.06f, 0.88f);
    const auto sameTint = [](const glm::vec4& a, const glm::vec4& b) {
        return nearVec3(glm::vec3(a), glm::vec3(b)) && near(a.a, b.a);
    };

    for (bool flashing : {false, true}) {
        for (bool allowMixed : {false, true}) {
            const auto tint = mdojo::practiceTargetPresentationTint(
                mdojo::MovementPromptId::ReachOverhead, promptTint,
                round, drill, flashing, allowMixed);
            if (!sameTint(tint, expectedPrompt))
                return fail("target coaching must keep its tint over progress and flash");
        }
    }

    const auto cleared = mdojo::practiceTargetPresentationTint(
        mdojo::MovementPromptId::None, promptTint, round, drill, false, true);
    if (!sameTint(cleared, glm::vec4(0.58f, 0.62f, 0.66f, 1.0f)))
        return fail("clearing coaching must restore mixed defense tint");
    const auto noMixed = mdojo::practiceTargetPresentationTint(
        mdojo::MovementPromptId::None, promptTint, round, drill, false, false);
    if (!sameTint(noMixed, glm::vec4(0.92928f, 1.21478f, 0.84232f, 1.0f)))
        return fail("clearing coaching without mixed guidance must restore round progress");
    const auto flashing = mdojo::practiceTargetPresentationTint(
        mdojo::MovementPromptId::None, promptTint, round, drill, true, true);
    if (!sameTint(flashing, glm::vec4(1.0f)))
        return fail("flash without coaching must suppress progress tint");
    if (!round.available || round.targetHitGoal != 5 || round.targetHits != 4 ||
        !drill.available || drill.phase != mdojo::BasicDrillPhase::Mixed ||
        drill.targetHitGoal != 3 || drill.targetHits != 3 ||
        drill.defenseGoal != 2 || drill.defenses != 1)
        return fail("target presentation must not mutate round or drill state");
    return true;
}

bool checkTargetCoachingAdmission() {
    using namespace mdojo;
    struct Case {
        MovementPromptId prompt;
        SpatialCoachingCue cue;
        bool targetReach;
    };
    const Case cases[] = {
        {MovementPromptId::None, SpatialCoachingCue::None, false},
        {MovementPromptId::ReachOverhead, SpatialCoachingCue::TargetReach, true},
        {MovementPromptId::ReachLow, SpatialCoachingCue::TargetReach, true},
        {MovementPromptId::ReachSideways, SpatialCoachingCue::TargetReach, true},
        {MovementPromptId::ReachCrossBody, SpatialCoachingCue::TargetReach, true},
        {MovementPromptId::OffHandPassive, SpatialCoachingCue::OffHandGuard, false},
        {MovementPromptId::HandAsymmetry, SpatialCoachingCue::OffHandMotion, false},
        {MovementPromptId::JerkyMotion, SpatialCoachingCue::SmoothArc, false},
    };
    PracticeRoundModel round;
    BasicDrillModel drill;
    for (const auto& sample : cases) {
        SessionReadView session;
        session.movementPrompt = sample.prompt;
        const auto intent = composeSpatialCoachingIntent(session);
        const auto targetPrompt = targetReachCoachingPrompt(intent);
        if (intent.cue != sample.cue || intent.prompt != sample.prompt ||
            targetPrompt != (sample.targetReach ? sample.prompt : MovementPromptId::None))
            return fail("only an admitted reach cue may supply the target prompt");
        const auto tint = practiceTargetPresentationTint(
            targetPrompt, targetPromptTint(targetPrompt), round, drill, false, true);
        const auto expected = sample.targetReach
            ? glm::mix(glm::vec4(1.0f), targetPromptTint(sample.prompt), 0.30f)
            : glm::vec4(1.0f);
        if (!nearVec3(glm::vec3(tint), glm::vec3(expected)) || !near(tint.a, expected.a))
            return fail("target tint must follow the admitted reach cue only");
        if (session.movementPrompt != sample.prompt)
            return fail("target coaching admission must not modify the session prompt");
    }

    SessionReadView paused;
    paused.movementPrompt = MovementPromptId::ReachOverhead;
    paused.basicPlayer.available = paused.basicPlayer.interactionPaused = true;
    const auto quiet = composeSpatialCoachingIntent(paused);
    if (targetReachCoachingPrompt(quiet) != MovementPromptId::None ||
        paused.movementPrompt != MovementPromptId::ReachOverhead)
        return fail("paused coaching must not tint targets or erase the raw prompt");
    paused.basicPlayer.interactionPaused = false;
    if (targetReachCoachingPrompt(composeSpatialCoachingIntent(paused)) !=
        MovementPromptId::ReachOverhead)
        return fail("resumed reach coaching must restore target admission");
    return true;
}

bool checkSharedMixedObjective() {
    using mdojo::MixedDrillObjective;
    struct Case {
        bool available;
        mdojo::BasicDrillPhase phase;
        unsigned targets, targetGoal, defenses, defenseGoal;
        MixedDrillObjective expected;
        const char* text;
    };
    const Case cases[] = {
        {true, mdojo::BasicDrillPhase::Mixed, 3, 3, 1, 2, MixedDrillObjective::Defense,
         "MIXED: DEFEND - 1 CREDIT LEFT"},
        {true, mdojo::BasicDrillPhase::Mixed, 4, 3, 0, 2, MixedDrillObjective::Defense,
         "MIXED: TARGET GOAL MET - DEFEND"},
        {true, mdojo::BasicDrillPhase::Mixed, 2, 3, 2, 2, MixedDrillObjective::Reach,
         "MIXED: REACH - 1 CREDIT LEFT"},
        {true, mdojo::BasicDrillPhase::Mixed, 0, 3, 3, 2, MixedDrillObjective::Reach,
         "MIXED: DEFENSE GOAL MET - REACH"},
        {true, mdojo::BasicDrillPhase::Mixed, 0, 3, 0, 2, MixedDrillObjective::None,
         "MIXED: REACH AND DEFEND"},
        {true, mdojo::BasicDrillPhase::Mixed, 2, 3, 1, 2, MixedDrillObjective::None,
         "MIXED: 1 CREDIT EACH - REACH/DEFEND"},
        {true, mdojo::BasicDrillPhase::Mixed, 3, 3, 2, 2, MixedDrillObjective::None, nullptr},
        {true, mdojo::BasicDrillPhase::Mixed, 3, 0, 0, 2, MixedDrillObjective::None, nullptr},
        {true, mdojo::BasicDrillPhase::Mixed, 3, 3, 0, 0, MixedDrillObjective::None, nullptr},
        {false, mdojo::BasicDrillPhase::Mixed, 3, 3, 0, 2, MixedDrillObjective::None, nullptr},
        {true, mdojo::BasicDrillPhase::Reach, 3, 3, 0, 2, MixedDrillObjective::None, nullptr},
    };
    for (const auto& sample : cases) {
        mdojo::BasicDrillModel drill;
        drill.available = sample.available;
        drill.phase = sample.phase;
        drill.targetHits = sample.targets;
        drill.targetHitGoal = sample.targetGoal;
        drill.defenses = sample.defenses;
        drill.defenseGoal = sample.defenseGoal;
        const auto* hint = mdojo::mixedDrillRemainingGoal(drill);
        if (mdojo::mixedDrillRemainingObjective(drill) != sample.expected ||
            mdojo::basicDrillDefenseEmphasis(drill) !=
                (sample.expected == MixedDrillObjective::Defense) ||
            ((hint == nullptr) != (sample.text == nullptr)) ||
            (hint && std::strcmp(hint, sample.text) != 0))
            return fail("shared Mixed objective must keep text and tint in agreement");
    }
    return true;
}

bool checkBladeModel() {
    mdojo::SaberSegment saber;
    saber.base = glm::vec3(0.0f, 1.0f, 0.0f);
    saber.tip = glm::vec3(0.0f, 3.0f, 0.0f);

    const glm::mat4 model = mdojo::saberBladeModel(saber, 0.03f);
    if (!nearVec3(translationOf(model), glm::vec3(0.0f, 2.0f, 0.0f))) {
        return fail("blade midpoint translation mismatch");
    }
    if (!near(columnLength(model, 0), 0.03f) ||
        !near(columnLength(model, 1), 2.0f) ||
        !near(columnLength(model, 2), 0.03f)) {
        return fail("blade model scale mismatch");
    }

    // Narrowing the filament/halo must never shorten or move gameplay reach.
    saber.base = glm::vec3(0.2f, 1.1f, -0.4f);
    saber.tip = saber.base + glm::normalize(glm::vec3(1.0f, 2.0f, -3.0f)) * 0.8f;
    for (const float radius : {mdojo::kSaberVisualCoreRadius,
                               mdojo::kSaberVisualAuraRadius}) {
        const glm::mat4 blade = mdojo::saberBladeModel(saber, radius);
        if (!nearVec3(glm::vec3(blade * glm::vec4(0, -0.5f, 0, 1)), saber.base) ||
            !nearVec3(glm::vec3(blade * glm::vec4(0, 0.5f, 0, 1)), saber.tip) ||
            !near(columnLength(blade, 0), radius)) {
            return fail("visual blade radii must preserve canonical emitter/tip");
        }
    }
    // Near-vertical poses must not snap to the Y axis: the visible core,
    // aura and collision segment share these exact endpoints.
    for (const glm::vec3 direction : {glm::vec3(0.01f, 1.0f, 0.006f),
                                      glm::vec3(-0.01f, -1.0f, 0.006f),
                                      glm::vec3(0, 1, 0), glm::vec3(0, -1, 0)}) {
        saber.tip = saber.base + glm::normalize(direction) * 0.8f;
        const glm::mat4 blade = mdojo::saberBladeModel(saber, mdojo::kSaberVisualCoreRadius);
        if (!nearVec3(glm::vec3(blade * glm::vec4(0, -0.5f, 0, 1)), saber.base, 1e-5f) ||
            !nearVec3(glm::vec3(blade * glm::vec4(0, 0.5f, 0, 1)), saber.tip, 1e-5f)) {
            return fail("near-vertical blade deviates from canonical endpoints");
        }
    }
    return true;
}

bool checkLiveSaberDrawState() {
    mdojo::TrackingPose pose;
    mdojo::SaberSegment saber{{0.2f, 1.0f, -0.4f}, {0.2f, 1.8f, -0.4f}};
    for (const glm::vec3 direction : {glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                                      glm::vec3(0.01f, 1, 0.006f), glm::vec3(1, 2, -3)}) {
        saber.tip = saber.base + glm::normalize(direction) * 0.8f;
        const auto state = mdojo::liveSaberDrawState(saber, true, pose);
        if (!state.visible || !mdojo::finiteSaberMatrix(state.grip) ||
            !mdojo::finiteSaberMatrix(state.blade)) return fail("valid live saber rejected");
        const auto aura = mdojo::saberCylinderAuraModel(state.blade);
        for (const auto& model : {state.blade, aura}) {
            if (!mdojo::finiteSaberMatrix(model) ||
                !nearVec3(glm::vec3(model * glm::vec4(0, -0.5f, 0, 1)), saber.base, 1e-5f) ||
                !nearVec3(glm::vec3(model * glm::vec4(0, 0.5f, 0, 1)), saber.tip, 1e-5f))
                return fail("live core and aura must share canonical endpoints");
        }
        if (!near(columnLength(aura, 0), mdojo::kSaberVisualAuraRadius) ||
            !near(columnLength(aura, 2), mdojo::kSaberVisualAuraRadius))
            return fail("live aura radial scale mismatch");
    }

    const auto good = saber;
    if (mdojo::liveSaberDrawState(good, false, pose).visible)
        return fail("invalid saber flag must reject draw");
    saber.tip = saber.base;
    if (mdojo::liveSaberDrawState(saber, true, pose).visible)
        return fail("degenerate saber must reject draw");
    saber.tip.x += 5.0e-7f;
    if (mdojo::liveSaberDrawState(saber, true, pose).visible)
        return fail("near-degenerate saber must reject draw");
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity()}) {
        saber = good;
        saber.tip.x = bad;
        if (mdojo::liveSaberDrawState(saber, true, pose).visible)
            return fail("non-finite saber must reject draw");
        auto badPose = pose;
        badPose.orientation[0] = bad;
        if (mdojo::liveSaberDrawState(good, true, badPose).visible)
            return fail("non-finite grip must reject draw");
    }
    const float max = std::numeric_limits<float>::max();
    saber = {{-max, 0, 0}, {max, 0, 0}};
    if (mdojo::liveSaberDrawState(saber, true, pose).visible)
        return fail("overflowing segment must reject draw");
    saber = {{max, 0, 0}, {max, 0.8f, 0}};
    if (mdojo::liveSaberDrawState(saber, true, pose).visible)
        return fail("overflowing midpoint must reject draw");
    if (!mdojo::liveSaberDrawState(good, true, pose).visible)
        return fail("valid saber must recover after rejection");
    return true;
}

bool checkSaberVisualThresholdContinuity() {
    const float boundary = std::sqrt(mdojo::kMinSaberVisualLengthSquared);
    const float below = std::nextafter(boundary, 0.0f);
    const float above = std::nextafter(boundary, std::numeric_limits<float>::infinity());
    const float lengths[] = {0.0f, below, boundary, above};
    const mdojo::TrackingPose pose;
    const mdojo::SaberSegment ordinary{{0, 0, 0}, {0, 0.8f, 0}};

    for (int i = 0; i < 4; ++i) {
        const mdojo::SaberSegment segment{{0, 0, 0}, {0, lengths[i], 0}};
        const glm::vec3 delta = segment.tip - segment.base;
        const float squared = glm::dot(delta, delta);
        const float threshold = mdojo::kMinSaberVisualLengthSquared;
        if ((i < 2 && !(squared < threshold)) ||
            (i == 2 && squared != threshold) || (i == 3 && !(squared > threshold)))
            return fail("threshold fixture must straddle the actual float squared boundary");
        const bool expected = i == 3;
        const auto state = mdojo::liveSaberDrawState(segment, true, pose);
        if (mdojo::usableSaberVisualLengthSquared(squared) != expected || state.visible != expected)
            return fail("shared saber admission and live state disagree at threshold");

        mdojo::SaberTrail trail;
        trail.observe(ordinary, true, 0.0f);
        if (trail.samples().size() != 1) return fail("trail fixture failed to seed");
        if (!expected) {
            trail.observe(segment, true, 0.04f);
            if (!trail.samples().empty() || mdojo::saberTrailLatestMotion01(trail) != 0.0f)
                return fail("rejected boundary saber must clear trail history");
        } else {
            // The accepted model must not take the identity fallback.
            if (!mdojo::finiteSaberMatrix(state.blade) ||
                !nearVec3(glm::vec3(state.blade * glm::vec4(0, -0.5f, 0, 1)), segment.base, 1e-11f) ||
                !nearVec3(glm::vec3(state.blade * glm::vec4(0, 0.5f, 0, 1)), segment.tip, 1e-11f))
                return fail("accepted boundary model must preserve blade endpoints");
            trail.reset();
            trail.observe(segment, true, 0.0f);
            if (trail.samples().size() != 1) return fail("accepted boundary saber must seed trail");
        }
        if (expected) trail.reset();
        trail.observe(ordinary, true, 0.0f);
        if (trail.samples().size() != 1 || !mdojo::liveSaberDrawState(ordinary, true, pose).visible)
            return fail("ordinary saber must recover after boundary input");
    }
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity()}) {
        if (mdojo::usableSaberVisualLengthSquared(invalid))
            return fail("non-finite squared saber length must be rejected");
    }
    return true;
}

bool checkRoom01sSaberGlow() {
    const glm::vec3 base(0.0f, 1.0f, 0.0f);
    const glm::vec3 tip(0.0f, 1.8f, 0.0f);
    constexpr float core = mdojo::kSaberVisualCoreRadius;
    constexpr float desired = 0.10f;
    for (const auto shape : {mdojo::Room01sGlowShape::Reference,
                             mdojo::Room01sGlowShape::Compact}) {
        const auto glow = mdojo::room01sSaberGlowProjection(
            base, tip, core, desired, glm::vec3(0, 1.4f, 2), shape);
        if (!(glow.ribbonOpacity > 0.0f) || glow.capOpacity != 0.0f ||
            !mdojo::finiteSaberMatrix(glow.ribbonModel) ||
            !nearVec3(glm::vec3(glow.ribbonModel * glm::vec4(0, 0, 0, 1)), base) ||
            !nearVec3(glm::vec3(glow.ribbonModel * glm::vec4(0, 1, 0, 1)), tip) ||
            columnLength(glow.ribbonModel, 0) > mdojo::room01sGlowShapeParams(shape).saberWorldRadius + 1e-6f)
            return fail("side-on saber glow must span the blade within its width budget");

        const auto cap = mdojo::room01sSaberGlowProjection(
            base, tip, core, desired, glm::vec3(0, 3.0f, 0), shape);
        if (!(cap.capOpacity > 0.0f) || cap.ribbonOpacity != 0.0f ||
            !mdojo::finiteSaberMatrix(cap.capModel) ||
            !nearVec3(translationOf(cap.capModel), tip) ||
            columnLength(cap.capModel, 0) > mdojo::room01sGlowShapeParams(shape).saberWorldRadius + 1e-6f)
            return fail("end-on saber glow must use a bounded cap at the nearer endpoint");
        const auto transition = mdojo::room01sSaberGlowProjection(
            base, tip, core, desired, tip + glm::normalize(glm::vec3(0.2f, 1, 0)) * 2.0f, shape);
        if (!(transition.ribbonOpacity > 0.0f && transition.capOpacity > 0.0f) ||
            !mdojo::finiteSaberMatrix(transition.ribbonModel) ||
            !mdojo::finiteSaberMatrix(transition.capModel) ||
            !nearVec3(glm::vec3(transition.ribbonModel * glm::vec4(0, 1, 0, 1)), tip) ||
            !nearVec3(translationOf(transition.capModel), tip))
            return fail("oblique transition must retain finite ribbon and cap at the blade tip");
    }
    const auto hidden = [](const mdojo::Room01sSaberGlowProjection& glow) {
        return glow.ribbonOpacity == 0.0f && glow.capOpacity == 0.0f;
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float max = std::numeric_limits<float>::max();
    if (!hidden(mdojo::room01sSaberGlowProjection(base, tip, core, desired, glm::vec3(nan, 0, 0))) ||
        !hidden(mdojo::room01sSaberGlowProjection(base, base, core, desired, glm::vec3(0, 0, 2))) ||
        !hidden(mdojo::room01sSaberGlowProjection(base, tip, core, desired, base)) ||
        !hidden(mdojo::room01sSaberGlowProjection(base, tip, core, desired, glm::vec3(max, 0, 0))))
        return fail("invalid, degenerate, near-eye, and overflowing glow inputs must be hidden");
    return true;
}

bool checkHandleFit() {
    const glm::mat4 fit = mdojo::saberHandleFitToAabb(
        glm::vec3(-1.0f, -2.0f, -1.0f),
        glm::vec3( 1.0f,  2.0f,  1.0f),
        0.20f);

    if (!near(columnLength(fit, 0), 0.10f) ||
        !near(columnLength(fit, 1), 0.10f) ||
        !near(columnLength(fit, 2), 0.10f)) {
        return fail("handle fit scale mismatch");
    }
    return true;
}

bool checkHandleDrawAdmission() {
    glm::mat4 grip(1.0f);
    grip[3] = glm::vec4(0.4f, 1.2f, -0.7f, 1.0f);
    glm::mat4 fit(1.0f);
    fit[3][2] = -0.1f;
    const auto imported = mdojo::saberHandleDrawModel(grip, &fit, 0.28f);
    const auto fallback = mdojo::saberHandleDrawModel(grip, nullptr, 0.28f);
    if (!imported || !fallback ||
        !nearVec3(translationOf(*imported), glm::vec3(0.4f, 1.2f, -0.8f)) ||
        !nearVec3(translationOf(*fallback), glm::vec3(0.4f, 1.2f, -0.84f)))
        return fail("ordinary imported and fallback handle placement must remain valid");

    const float max = std::numeric_limits<float>::max();
    grip[3][0] = max;
    fit[3][0] = max;
    if (!mdojo::finiteSaberMatrix(grip) || !mdojo::finiteSaberMatrix(fit) ||
        mdojo::saberHandleDrawModel(grip, &fit, 0.28f))
        return fail("finite handle inputs with overflowing composition must reject");
    grip = glm::mat4(1.0f);
    grip[2][2] = max;
    if (mdojo::saberHandleDrawModel(grip, nullptr, 2.0f))
        return fail("overflowing fallback handle composition must reject");
    grip = glm::mat4(1.0f);
    fit = glm::mat4(1.0f);
    if (!mdojo::saberHandleDrawModel(grip, &fit, 0.28f))
        return fail("valid handle must recover after rejection");
    return true;
}

bool checkTrackedHandMarker() {
    mdojo::TrackingPose pose;
    pose.position[0] = -0.25f;
    pose.position[1] = 1.10f;
    pose.position[2] = -0.60f;
    pose.orientation[3] = 1.0f;

    const glm::mat4 marker = mdojo::trackedHandMarkerModel(pose);
    if (!nearVec3(translationOf(marker), glm::vec3(-0.25f, 1.10f, -0.60f))) {
        return fail("tracked-hand marker translation mismatch");
    }
    if (!near(columnLength(marker, 0), 0.020f) ||
        !near(columnLength(marker, 1), 0.025f) ||
        !near(columnLength(marker, 2), 0.045f)) {
        return fail("tracked-hand marker scale mismatch");
    }
    return true;
}

bool checkOffHandGuardBeacon() {
    mdojo::TrackingFrame tracking;
    tracking.headsetTracked = 1;
    tracking.leftControllerTracked = 1;
    tracking.headsetPose.position[0] = 0.0f;
    tracking.headsetPose.position[1] = 1.60f;
    tracking.headsetPose.position[2] = 0.0f;
    tracking.headsetPose.orientation[3] = 1.0f;

    const mdojo::OffHandGuardBeaconState beacon = mdojo::offHandGuardBeaconState(tracking);
    if (!beacon.visible) return fail("off-hand prompt should expose a tracked guard station");
    if (!nearVec3(translationOf(beacon.model), glm::vec3(-0.38f, 1.10f, -0.40f))) {
        return fail("off-hand guard station must match the shared raised-guard posture");
    }
    if (!near(columnLength(beacon.model, 0), 0.075f) ||
        !(beacon.tint.g > beacon.tint.r)) {
        return fail("off-hand guard station must retain its compact green prompt vocabulary");
    }

    const float quarterTurn = std::acos(-1.0f) * 0.5f;
    tracking.headsetPose.orientation[1] = std::sin(quarterTurn * 0.5f);
    tracking.headsetPose.orientation[3] = std::cos(quarterTurn * 0.5f);
    const mdojo::OffHandGuardBeaconState turned = mdojo::offHandGuardBeaconState(tracking);
    if (!turned.visible ||
        !nearVec3(translationOf(turned.model), glm::vec3(-0.40f, 1.10f, 0.38f))) {
        return fail("off-hand guard station must rotate with headset yaw");
    }

    tracking.leftControllerTracked = 0;
    if (mdojo::offHandGuardBeaconState(tracking).visible) {
        return fail("an untracked off hand must not receive a guard station");
    }
    tracking.leftControllerTracked = 1;
    // Cue admission (which prompt may show the station) moved upstream to
    // SpatialCoachingIntent; this layer only maps an admitted cue to geometry.
    return true;
}

bool checkOffHandPresentationAdmission() {
    using namespace mdojo;
    TrackingFrame frame;
    frame.headsetTracked = frame.leftControllerTracked = 1;
    frame.headsetPose.position[1] = 1.6f;
    frame.leftControllerPose.position[0] = -0.3f;
    frame.leftControllerPose.position[1] = 1.1f;
    frame.leftControllerPose.position[2] = -0.4f;
    const auto marker = trackedOffHandMarkerDrawModel(frame);
    const auto guard = offHandGuardBeaconState(frame);
    const auto motion = offHandMotionBeaconState(frame);
    if (!marker || !guard.visible || !motion.visible ||
        !finiteSaberMatrix(*marker) || !finiteSaberMatrix(guard.model) ||
        !finiteSaberMatrix(motion.model) ||
        !nearVec3(translationOf(*marker), posePosition(frame.leftControllerPose)) ||
        !nearVec3(translationOf(motion.model), posePosition(frame.leftControllerPose)))
        return fail("ordinary tracked off-hand presentation must remain visible and finite");

    // A recorded 5.9 cm head/grip separation intersects the old proxy.
    auto nearHead = frame;
    nearHead.leftControllerPose = nearHead.headsetPose;
    nearHead.leftControllerPose.position[2] -= 0.059f;
    if (trackedOffHandMarkerDrawModel(nearHead))
        return fail("near-eye off-hand proxy must be suppressed");
    nearHead.leftControllerPose.position[2] = -0.21f;
    if (!trackedOffHandMarkerDrawModel(nearHead))
        return fail("proxy past the minimum head clearance must remain visible");
    nearHead.headsetTracked = 0;
    if (trackedOffHandMarkerDrawModel(nearHead))
        return fail("proxy needs a tracked headset for near-eye admission");
    nearHead.headsetTracked = 1;
    nearHead.leftControllerTracked = 0;
    if (trackedOffHandMarkerDrawModel(nearHead))
        return fail("untracked off hand must not draw a proxy");
    nearHead.leftControllerTracked = 1;
    nearHead.headsetPose.position[0] = std::numeric_limits<float>::infinity();
    if (trackedOffHandMarkerDrawModel(nearHead))
        return fail("nonfinite headset position must not draw a proxy");

    // Finite input can pass the canonical gate yet overflow quaternion products
    // in the presentation-only matrix and body-relative guard calculations.
    const float max = std::numeric_limits<float>::max();
    TrackingFrame extreme = frame;
    extreme.leftControllerPose.orientation[0] = max;
    extreme.leftControllerPose.orientation[1] = max;
    extreme.headsetPose.orientation[0] = max;
    extreme.headsetPose.orientation[1] = -max;
    extreme.headsetPose.orientation[2] = max;
    extreme.headsetPose.orientation[3] = max;
    if (trackingFrameValidationIssue(extreme, nullptr) != TrackingFrameValidationIssue::None)
        return fail("finite extreme pose fixture must pass canonical semantic admission");
    if (trackedHandMarkerDrawModel(extreme.leftControllerPose) ||
        offHandGuardBeaconState(extreme).visible)
        return fail("overflowing off-hand transforms must not be admitted for drawing");
    if (!offHandMotionBeaconState(extreme).visible ||
        extreme.headsetPose.orientation[0] != max ||
        extreme.leftControllerPose.orientation[0] != max)
        return fail("invalid orientation must not suppress position-only cue or alter tracking facts");

    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        for (int axis = 0; axis < 3; ++axis) {
            auto invalid = frame;
            invalid.leftControllerPose.position[axis] = bad;
            if (trackedHandMarkerDrawModel(invalid.leftControllerPose) ||
                offHandMotionBeaconState(invalid).visible)
                return fail("nonfinite hand position must suppress marker and motion beacon");
            invalid = frame;
            invalid.headsetPose.position[axis] = bad;
            if (offHandGuardBeaconState(invalid).visible)
                return fail("nonfinite head position must suppress guard beacon");
        }
    }
    frame.leftControllerTracked = 0;
    if (offHandGuardBeaconState(frame).visible || offHandMotionBeaconState(frame).visible)
        return fail("untracked off hand must suppress coaching beacons");
    return true;
}

bool checkReachFocusBeacon() {
    mdojo::ReachFocusHint hint;
    hint.valid = true;
    hint.head = glm::vec3(0.0f, 1.60f, 0.0f);
    hint.direction = glm::vec3(0.0f, 0.0f, -1.0f);
    hint.confidence = 1.0f;
    mdojo::TrackingFrame tracking;
    tracking.headsetTracked = 1;
    tracking.rightControllerTracked = 1;
    tracking.headsetPose.position[1] = 1.60f;
    tracking.rightControllerPose.position[1] = 1.60f;
    tracking.rightControllerPose.position[2] = -0.40f;

    const mdojo::ReachFocusBeaconState beacon = mdojo::reachFocusBeaconState(hint, tracking);
    if (!beacon.visible ||
        !nearVec3(translationOf(beacon.model), glm::vec3(0.0f, 1.60f, -0.72f)) ||
        !near(columnLength(beacon.model, 0), 0.095f)) {
        return fail("trusted reach hint must create a compact head-relative beacon");
    }
    if (!(beacon.tint.b > beacon.tint.r)) {
        return fail("reach beacon must use a distinct cool training tint");
    }
    if (!near(beacon.alignment01, 1.0f)) {
        return fail("right hand aligned with reach focus must receive full visual confirmation");
    }

    tracking.rightControllerPose.position[2] = 0.40f;
    const mdojo::ReachFocusBeaconState opposite = mdojo::reachFocusBeaconState(hint, tracking);
    if (!opposite.visible || !near(opposite.alignment01, 0.0f) ||
        !(columnLength(opposite.model, 0) < columnLength(beacon.model, 0))) {
        return fail("opposite hand direction must reduce reach-focus confirmation");
    }
    tracking.rightControllerPose.position[2] = -0.40f;

    hint.confidence = 0.24f;
    if (mdojo::reachFocusBeaconState(hint, tracking).visible) {
        return fail("cold reach hints must stay hidden");
    }
    hint.confidence = 1.0f;
    // Competition with a live prompt is arbitrated upstream by
    // SpatialCoachingIntent; this helper only maps an admitted hint to geometry.
    tracking.rightControllerTracked = 0;
    if (mdojo::reachFocusBeaconState(hint, tracking).visible) {
        return fail("untracked saber must not render stale reach-focus guidance");
    }
    return true;
}

bool checkReachFocusFiniteAdmission() {
    using namespace mdojo;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float max = std::numeric_limits<float>::max();
    const auto sameFloat = [](float a, float b) {
        return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
    };
    const auto sameHint = [&](const ReachFocusHint& a, const ReachFocusHint& b) {
        for (int axis = 0; axis < 3; ++axis) {
            if (!sameFloat(a.head[axis], b.head[axis]) ||
                !sameFloat(a.direction[axis], b.direction[axis])) return false;
        }
        return sameFloat(a.confidence, b.confidence) && a.valid == b.valid &&
               a.sector == b.sector && a.band == b.band;
    };
    const auto finiteBeacon = [](const ReachFocusBeaconState& beacon) {
        if (!std::isfinite(beacon.alignment01)) return false;
        for (int i = 0; i < 4; ++i) {
            if (!std::isfinite(beacon.tint[i])) return false;
            for (int j = 0; j < 4; ++j)
                if (!std::isfinite(beacon.model[i][j])) return false;
        }
        return true;
    };

    SessionReadView session;
    session.reachFocus.valid = true;
    session.reachFocus.head = {0.0f, 1.6f, 0.0f};
    session.reachFocus.direction = {0.0f, 0.0f, -1.0f};
    session.reachFocus.confidence = 0.75f;
    session.reachFocus.sector = 3;
    session.reachFocus.band = 2;
    TrackingFrame tracking;
    tracking.headsetTracked = tracking.rightControllerTracked = 1;
    tracking.headsetPose.position[1] = 1.6f;
    tracking.rightControllerPose.position[1] = 1.6f;
    tracking.rightControllerPose.position[2] = -0.4f;

    // Check the actual arbitration and projection while retaining the input
    // facts, including NaN bit patterns, as evidence rather than output state.
    const auto check = [&](const SessionReadView& input, const TrackingFrame& frame,
                           SpatialCoachingCue expectedCue, bool expectedVisible) {
        const ReachFocusHint hintBefore = input.reachFocus;
        const MovementPromptId promptBefore = input.movementPrompt;
        const TrackingFrame frameBefore = frame;
        const auto intent = composeSpatialCoachingIntent(input);
        const auto beacon = reachFocusBeaconState(input.reachFocus, frame);
        if (intent.cue != expectedCue || beacon.visible != expectedVisible ||
            !finiteBeacon(beacon) || !sameHint(input.reachFocus, hintBefore) ||
            input.movementPrompt != promptBefore ||
            frame.headsetTracked != frameBefore.headsetTracked ||
            frame.rightControllerTracked != frameBefore.rightControllerTracked)
            return false;
        for (int axis = 0; axis < 3; ++axis) {
            if (!sameFloat(frame.headsetPose.position[axis],
                           frameBefore.headsetPose.position[axis]) ||
                !sameFloat(frame.rightControllerPose.position[axis],
                           frameBefore.rightControllerPose.position[axis])) return false;
        }
        return true;
    };

    for (float bad : {nan, inf, -inf}) {
        auto invalid = session;
        invalid.reachFocus.confidence = bad;
        if (!check(invalid, tracking, SpatialCoachingCue::None, false))
            return fail("nonfinite reach confidence must not admit a cue or beacon");
        for (int axis = 0; axis < 3; ++axis) {
            for (int field = 0; field < 4; ++field) {
                auto invalidSession = session;
                auto invalidTracking = tracking;
                if (field == 0) invalidSession.reachFocus.head[axis] = bad;
                if (field == 1) invalidSession.reachFocus.direction[axis] = bad;
                if (field == 2) invalidTracking.headsetPose.position[axis] = bad;
                if (field == 3) invalidTracking.rightControllerPose.position[axis] = bad;
                if (!check(invalidSession, invalidTracking, SpatialCoachingCue::ReachFocus, false))
                    return fail("nonfinite reach geometry must not publish a beacon");
            }
        }
    }

    for (float confidence : {0.25f, 0.75f, 2.0f}) {
        auto valid = session;
        valid.reachFocus.confidence = confidence;
        const auto intent = composeSpatialCoachingIntent(valid);
        if (!check(valid, tracking, SpatialCoachingCue::ReachFocus, true) ||
            !near(intent.strength01, confidence > 1.0f ? 1.0f : confidence))
            return fail("finite reach confidence at or above the threshold must be admitted and bounded");
    }
    auto below = session;
    below.reachFocus.confidence = std::nextafter(0.25f, 0.0f);
    if (!check(below, tracking, SpatialCoachingCue::None, false))
        return fail("reach confidence below the threshold must stay hidden");

    auto invalidDirection = session;
    invalidDirection.reachFocus.direction = {0.0001f, 0.0f, 0.0f};
    if (!check(invalidDirection, tracking, SpatialCoachingCue::ReachFocus, false))
        return fail("near-zero reach direction must not produce a beacon");
    invalidDirection.reachFocus.direction = {max, 0.0f, 0.0f};
    if (!check(invalidDirection, tracking, SpatialCoachingCue::ReachFocus, false))
        return fail("overflowing reach direction norm must not produce a beacon");

    auto overflowTracking = tracking;
    overflowTracking.rightControllerPose.position[0] = max;
    if (!check(session, overflowTracking, SpatialCoachingCue::ReachFocus, false))
        return fail("overflowing hand offset norm must not produce a beacon");
    overflowTracking.headsetPose.position[0] = -max;
    if (!check(session, overflowTracking, SpatialCoachingCue::ReachFocus, false))
        return fail("overflowing hand subtraction must not produce a beacon");

    auto handAtHead = tracking;
    handAtHead.rightControllerPose = handAtHead.headsetPose;
    if (!check(session, handAtHead, SpatialCoachingCue::ReachFocus, true) ||
        !near(reachFocusBeaconState(session.reachFocus, handAtHead).alignment01, 0.5f))
        return fail("hand at head must retain a neutral reach beacon");
    for (int lost = 0; lost < 2; ++lost) {
        auto untracked = tracking;
        if (lost == 0) untracked.headsetTracked = 0;
        else untracked.rightControllerTracked = 0;
        if (!check(session, untracked, SpatialCoachingCue::ReachFocus, false))
            return fail("reach beacon requires both tracked poses");
    }
    auto priority = session;
    priority.movementPrompt = MovementPromptId::OffHandPassive;
    if (!check(priority, tracking, SpatialCoachingCue::OffHandGuard, true))
        return fail("immediate corrective prompt must retain priority over reach focus");
    return true;
}

bool checkTargetDrawState() {
    mdojo::Target target;
    target.position = glm::vec3(0.5f, 1.25f, -0.5f);
    target.radius = 0.2f;

    const mdojo::TargetDrawState alive = mdojo::targetDrawState(target, 0.0f);
    if (!alive.visible || alive.flashing || alive.flash01 != 0.0f)
        return fail("alive target visibility or flash mismatch");
    if (!nearVec3(translationOf(alive.model), target.position)) {
        return fail("alive target translation mismatch");
    }
    if (!near(columnLength(alive.model, 0), 0.2f) || alive.radius != alive.model[0][0])
        return fail("alive target scale mismatch");

    const mdojo::TargetDrawState inhale = mdojo::targetDrawState(target, 0.0f, 0.5f);
    if (!inhale.visible || !near(columnLength(inhale.model, 0), 0.22f)) {
        return fail("guidance half-cycle did not gently expand the live target");
    }

    // Check the whole phase interval and clamped edges against the original
    // breathing curve, including the phase-zero Basic fast path.
    for (float phase : {-1.0f, 0.0f, 0.125f, 0.25f, 0.5f, 0.75f, 1.0f, 2.0f}) {
        const float clamped = glm::clamp(phase, 0.0f, 1.0f);
        const float expected = target.radius *
            (1.0f + 0.05f * (1.0f - std::cos(6.28318530718f * clamped)));
        const auto projected = mdojo::targetDrawState(target, 0.0f, phase);
        if (!projected.visible || projected.flashing || projected.radius != projected.model[0][0] ||
            !near(columnLength(projected.model, 0), expected))
            return fail("live target breathing curve or phase bounds changed");
    }

    target.alive = false;
    const mdojo::TargetDrawState hidden = mdojo::targetDrawState(target, 0.0f);
    if (hidden.visible || hidden.radius != 0.0f) return fail("dead target without flash should be hidden");

    const mdojo::TargetDrawState flash = mdojo::targetDrawState(target, 0.5f);
    if (!flash.visible || !flash.flashing || flash.flash01 != 0.5f)
        return fail("flashing target visibility or flash mismatch");
    if (!near(columnLength(flash.model, 0), 0.35f) || flash.radius != flash.model[0][0])
        return fail("flashing target scale mismatch");
    for (float phase : {-1.0f, 0.0f, 0.25f, 0.5f, 1.0f, 2.0f}) {
        const auto projected = mdojo::targetDrawState(target, 0.5f, phase);
        if (!projected.visible || !projected.flashing || projected.model != flash.model)
            return fail("cut-target scale must not depend on guidance phase");
    }
    const auto fullFlash = mdojo::targetDrawState(target, 1.0f);
    for (const float flashValue : {1.5f, 2.0f, std::numeric_limits<float>::max()}) {
        const auto bounded = mdojo::targetDrawState(target, flashValue);
        if (!bounded.visible || !bounded.flashing || bounded.flash01 != 1.0f ||
            bounded.model != fullFlash.model)
            return fail("finite overfull target flash must match the full flash projection");
    }
    for (const float flashValue : {-1.0f, -std::numeric_limits<float>::max(),
                                   std::numeric_limits<float>::quiet_NaN(),
                                   std::numeric_limits<float>::infinity(),
                                   -std::numeric_limits<float>::infinity()}) {
        const auto bounded = mdojo::targetDrawState(target, flashValue);
        if (bounded.visible || bounded.flash01 != 0.0f)
            return fail("nonpositive or nonfinite dead-target flash must remain hidden");
    }
    target.alive = true;
    if (mdojo::targetDrawState(target, 2.0f).model !=
            mdojo::targetDrawState(target, 1.0f).model ||
        mdojo::targetDrawState(target, -1.0f).flashing)
        return fail("live-target flash bounds must preserve its normal geometry");
    return true;
}

bool checkTargetSaberProximityCue() {
    mdojo::Target target;
    target.position = glm::vec3(0.0f, 1.0f, 0.0f);
    target.radius = 0.2f;

    const mdojo::SaberSegment nearSaber{
        glm::vec3(-0.5f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.0f)};
    if (!near(mdojo::targetSaberProximity01(target, nearSaber, true), 1.0f)) {
        return fail("saber through target should fully engage proximity cue");
    }

    const mdojo::SaberSegment farSaber{
        glm::vec3(-0.5f, 3.0f, 0.0f), glm::vec3(0.5f, 3.0f, 0.0f)};
    if (!near(mdojo::targetSaberProximity01(target, farSaber, true), 0.0f)) {
        return fail("far saber should not engage proximity cue");
    }
    if (!near(mdojo::targetSaberProximity01(target, nearSaber, false), 0.0f)) {
        return fail("untracked saber must not create a presentation cue");
    }

    const glm::mat4 halo = mdojo::targetProximityHaloModel(target, 1.0f);
    if (!nearVec3(translationOf(halo), target.position) ||
        !near(columnLength(halo, 0), target.radius * 1.40f)) {
        return fail("proximity halo model mismatch");
    }

    const glm::mat4 energizedHalo = mdojo::targetProximityHaloModel(target, 1.0f, 1.0f);
    if (!nearVec3(translationOf(energizedHalo), target.position) ||
        !near(columnLength(energizedHalo, 0), target.radius * 1.52f) ||
        !(columnLength(energizedHalo, 0) > columnLength(halo, 0))) {
        return fail("near fast saber should expand the existing proximity halo");
    }

    const glm::mat4 distantSwingHalo = mdojo::targetProximityHaloModel(target, 0.0f, 1.0f);
    if (!near(columnLength(distantSwingHalo, 0), target.radius * 1.10f)) {
        return fail("swing energy must not create a halo response without proximity");
    }
    return true;
}

bool checkInvalidTargetPresentation() {
    mdojo::Target target;
    target.position = {0.0f, 1.0f, 0.0f};
    target.radius = 0.2f;
    const mdojo::SaberSegment saber{{-0.5f, 1.0f, 0.0f}, {0.5f, 1.0f, 0.0f}};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (float invalid : {nan, inf, -inf}) {
        auto badTarget = target;
        badTarget.position.x = invalid;
        if (mdojo::targetDrawState(badTarget, 0.0f).visible ||
            mdojo::targetSaberProximity01(badTarget, saber, true) != 0.0f)
            return fail("invalid target position must not reach presentation");
        badTarget = target;
        badTarget.radius = invalid;
        if (mdojo::targetDrawState(badTarget, 0.0f).visible ||
            mdojo::targetSaberProximity01(badTarget, saber, true) != 0.0f)
            return fail("invalid target radius must not reach presentation");
        auto badSaber = saber;
        badSaber.tip.x = invalid;
        if (mdojo::targetSaberProximity01(target, badSaber, true) != 0.0f)
            return fail("invalid saber must not create proximity feedback");
        const auto neutral = mdojo::targetDrawState(target, invalid, invalid);
        if (!neutral.visible || neutral.flashing || neutral.flash01 != 0.0f ||
            !mdojo::finiteSaberMatrix(neutral.model) ||
            !near(columnLength(neutral.model, 0), target.radius))
            return fail("invalid optional animation values must use neutral presentation");
    }
    auto hugeTarget = target;
    hugeTarget.radius = 1.0e20f;
    const auto large = mdojo::targetDrawState(hugeTarget, 0.0f);
    if (!large.visible || !std::isfinite(large.radius) || large.radius != hugeTarget.radius ||
        large.radius != large.model[0][0])
        return fail("finite target radius must not overflow through matrix-length recovery");
    hugeTarget.radius = std::numeric_limits<float>::max();
    if (mdojo::targetDrawState(hugeTarget, 0.0f, 0.5f).visible ||
        mdojo::targetSaberProximity01(hugeTarget, saber, true) != 0.0f)
        return fail("overflowing target projection must fail closed");
    return true;
}

bool checkTargetPromptTint() {
    const glm::vec4 neutral = mdojo::targetPromptTint(mdojo::MovementPromptId::None);
    if (!nearVec3(glm::vec3(neutral), glm::vec3(1.0f))) {
        return fail("no movement prompt must preserve the neutral target tint");
    }

    const glm::vec4 overhead = mdojo::targetPromptTint(mdojo::MovementPromptId::ReachOverhead);
    const glm::vec4 offHand = mdojo::targetPromptTint(mdojo::MovementPromptId::OffHandPassive);
    if (!(overhead.r > overhead.b && offHand.g > offHand.r)) {
        return fail("movement prompt target tints must retain distinct coaching vocabulary");
    }
    return true;
}

bool checkRoom01sTargetGlow() {
    const glm::vec3 center(0.0f, 1.4f, -2.0f);
    const glm::vec3 viewer(0.0f, 1.6f, 0.0f);
    for (const auto shape : {mdojo::Room01sGlowShape::Reference,
                             mdojo::Room01sGlowShape::Compact}) {
        const auto glow = mdojo::room01sTargetGlowProjection(center, 0.12f, 0.20f, viewer, shape);
        const auto ground = mdojo::room01sTargetFloorGroundingProjection(center, 0.12f, 0.20f, shape);
        const auto maxRadius = mdojo::room01sGlowShapeParams(shape).targetWorldRadius;
        if (!glow.visible || !ground.visible || !mdojo::finiteSaberMatrix(glow.model) ||
            !mdojo::finiteSaberMatrix(ground.model) ||
            !nearVec3(translationOf(glow.model), center) ||
            !nearVec3(translationOf(ground.model), glm::vec3(center.x, 0.604f, center.z)) ||
            columnLength(glow.model, 0) > maxRadius || columnLength(ground.model, 0) > maxRadius ||
            glow.opacityScale <= 0.0f || glow.opacityScale > 1.0f ||
            ground.opacityScale <= 0.0f || ground.opacityScale > 1.0f) {
            return fail("ordinary target glow projections must be finite, positioned and bounded");
        }
        if (mdojo::room01sTargetGlowProjection(center, 0.12f, 0.20f, center, shape).visible ||
            mdojo::room01sTargetFloorGroundingProjection({0, 0.6f, 0}, 0.12f, 0.20f, shape).visible ||
            mdojo::room01sTargetFloorGroundingProjection({0, 3.3f, 0}, 0.12f, 0.20f, shape).visible) {
            return fail("target glow must reject near-viewer and out-of-range floor cases");
        }
    }
    for (float floorY : {std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity(),
                         -std::numeric_limits<float>::infinity()}) {
        const auto ground = mdojo::room01sTargetFloorGroundingProjection(
            center, 0.12f, 0.20f, mdojo::Room01sGlowShape::Compact, floorY);
        if (ground.visible || !mdojo::finiteSaberMatrix(ground.model) ||
            !std::isfinite(ground.opacityScale)) {
            return fail("invalid floor height must return a finite, invisible projection");
        }
    }
    return true;
}

bool checkGenericCullingEligibility() {
    mgfx::DrawQueue::Item opaque;
    if (mgfx::DrawQueue::usesGenericCulling(opaque)) {
        return fail("opaque item without prepared valid bounds must stay direct");
    }
    if (opaque.cullingIndex != mgfx::DrawQueue::Item::kNoCullingIndex) {
        return fail("new draw item should not carry a stale culling index");
    }

    opaque.bounds.radius = 1.0f;
    if (mgfx::DrawQueue::assignGenericCullingIndices({&opaque, 1}) != 1 ||
        !opaque.worldBoundsValid || !mgfx::DrawQueue::usesGenericCulling(opaque)) {
        return fail("bounded CPU-authored opaque item should enter generic culling");
    }

    // Keep valid bounds in every negative case so each exclusion is independent.
    mgfx::DrawQueue::Item translucent = opaque;
    translucent.translucent = true;
    if (mgfx::DrawQueue::usesGenericCulling(translucent)) {
        return fail("translucent item must retain direct playback");
    }

    mgfx::DrawQueue::Item externalIndirect = opaque;
    externalIndirect.isIndirect = true;
    if (mgfx::DrawQueue::usesGenericCulling(externalIndirect)) {
        return fail("external indirect item must retain its command ownership");
    }
    mgfx::DrawQueue::Item skinned = opaque;
    skinned.hasSkinning = true;
    if (mgfx::DrawQueue::usesGenericCulling(skinned)) {
        return fail("skinned item cannot use a static bound for generic culling");
    }
    mgfx::DrawQueue::Item optedOut = opaque;
    optedOut.cullingEligible = false;
    if (mgfx::DrawQueue::usesGenericCulling(optedOut)) {
        return fail("valid bounds must not override authored culling opt-out");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkDronePresentationAdmission()) return 1;
    if (!checkTargetArrival()) return 1;
    if (!checkPracticeRoundTargetTint()) return 1;
    if (!checkPracticeTargetProgressPreservesAlpha()) return 1;
    if (!checkMixedDefenseTargetGuidance()) return 1;
    if (!checkMixedReachTargetGuidance()) return 1;
    if (!checkFinalReachCreditTargetGuidance()) return 1;
    if (!checkTargetPresentationPriority()) return 1;
    if (!checkTargetCoachingAdmission()) return 1;
    if (!checkSharedMixedObjective()) return 1;
    if (!checkGripPoseModel()) return 1;
    if (!checkBladeModel()) return 1;
    if (!checkLiveSaberDrawState()) return 1;
    if (!checkSaberVisualThresholdContinuity()) return 1;
    if (!checkRoom01sSaberGlow()) return 1;
    if (!checkHandleFit()) return 1;
    if (!checkHandleDrawAdmission()) return 1;
    if (!checkTrackedHandMarker()) return 1;
    if (!checkOffHandGuardBeacon()) return 1;
    if (!checkOffHandPresentationAdmission()) return 1;
    if (!checkReachFocusBeacon()) return 1;
    if (!checkReachFocusFiniteAdmission()) return 1;
    if (!checkTargetDrawState()) return 1;
    if (!checkTargetSaberProximityCue()) return 1;
    if (!checkInvalidTargetPresentation()) return 1;
    if (!checkTargetPromptTint()) return 1;
    if (!checkRoom01sTargetGlow()) return 1;
    if (!checkGenericCullingEligibility()) return 1;
    std::printf("render state contract ok\n");
    return 0;
}
