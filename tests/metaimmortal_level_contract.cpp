#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include "app/SessionRuntime.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"

// Contract for the MeTaImmOrTaL combat campaign built on the shared CombatArena:
//   Level 1 (Marksman)  — purist deflection: only marksman drones, they fire
//                         deflectable bolts.
//   Level 2 (Buzzsaw)   — purist intercept: only buzzsaw drones, they NEVER
//                         fire; holding the blade in the lunge path kills, and
//                         an undefended lunge damages the player.
//   Survival            — endless mixed; the run ends when the hull is depleted.
// Plus determinism: two systems fed identical frames agree.

namespace {

using mdojo::CombatArena;
using mdojo::Drone;
using mdojo::DroneVariant;
using mdojo::ImmortalLevel;
using mdojo::LevelDirector;
using mdojo::MeTaImmOrTaLSystem;
using mdojo::ReachFocusHint;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

TrackingFrame headFrame(bool saberTracked, glm::vec3 saberPos = glm::vec3(0.0f)) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[0] = 0.0f;
    f.headsetPose.position[1] = 1.7f;
    f.headsetPose.position[2] = 0.0f;

    f.rightControllerTracked = saberTracked ? 1 : 0;
    f.rightControllerPose.position[0] = saberPos.x;
    f.rightControllerPose.position[1] = saberPos.y;
    f.rightControllerPose.position[2] = saberPos.z;
    // Identity orientation → blade runs along -Z from the controller position.
    f.rightControllerPose.orientation[3] = 1.0f;
    return f;
}

bool checkMarksmanLevelIsPuristDeflection() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Marksman);
    const TrackingFrame f = headFrame(false);  // no saber: just watch them fire

    bool sawBolt = false;
    double t = 0.0;
    for (int i = 0; i < 60 * 6; ++i) {  // 6 s
        t += kDt;
        game.update(t, kDt, kDt, f);
        for (const mdojo::Bolt& b : game.arena().bolts()) sawBolt |= b.active;
    }

    if (game.level() != ImmortalLevel::Marksman) return fail("Level 1 advanced early");
    if (game.arena().drones().empty()) return fail("Level 1 spawned no drones");
    for (const Drone& d : game.arena().drones()) {
        if (d.variant != DroneVariant::Marksman) {
            return fail("Level 1 is not purist — a non-marksman drone spawned");
        }
    }
    if (!sawBolt) return fail("Level 1 marksman drones never fired a bolt");
    return true;
}

bool checkBuzzsawLevelInterceptAndContactKill() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Buzzsaw);

    // First frame spawns the roster; read drone[0] and hold the blade on the
    // midpoint of its lunge path so the charge crashes into the blade.
    TrackingFrame f = headFrame(false);
    game.update(kDt, kDt, kDt, f);
    if (game.arena().drones().empty()) return fail("Level 2 spawned no drones");
    for (const Drone& d : game.arena().drones()) {
        if (d.variant != DroneVariant::Buzzsaw) {
            return fail("Level 2 is not purist — a non-buzzsaw drone spawned");
        }
    }

    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 anchor0 = game.arena().drones()[0].anchor;
    const glm::vec3 intercept = glm::mix(anchor0, head, 0.5f);
    f = headFrame(true, intercept);

    bool sawBolt = false;
    double t = kDt;
    for (int i = 0; i < 60 * 15 && game.score() == 0; ++i) {  // up to 15 s
        t += kDt;
        game.update(t, kDt, kDt, f);
        for (const mdojo::Bolt& b : game.arena().bolts()) sawBolt |= b.active;
    }

    if (sawBolt) return fail("Level 2 buzzsaw drones fired bolts (should be melee-only)");
    if (game.arena().deflections() != 0) return fail("Level 2 registered a bolt deflection");
    if (game.score() == 0) return fail("holding the blade in the lunge path never killed");
    return true;
}

bool checkBuzzsawLungeHitsUndefendedPlayer() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Buzzsaw);
    const TrackingFrame f = headFrame(false);  // saber untracked → no intercept

    double t = 0.0;
    for (int i = 0; i < 60 * 15 && game.health() >= MeTaImmOrTaLSystem::kMaxHealth; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    if (game.health() >= MeTaImmOrTaLSystem::kMaxHealth) {
        return fail("undefended player never took a buzzsaw lunge hit");
    }
    return true;
}

bool checkSurvivalEndsOnDeath() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Survival);
    const TrackingFrame f = headFrame(false);  // never defend

    double t = 0.0;
    for (int i = 0; i < 60 * 300 && !game.gameOver(); ++i) {  // cap at 5 min
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    if (!game.gameOver()) return fail("survival never ended despite an idle player");
    if (game.health() > 0.0f) return fail("survival ended with hull remaining");
    return true;
}

// A player who survives the timed purist stages advances Marksman → Buzzsaw →
// Survival, and the director records two cleared stages. Driven at the director
// level with a pinned-healthy player so progression is tested independently of
// combat damage.
bool checkCampaignClearsPuristStages() {
    LevelDirector dir(ImmortalLevel::Marksman);
    CombatArena arena;
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 60 * 95; ++i) {  // > 2 × 45 s purist stages
        dir.prepare(arena);
        dir.advance(dt, CombatArena::Events{}, /*playerHealth=*/100.0f, arena);
    }
    if (dir.stagesCleared() != 2) return fail("campaign did not clear both purist stages");
    if (dir.level() != ImmortalLevel::Survival) return fail("campaign did not reach survival");
    if (dir.gameOver()) return fail("survival ended despite a healthy player");
    return true;
}

// Survival mixes marksman + buzzsaw drones in the same frame; a lunge hit must
// be tagged distinctly from a bolt hit so the owning system can charge the
// correct (higher) buzzsaw damage rather than mischarging the bolt rate.
// Driven directly against a bare CombatArena (bypassing LevelDirector/
// MeTaImmOrTaLSystem) so the check is deterministic and isolates the field
// this contract is actually about.
bool checkArenaTagsLungeHitsSeparatelyFromBoltHits() {
    CombatArena arena;
    arena.addDrone(DroneVariant::Buzzsaw, glm::vec3(0.0f, 1.7f, -2.0f), 0.0f);

    CombatArena::Input in;
    in.head       = glm::vec3(0.0f, 1.7f, 0.0f);
    in.saberValid = false;  // undefended: nothing intercepts the lunge

    double t = 0.0;
    for (int i = 0; i < 60 * 10; ++i) {  // up to 10 s to telegraph + lunge in
        t += kDt;
        in.appTime = t;
        in.dt      = kDt;
        const CombatArena::Events ev = arena.update(in);
        if (ev.playerHits > 0) {
            if (ev.playerHitsLunge != ev.playerHits) {
                return fail("a buzzsaw lunge hit was not tagged as playerHitsLunge");
            }
            return true;
        }
    }
    return fail("undefended buzzsaw drone never landed a lunge hit to check");
}

// CombatArena receives a copied head position and its validity bit separately.
// Prove a default/fallback head cannot start a marksman attack or advance a
// buzzsaw into a player hit, and that valid tracking resumes both rules.
bool checkArenaDefersHeadRelativeActionsDuringHeadLoss() {
    CombatArena marksman;
    marksman.addDrone(DroneVariant::Marksman, glm::vec3(0.0f, 1.7f, -3.0f), 0.0f);
    CombatArena::Input in;
    in.head = glm::vec3(0.0f);  // representative recorder fallback pose
    in.headTracked = false;
    in.saberValid = false;
    for (int i = 0; i < 60 * 5; ++i) {
        in.appTime += kDt;
        in.dt = kDt;
        marksman.update(in);
    }
    for (const mdojo::Bolt& bolt : marksman.bolts()) {
        if (bolt.active) return fail("untracked head started a marksman attack");
    }
    in.headTracked = true;
    bool resumedMarksman = false;
    for (int i = 0; i < 60 * 5 && !resumedMarksman; ++i) {
        in.appTime += kDt;
        for (const mdojo::Bolt& bolt : marksman.bolts()) resumedMarksman |= bolt.active;
        marksman.update(in);
    }
    if (!resumedMarksman) return fail("marksman did not resume after head tracking returned");

    CombatArena buzzsaw;
    buzzsaw.addDrone(DroneVariant::Buzzsaw, glm::vec3(0.0f, 1.7f, -2.0f), 0.0f);
    in = {};
    in.head = glm::vec3(0.0f, 1.7f, 0.0f);
    in.headTracked = false;
    in.saberValid = false;
    for (int i = 0; i < 60 * 5; ++i) {
        in.appTime += kDt;
        in.dt = kDt;
        if (buzzsaw.update(in).playerHits != 0) {
            return fail("untracked head received a buzzsaw hit");
        }
    }
    in.headTracked = true;
    bool resumedBuzzsaw = false;
    for (int i = 0; i < 60 * 10 && !resumedBuzzsaw; ++i) {
        in.appTime += kDt;
        in.dt = kDt;
        resumedBuzzsaw = buzzsaw.update(in).playerHits > 0;
    }
    if (!resumedBuzzsaw) return fail("buzzsaw did not resume after head tracking returned");
    return true;
}

bool checkCampaignHeadLossPausesStageClock() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Marksman);
    TrackingFrame tracked = headFrame(false);
    game.update(kDt, kDt, kDt, tracked);  // setup plus one valid stage tick
    const float before = game.summary().stageSeconds;

    TrackingFrame lost = tracked;
    lost.headsetTracked = 0;
    lost.headsetPose = {};
    for (int i = 0; i < 60 * 5; ++i) game.update(kDt, kDt, kDt, lost);
    if (game.summary().stageSeconds != before) {
        return fail("campaign stage clock advanced during head tracking loss");
    }

    game.update(kDt, kDt, kDt, tracked);
    if (game.summary().stageSeconds <= before) {
        return fail("campaign stage clock did not resume with tracked head");
    }
    return true;
}

class ContinuityCampaign : public MeTaImmOrTaLSystem {
public:
    using MeTaImmOrTaLSystem::MeTaImmOrTaLSystem;

    void addDeadActor() {
        auto& dead = m_arena.addDrone(DroneVariant::Buzzsaw, glm::vec3(20, 2, -5), 0.0f);
        dead.alive = false;
        dead.respawnIn = 60.0f;
    }

    void delayAttacks(float seconds) { m_arena.quiesceThreats(seconds); }
};

bool hasCampaignHazard(const CombatArena& arena, ImmortalLevel level) {
    if (level == ImmortalLevel::Marksman) {
        return std::any_of(arena.bolts().begin(), arena.bolts().end(),
                           [](const mdojo::Bolt& bolt) { return bolt.active; });
    }
    return std::any_of(arena.drones().begin(), arena.drones().end(),
                       [](const Drone& drone) {
                           return drone.alive && drone.state == mdojo::DroneState::Lunging;
                       });
}

bool campaignThreatsQuiescent(const CombatArena& arena) {
    for (const auto& bolt : arena.bolts()) {
        if (bolt.active || bolt.reserved) return false;
    }
    if (arena.attackSchedule().actor() != mdojo::AttackScheduleState::kNone ||
        arena.attackSchedule().bolt() != mdojo::AttackScheduleState::kNone ||
        arena.attackSchedule().launched()) return false;
    for (const auto& drone : arena.drones()) {
        if (drone.reservedBolt != mdojo::AttackScheduleState::kNone ||
            drone.attack.phase == mdojo::AttackPhase::Charging ||
            drone.attack.phase == mdojo::AttackPhase::Launched) return false;
        if (drone.alive && (drone.state != mdojo::DroneState::Idle ||
                            drone.lungeVel != glm::vec3(0.0f))) return false;
    }
    return true;
}

// A still-tracked sample gap never traverses the arena's head-loss branch.
// Exercise the actual session dispatch with live bolts/lunges and earned score,
// rather than calling an otherwise-unreachable mode hook in isolation.
bool checkCampaignContinuityBreak(ImmortalLevel level, mdojo::KinematicContinuityBreak reason) {
    auto owned = std::make_unique<ContinuityCampaign>(level);
    auto& game = *owned;
    game.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = 1.0f});
    mdojo::SessionRuntime runtime(std::move(owned));
    TrackingFrame frame = headFrame(true, glm::vec3(15.0f, 1.35f, 1.0f));
    frame.leftControllerTracked = level == ImmortalLevel::Marksman;
    frame.leftControllerPose.position[1] = 1.7f - CombatArena::kChestDrop;
    double time = 0.0;
    runtime.step(time, frame);
    game.addDeadActor();
    frame.rightController.thumbstickX = 1.0f;
    for (int i = 0; i < 20; ++i) runtime.step(time += kDt, frame);
    frame.rightController.thumbstickX = 0.0f;
    const auto navigation = game.worldFromTracking();
    if (navigation == glm::mat4(1.0f)) return fail("continuity fixture needs accumulated navigation");

    const auto ready = [&] {
        return hasCampaignHazard(game.arena(), level) &&
               (level != ImmortalLevel::Marksman || game.score() > 0);
    };
    for (int i = 0; i < 1200 && !ready(); ++i) runtime.step(time += kDt, frame);
    if (!ready()) return fail("continuity fixture needs a real attack and earned marksman guard credit");
    const auto actors = game.arena().drones();
    const auto before = game.summary();
    const auto steps = runtime.completedSteps();
    if (reason == mdojo::KinematicContinuityBreak::SourceSegment) {
        runtime.breakKinematicContinuity();
        frame.headsetPose.position[0] = 1.0f;
        frame.headsetPose.position[2] = -0.5f;
    }
    const auto boundary = runtime.step(time += .4, frame);
    if (!boundary.kinematicContinuityBroken || boundary.continuousSampleDeltaSeconds != 0.0f ||
        runtime.completedSteps() != steps + 1) return fail("campaign boundary bypassed the session transaction");
    if (!campaignThreatsQuiescent(game.arena())) return fail("campaign retained threats across a tracked discontinuity");
    const auto expectedNavigation = reason == mdojo::KinematicContinuityBreak::SampleGap
        ? navigation : glm::mat4(1.0f);
    if (game.worldFromTracking() != expectedNavigation) return fail("campaign changed source/gap navigation semantics");

    const auto unchangedResults = [&] {
        const auto after = game.summary();
        return after.score == before.score && after.hullRemaining == before.hullRemaining &&
               after.deflections == before.deflections && after.dronesDestroyed == before.dronesDestroyed &&
               after.modeledCutKills == before.modeledCutKills && after.hitsTaken == before.hitsTaken &&
               after.offHandBlocks == before.offHandBlocks && after.bestCombo == before.bestCombo &&
               after.focusBonusPoints == before.focusBonusPoints && after.stagesCleared == before.stagesCleared &&
               game.level() == level && !game.gameOver();
    };
    if (!unchangedResults() ||
        std::abs(game.summary().stageSeconds - before.stageSeconds - boundary.rulesDeltaSeconds) > 1.0e-5f) {
        return fail("campaign boundary reset progress or fabricated a combat result");
    }
    if (game.arena().drones().size() != actors.size()) return fail("campaign boundary reconstructed the roster");
    for (std::size_t i = 0; i < actors.size(); ++i) {
        const auto& actor = game.arena().drones()[i];
        if (actor.actorLifetime != actors[i].actorLifetime || actor.alive != actors[i].alive ||
            actor.anchor != actors[i].anchor || actor.variant != actors[i].variant) {
            return fail("campaign boundary changed actor identity, death or placement");
        }
    }

    // Repeated invalidation preserves earned facts and restarts only transient
    // grace, without sampling clocks or advancing the campaign on its own.
    const float stageTime = game.summary().stageSeconds;
    game.breakKinematicContinuity(reason);
    if (!unchangedResults() || game.summary().stageSeconds != stageTime) {
        return fail("repeated campaign break changed accepted progress");
    }
    constexpr float resumeGrace = 0.90f;
    for (float elapsed = kDt; elapsed < resumeGrace - 1.0e-4f; elapsed += kDt) {
        runtime.step(time += kDt, frame);
        if (!campaignThreatsQuiescent(game.arena()) || !unchangedResults()) {
            return fail("campaign resumed stale pressure during continuity grace");
        }
    }
    if (game.arena().drones().back().alive) return fail("campaign grace resurrected a dead actor");
    bool resumed = false;
    for (int i = 0; i < 600 && !resumed; ++i) {
        runtime.step(time += kDt, frame);
        resumed = hasCampaignHazard(game.arena(), level);
    }
    if (!resumed) return fail("campaign did not resume legal attacks after grace");
    game.delayAttacks(1.5f);
    game.breakKinematicContinuity(reason);
    if (game.arena().attackTokenDelaySeconds() < 1.5f) return fail("campaign break shortened a longer safe delay");
    return true;
}

// CombatArena's off-hand guard block is proven against SimpleDojoMode
// elsewhere (tests/drone_deflect_contract.cpp) -- this checks the *second*
// consumer's wiring specifically: MeTaImmOrTaLSystem::update() must arm the
// same CombatArena::Input fields from tracking, and its hud()/summary() must
// surface the arena's count, exactly like the first consumer.
TrackingFrame headFrameWithOffHandGuard() {
    TrackingFrame f = headFrame(false);
    f.leftControllerTracked = 1;
    f.leftControllerPose.position[1] = 1.35f;  // chest height: head(1.7) - kChestDrop(0.35)
    f.leftControllerPose.orientation[3] = 1.0f;
    return f;
}

bool checkOffHandGuardWiredIntoMarksmanLevel() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Marksman);
    game.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = 1.0f});
    const TrackingFrame f = headFrameWithOffHandGuard();

    double t = 0.0;
    for (int i = 0; i < 60 * 8 && game.arena().offHandBlocks() == 0; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }
    if (game.arena().offHandBlocks() == 0) {
        return fail("MeTaImmOrTaLSystem's off-hand guard wiring never blocked a bolt");
    }
    if (game.health() < MeTaImmOrTaLSystem::kMaxHealth) {
        return fail("a blocked bolt must not cost health in the campaign mode either");
    }
    if (game.summary().offHandBlocks == 0) {
        return fail("summary() did not surface offHandBlocks for MeTaImmOrTaLSystem");
    }
    if (game.hud().offHandBlocks == 0) {
        return fail("hud() did not surface offHandBlocks for MeTaImmOrTaLSystem");
    }
    if (game.summary().focusBonusPoints != game.arena().offHandBlocks()) {
        return fail("campaign focus bonus provenance diverged from verified guard bonuses");
    }
    return true;
}

bool checkDeterminism() {
    MeTaImmOrTaLSystem a(ImmortalLevel::Survival);
    MeTaImmOrTaLSystem b(ImmortalLevel::Survival);
    const TrackingFrame f = headFrame(false);
    double t = 0.0;
    for (int i = 0; i < 60 * 20; ++i) {
        t += kDt;
        a.update(t, kDt, kDt, f);
        b.update(t, kDt, kDt, f);
    }
    if (a.score() != b.score() || a.health() != b.health() ||
        a.gameOver() != b.gameOver()) {
        return fail("identical MeTaImmOrTaL runs diverged");
    }
    return true;
}

// ── Reach-warp (adaptive placement) ──────────────────────────────────────────
// The campaign's counterpart to SimpleDojoMode's reach-warp: on level entry the
// LevelDirector rotates the whole drone arc's centre toward the player's
// least-trained reach azimuth, so threats arrive from — and train — underused
// directions. Driven at the director level (like checkCampaignClearsPuristStages)
// so the geometry is isolated from combat damage.

// Mean anchor azimuth in addRing's convention: atan2(x, -z), 0 = front,
// + = the player's right.
float meanAnchorAzimuth(const CombatArena& arena) {
    double sum = 0.0;
    int n = 0;
    for (const Drone& d : arena.drones()) {
        sum += std::atan2(d.anchor.x, -d.anchor.z);
        ++n;
    }
    return n > 0 ? static_cast<float>(sum / n) : 0.0f;
}

ReachFocusHint reachHint(float dirX, float dirZ, float confidence) {
    ReachFocusHint h;
    h.direction  = glm::normalize(glm::vec3(dirX, 0.0f, dirZ));
    h.confidence = confidence;
    h.valid      = true;
    return h;
}

// A cold / invalid hint (the first level's start, before any reach data) must
// reproduce the authored placement exactly.
bool checkReachWarpIsIdentityWithoutHint() {
    LevelDirector plain(ImmortalLevel::Marksman);
    CombatArena a;
    plain.prepare(a);  // no hint argument at all

    LevelDirector cold(ImmortalLevel::Marksman);
    CombatArena b;
    cold.prepare(b, ReachFocusHint{});  // explicit invalid hint

    if (a.drones().empty() || a.drones().size() != b.drones().size()) {
        return fail("reach-warp identity: roster changed with no hint");
    }
    for (std::size_t i = 0; i < a.drones().size(); ++i) {
        if (a.drones()[i].anchor != b.drones()[i].anchor) {
            return fail("an invalid reach hint must reproduce the authored placement exactly");
        }
    }
    if (std::fabs(meanAnchorAzimuth(a)) > 1.0e-4f) {
        return fail("authored marksman ring should be symmetric about front");
    }
    return true;
}

// A valid hint rotates the arc centre toward the starved azimuth; opposite
// hints bracket the authored (front-centred) placement.
bool checkReachWarpRotatesArcTowardUnderusedAzimuth() {
    LevelDirector left(ImmortalLevel::Marksman);
    CombatArena la;
    left.prepare(la, reachHint(-1.0f, -1.0f, 1.0f));  // front-left starved
    LevelDirector right(ImmortalLevel::Marksman);
    CombatArena ra;
    right.prepare(ra, reachHint(+1.0f, -1.0f, 1.0f));  // front-right starved

    const float lm = meanAnchorAzimuth(la);
    const float rm = meanAnchorAzimuth(ra);
    if (!(lm < 0.0f)) return fail("a left reach hint must rotate the arc left (negative azimuth)");
    if (!(rm > 0.0f)) return fail("a right reach hint must rotate the arc right (positive azimuth)");
    if (!(lm < rm)) return fail("opposite reach hints must bracket the authored centre");
    return true;
}

// Shift grows with the hint's confidence, then saturates at a clamp that keeps
// every drone out of the rear hemisphere.
bool checkReachWarpScalesWithConfidenceAndClamps() {
    LevelDirector lo(ImmortalLevel::Marksman);
    CombatArena a;
    lo.prepare(a, reachHint(-0.3f, -1.0f, 0.2f));
    LevelDirector hi(ImmortalLevel::Marksman);
    CombatArena b;
    hi.prepare(b, reachHint(-0.3f, -1.0f, 0.8f));

    if (!(std::fabs(meanAnchorAzimuth(b)) > std::fabs(meanAnchorAzimuth(a)))) {
        return fail("higher hint confidence must shift the arc further");
    }

    // An extreme rear-ward pull is clamped: no anchor rotates near directly
    // behind the player (worst authored anchor 0.75pi + max shift 0.10pi =
    // 0.85pi, checked against a 0.9pi rear guard).
    LevelDirector ex(ImmortalLevel::Marksman);
    CombatArena c;
    ex.prepare(c, reachHint(-1.0f, +0.2f, 1.0f));
    for (const Drone& d : c.drones()) {
        if (std::fabs(std::atan2(d.anchor.x, -d.anchor.z)) >= 0.9f * glm::pi<float>()) {
            return fail("reach-warp rotated a drone into the rear hemisphere");
        }
    }
    return true;
}

// Cross-session emphasis: a reach-focused carry-over (SessionTuning.reachEmphasis
// → reachBiasScale > 1, wired in MeTaImmOrTaLSystem) must lean the arc HARDER
// toward the starved azimuth than the neutral (scale 1) placement — and the
// rear-hemisphere clamp still holds even for an aggressive scale. Pins that the
// scale is actually threaded prepare() → reachAzimuthShift, not silently dropped.
bool checkReachWarpAmplifiesWithCarriedFocus() {
    const ReachFocusHint h = reachHint(-0.6f, -1.0f, 0.6f);  // front-left starved, mid confidence
    LevelDirector neutral(ImmortalLevel::Survival);
    CombatArena a;
    neutral.prepare(a, h, 1.0f);
    LevelDirector focused(ImmortalLevel::Survival);
    CombatArena b;
    focused.prepare(b, h, 1.6f);
    if (!(std::fabs(meanAnchorAzimuth(b)) > std::fabs(meanAnchorAzimuth(a)))) {
        return fail("a reach-focused carry-over (scale>1) must strengthen the arc shift");
    }

    // Even an aggressive carry-over stays out of the rear hemisphere (the shift
    // clamp is applied after the scale — see LevelDirector::reachAzimuthShift).
    LevelDirector extreme(ImmortalLevel::Marksman);
    CombatArena c;
    extreme.prepare(c, reachHint(-1.0f, +0.2f, 1.0f), 3.0f);
    for (const Drone& d : c.drones()) {
        if (std::fabs(std::atan2(d.anchor.x, -d.anchor.z)) >= 0.9f * glm::pi<float>()) {
            return fail("a scaled reach-warp rotated a drone into the rear hemisphere");
        }
    }
    return true;
}

// Only the azimuth moves: drone count, ring radius, height and roster
// composition are identical with and without a hint (difficulty invariant).
bool checkReachWarpKeepsDifficultyInvariant() {
    LevelDirector plain(ImmortalLevel::Survival);
    CombatArena a;
    plain.prepare(a);
    LevelDirector warped(ImmortalLevel::Survival);
    CombatArena b;
    warped.prepare(b, reachHint(-0.6f, -1.0f, 1.0f));

    if (a.drones().size() != b.drones().size()) return fail("reach-warp changed the drone count");
    for (std::size_t i = 0; i < a.drones().size(); ++i) {
        const glm::vec3 pa = a.drones()[i].anchor;
        const glm::vec3 pb = b.drones()[i].anchor;
        if (a.drones()[i].variant != b.drones()[i].variant) {
            return fail("reach-warp changed the roster composition");
        }
        if (std::fabs(std::hypot(pa.x, pa.z) - std::hypot(pb.x, pb.z)) > 1.0e-3f) {
            return fail("reach-warp changed a ring radius");
        }
        if (std::fabs(pa.y - pb.y) > 1.0e-3f) return fail("reach-warp changed a ring height");
    }
    return true;
}

// Same hint → same placement (deterministic; replay reproduces the run).
bool checkReachWarpIsDeterministic() {
    const ReachFocusHint h = reachHint(-0.5f, -1.0f, 0.7f);
    LevelDirector a(ImmortalLevel::Buzzsaw);
    CombatArena aa;
    a.prepare(aa, h);
    LevelDirector b(ImmortalLevel::Buzzsaw);
    CombatArena bb;
    b.prepare(bb, h);
    if (aa.drones().size() != bb.drones().size()) return fail("reach-warp roster size diverged");
    for (std::size_t i = 0; i < aa.drones().size(); ++i) {
        if (aa.drones()[i].anchor != bb.drones()[i].anchor) {
            return fail("identical reach hints produced different placement");
        }
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkMarksmanLevelIsPuristDeflection() && ok;
    ok = checkBuzzsawLevelInterceptAndContactKill() && ok;
    ok = checkBuzzsawLungeHitsUndefendedPlayer() && ok;
    ok = checkSurvivalEndsOnDeath() && ok;
    ok = checkCampaignClearsPuristStages() && ok;
    ok = checkArenaTagsLungeHitsSeparatelyFromBoltHits() && ok;
    ok = checkArenaDefersHeadRelativeActionsDuringHeadLoss() && ok;
    ok = checkCampaignHeadLossPausesStageClock() && ok;
    for (const auto level : {ImmortalLevel::Marksman, ImmortalLevel::Buzzsaw}) {
        for (const auto reason : {mdojo::KinematicContinuityBreak::SampleGap,
                                 mdojo::KinematicContinuityBreak::SourceSegment}) {
            ok = checkCampaignContinuityBreak(level, reason) && ok;
        }
    }
    ok = checkOffHandGuardWiredIntoMarksmanLevel() && ok;
    ok = checkDeterminism() && ok;
    ok = checkReachWarpIsIdentityWithoutHint() && ok;
    ok = checkReachWarpRotatesArcTowardUnderusedAzimuth() && ok;
    ok = checkReachWarpScalesWithConfidenceAndClamps() && ok;
    ok = checkReachWarpAmplifiesWithCarriedFocus() && ok;
    ok = checkReachWarpKeepsDifficultyInvariant() && ok;
    ok = checkReachWarpIsDeterministic() && ok;
    if (!ok) return 1;
    std::printf("metaimmortal level contract ok\n");
    return 0;
}
