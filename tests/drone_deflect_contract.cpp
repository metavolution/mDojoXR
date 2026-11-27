#include <cmath>
#include <cstdio>
#include <cstring>

#include "gameplay/SimpleDojoMode.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

constexpr float kDt = 1.0f / 60.0f;

// Build a frame with the head at standing height and the saber blade
// pointing from the chest towards `bladeAt` (shortest-arc from -Z).
mdojo::TrackingFrame frameWithBladeTowards(const glm::vec3& bladeAt, bool tracked) {
    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;

    f.rightControllerTracked = tracked ? 1 : 0;
    const glm::vec3 grip(0.0f, 1.35f, 0.0f);
    f.rightControllerPose.position[0] = grip.x;
    f.rightControllerPose.position[1] = grip.y;
    f.rightControllerPose.position[2] = grip.z;

    const glm::vec3 dir = glm::normalize(bladeAt - grip);
    const glm::vec3 from(0.0f, 0.0f, -1.0f);
    const float d = glm::dot(from, dir);
    glm::quat q(1.0f, 0.0f, 0.0f, 0.0f);
    if (d < 0.9999f) {
        const glm::vec3 axis = glm::normalize(glm::cross(from, dir));
        q = glm::angleAxis(std::acos(glm::clamp(d, -1.0f, 1.0f)), axis);
    }
    f.rightControllerPose.orientation[0] = q.x;
    f.rightControllerPose.orientation[1] = q.y;
    f.rightControllerPose.orientation[2] = q.z;
    f.rightControllerPose.orientation[3] = q.w;
    return f;
}

bool checkDronesShootAndBladeDeflects() {
    mdojo::SimpleDojoMode game;

    // Put the actual core in an observed bolt's next sample position. Guarding
    // no longer catches a wide neighborhood, and a deflect need not kill.
    const glm::vec3 droneAnchor(1.7f, 1.7f, -3.4f);
    mdojo::TrackingFrame f = frameWithBladeTowards(droneAnchor, true);
    f.rightController.grip = 1.0f;

    double t = 0.0;
    bool sawActiveBolt = false;
    for (int i = 0; i < 60 * 8; ++i) {  // 8 seconds
        t += kDt;
        for (const mdojo::Bolt& bolt : game.bolts()) {
            if (!bolt.active || bolt.deflected) continue;
            const glm::vec3 point = bolt.position + bolt.velocity * kDt;
            const glm::vec3 normal = -glm::normalize(glm::vec3(bolt.velocity.x, 0, bolt.velocity.z));
            const glm::vec3 grip = point - normal * 0.03f - glm::vec3(0, 0.65f, 0);
            const glm::quat rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3(1, 0, 0));
            f.rightControllerPose.position[0] = grip.x;
            f.rightControllerPose.position[1] = grip.y;
            f.rightControllerPose.position[2] = grip.z;
            f.rightControllerPose.orientation[0] = rotation.x;
            f.rightControllerPose.orientation[1] = rotation.y;
            f.rightControllerPose.orientation[2] = rotation.z;
            f.rightControllerPose.orientation[3] = rotation.w;
            break;
        }
        game.update(t, kDt, kDt, f);
        for (const mdojo::Bolt& b : game.bolts()) sawActiveBolt |= b.active;
    }

    if (!sawActiveBolt) return fail("drones never fired a bolt");
    if (game.deflections() == 0) return fail("blade in the bolt path never deflected");
    if (game.hitsTaken() != 0) return fail("player was hit despite full deflection cover");
    if (game.bestCombo() == 0) return fail("deflections did not build flow combo");
    if (game.energy() >= mdojo::SimpleDojoMode::kMaxEnergy) {
        return fail("guard stance did not consume saber energy");
    }
    return true;
}

bool checkUndefendedPlayerGetsHit() {
    mdojo::SimpleDojoMode game;
    // Saber kept tracked so Basic does not enter controller-loss safety pause,
    // but positioned far out of the bolt path so bolts aimed at the chest land.
    mdojo::TrackingFrame f = frameWithBladeTowards(glm::vec3(0, -5, 0), true);
    f.rightControllerPose.position[0] = 5.0f;

    double t = 0.0;
    for (int i = 0; i < 60 * 8; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }

    if (game.deflections() != 0) return fail("untracked saber deflected bolts");
    if (game.hitsTaken() == 0) return fail("undefended player never took a hit");
    if (game.combo() != 0) return fail("player hit did not break combo");
    if (game.health() >= mdojo::SimpleDojoMode::kMaxHealth) {
        return fail("player hit did not damage health");
    }
    return true;
}

// Off-hand guard: saber hand kept tracked far out of the bolt path (isolates
// the mechanic from blade deflection without triggering Basic's controller-loss
// safety pause), left hand raised near chest height — the same point marksman
// bolts are aimed at — and tracked.
mdojo::TrackingFrame frameWithOffHandGuard(bool raised) {
    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerTracked = 1;  // Basic quiesces threats while the saber hand is lost; keep it tracked but out of the bolt path
    f.rightControllerPose.position[0] = 5.0f;
    f.rightControllerPose.position[1] = 1.70f;
    f.rightControllerPose.orientation[3] = 1.0f;
    f.leftControllerTracked = 1;
    const float chestY = 1.70f - mdojo::CombatArena::kChestDrop;  // bolts aim here
    f.leftControllerPose.position[1] =
        raised ? chestY : (chestY - mdojo::MovementCoverage::kOffHandRaiseBandM - 0.20f);
    f.leftControllerPose.orientation[3] = 1.0f;
    return f;
}

bool checkOffHandGuardBlocksBolts() {
    mdojo::SimpleDojoMode game;
    const mdojo::TrackingFrame f = frameWithOffHandGuard(true);

    double t = 0.0;
    for (int i = 0; i < 60 * 8; ++i) {  // 8 seconds: several bolts fired
        t += kDt;
        game.update(t, kDt, kDt, f);
    }

    if (game.arena().offHandBlocks() == 0) {
        return fail("raised off-hand guard never blocked a bolt");
    }
    if (game.deflections() != 0) return fail("untracked saber should not deflect");
    if (game.hitsTaken() != 0) return fail("a guarded run should take no hits");
    if (game.health() < mdojo::SimpleDojoMode::kMaxHealth) {
        return fail("blocked bolts must not cost health (block, not a hit)");
    }
    if (game.score() != 0) return fail("a block is not a kill and must not score");
    if (game.bestCombo() == 0) return fail("blocks should still build flow combo");
    return true;
}

bool checkOffHandGuardDownStillTakesHits() {
    mdojo::SimpleDojoMode game;
    // Off-hand tracked but resting low (not raised): the guard must not
    // engage, so bolts land exactly as if no off-hand signal existed at all.
    const mdojo::TrackingFrame f = frameWithOffHandGuard(false);

    double t = 0.0;
    for (int i = 0; i < 60 * 8; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
    }

    if (game.arena().offHandBlocks() != 0) {
        return fail("a lowered off-hand should not block anything");
    }
    if (game.hitsTaken() == 0) return fail("an unguarded player should still take hits");
    return true;
}

bool checkDeterminism() {
    mdojo::SimpleDojoMode a, b;
    const mdojo::TrackingFrame f =
        frameWithBladeTowards(glm::vec3(1.7f, 1.7f, -3.4f), true);
    double t = 0.0;
    for (int i = 0; i < 60 * 5; ++i) {
        t += kDt;
        a.update(t, kDt, kDt, f);
        b.update(t, kDt, kDt, f);
    }
    if (a.score() != b.score() || a.deflections() != b.deflections() ||
        a.hitsTaken() != b.hitsTaken() || a.bestCombo() != b.bestCombo() ||
        a.health() != b.health() || a.energy() != b.energy()) {
        return fail("identical runs diverged");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkDronesShootAndBladeDeflects() && ok;
    ok = checkUndefendedPlayerGetsHit() && ok;
    ok = checkOffHandGuardBlocksBolts() && ok;
    ok = checkOffHandGuardDownStillTakesHits() && ok;
    ok = checkDeterminism() && ok;
    if (!ok) return 1;
    std::printf("drone deflect contract ok\n");
    return 0;
}
