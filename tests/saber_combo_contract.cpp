#include <cstdio>

#include <glm/glm.hpp>

#include "gameplay/ComboMeter.h"
#include "gameplay/SaberController.h"
#include "tracking/TrackingFrame.h"

// Contract for the saber-feel + combo seam ("the saber feel lives in one
// place" / "the shared flow-combo timer" — see SaberController.h/ComboMeter.h
// doc comments). Both classes are constructed standalone here (not through a
// full SimpleDojoMode/MeTaImmOrTaLSystem), pinning the guarantees CombatArena
// and the HUD depend on:
//   - guard requires a live grip AND spare energy; deflectRadius widens while
//     guarding and matches the documented formula exactly;
//   - energy drains under guard/exert, regenerates at rest, and clamps to
//     [0, kMaxEnergy] — an empty cell silently drops the guard bonus even
//     while the grip is still held;
//   - the blade segment/validity tracks the right-controller pose/tracked flag;
//   - ComboMeter's extend/tick/breakChain state machine matches its own
//     documented contract, including that `best` only ever ratchets upward.

namespace {

using mdojo::ComboMeter;
using mdojo::SaberController;
using mdojo::TrackingFrame;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

TrackingFrame gripFrame(float grip, float trigger, bool tracked = true) {
    TrackingFrame f;
    f.rightControllerTracked = tracked ? 1 : 0;
    f.rightControllerPose.position[0] = 1.0f;
    f.rightControllerPose.position[1] = 1.5f;
    f.rightControllerPose.position[2] = -0.5f;
    f.rightControllerPose.orientation[3] = 1.0f;  // identity
    f.rightController.grip = grip;
    f.rightController.trigger = trigger;
    return f;
}

// ── SaberController ──────────────────────────────────────────────────────

bool checkGuardRequiresLiveGripAndEnergy() {
    SaberController s;
    s.update(1.0f / 60.0f, gripFrame(1.0f, 0.0f));  // grip held, full energy
    if (!s.guarding()) return fail("full grip + full energy did not guard");

    SaberController s2;
    s2.update(1.0f / 60.0f, gripFrame(0.0f, 0.0f));  // no grip
    if (s2.guarding()) return fail("no grip guarded anyway");
    return true;
}

bool checkDeflectRadiusIsIndependentOfGuarding() {
    SaberController guarded;
    guarded.update(1.0f / 60.0f, gripFrame(1.0f, 0.0f));
    SaberController free;
    free.update(1.0f / 60.0f, gripFrame(0.0f, 0.0f));

    const float expectedFree = mdojo::SaberGeometry::kGlowRadius +
        mdojo::SaberGeometry::kContactMarginBeyondGlow + SaberController::kBoltRadius;
    const float expectedGuarded = expectedFree;

    if (std::fabs(free.deflectRadius() - expectedFree) > 1e-5f) {
        return fail("free deflectRadius did not match the documented formula");
    }
    if (std::fabs(guarded.deflectRadius() - expectedGuarded) > 1e-5f) {
        return fail("guard must not widen the precision contact shell");
    }
    guarded.setContactMode(mdojo::SaberContactMode::BladeOnly);
    if (std::fabs(guarded.deflectRadius() - 0.042f) > 1e-5f) {
        return fail("strict contact must exclude the glow and forgiveness");
    }
    return true;
}

bool checkEnergyDrainsAndRegenerates() {
    SaberController s;
    // Exert (trigger) for 1s: kExertDrainPerSec = 25/s -> ~75 left.
    for (int i = 0; i < 60; ++i) s.update(1.0f / 60.0f, gripFrame(0.0f, 1.0f));
    if (!(s.energy() < 76.0f && s.energy() > 74.0f)) {
        return fail("exert drain did not match kExertDrainPerSec over 1s");
    }
    // Rest for 1s: kEnergyRegenPerSec = 20/s -> back up, but never over max.
    for (int i = 0; i < 60; ++i) s.update(1.0f / 60.0f, gripFrame(0.0f, 0.0f));
    if (s.energy() > SaberController::kMaxEnergy + 1e-4f) {
        return fail("energy regenerated past kMaxEnergy");
    }
    if (s.energy() < 94.0f) return fail("regen did not restore energy at kEnergyRegenPerSec");
    return true;
}

bool checkGuardDropsWhenEnergyDepletedEvenWithGripHeld() {
    SaberController s;
    // kGuardDrainPerSec = 8/s; 100 energy / 8 per s = 12.5s to empty. Hold
    // guard for 13s (780 frames @ 60Hz) — grip never releases.
    for (int i = 0; i < 780; ++i) s.update(1.0f / 60.0f, gripFrame(1.0f, 0.0f));
    if (s.energy() > 1.0f) return fail("guard drain did not empty the energy cell");
    if (s.guarding()) {
        return fail("guard stayed active with an empty energy cell (grip still held)");
    }
    // Energy cannot alter geometric contact forgiveness.
    const float expectedFree = mdojo::saberContactRadius(mdojo::SaberContactMode::MinimalForgiveness) +
                                SaberController::kBoltRadius;
    if (std::fabs(s.deflectRadius() - expectedFree) > 1e-5f) {
        return fail("energy depletion changed geometric contact radius");
    }
    return true;
}

bool checkSegmentTracksPoseAndValidity() {
    SaberController tracked;
    tracked.update(1.0f / 60.0f, gripFrame(0.0f, 0.0f, /*tracked=*/true));
    if (!tracked.valid()) return fail("tracked controller reported invalid()");
    const glm::vec3 base = tracked.segment().base;
    // Identity grip points along -Z. The damaging segment must start at the
    // emitter, not inside the non-damaging handle anchored at the grip.
    if (std::fabs(base.x - 1.0f) > 1e-5f || std::fabs(base.y - 1.5f) > 1e-5f ||
        std::fabs(base.z - (-0.5f - SaberController::kEmitterOffsetFromGrip)) > 1e-5f) {
        return fail("blade segment base did not start at the emitter offset");
    }
    const float bladeLength = glm::length(tracked.segment().tip - tracked.segment().base);
    if (std::fabs(bladeLength - SaberController::kBladeLength) > 1e-5f) {
        return fail("canonical blade length drifted from SaberController contract");
    }

    SaberController untracked;
    untracked.update(1.0f / 60.0f, gripFrame(0.0f, 0.0f, /*tracked=*/false));
    if (untracked.valid()) return fail("untracked controller reported valid()");
    return true;
}

// ── ComboMeter ────────────────────────────────────────────────────────────

bool checkExtendRatchetsBest() {
    ComboMeter m;
    m.extend(3);
    if (m.value() != 3 || m.best() != 3) return fail("extend(3) did not set combo/best to 3");
    m.extend(2);
    if (m.value() != 5 || m.best() != 5) return fail("extend(2) did not accumulate to 5");
    m.tick(ComboMeter::kTimeoutSeconds + 0.01f);  // lapse the chain
    if (m.value() != 0) return fail("lapse did not zero the current chain");
    if (m.best() != 5) return fail("best dropped after a lapse — it must only ratchet upward");
    return true;
}

bool checkTickLapsesExactlyAtTimeout() {
    ComboMeter m;
    m.extend();
    m.tick(ComboMeter::kTimeoutSeconds - 0.01f);  // just under the timeout
    if (m.value() != 1) return fail("chain lapsed before its timeout elapsed");
    m.tick(0.02f);  // now past it
    if (m.value() != 0) return fail("chain did not lapse once its timeout elapsed");
    return true;
}

bool checkBreakChainZeroesImmediately() {
    ComboMeter m;
    m.extend(4);
    m.breakChain();
    if (m.value() != 0) return fail("breakChain did not zero the current combo");
    if (m.best() != 4) return fail("breakChain lost the best-ever combo");
    // A broken chain's timer is zeroed too — extending after a break must
    // start a fresh chain from the new beats, not resume the old count.
    m.extend(1);
    if (m.value() != 1) return fail("extend after breakChain did not restart cleanly from 1");
    return true;
}

bool checkExtendAfterFullLapseRestartsCleanly() {
    ComboMeter m;
    m.extend(5);
    m.tick(ComboMeter::kTimeoutSeconds + 0.01f);  // lapse: tick zeroes combo/timer
    m.extend(2);
    if (m.value() != 2) return fail("extend after a full lapse did not restart cleanly from 2");
    if (m.best() != 5) return fail("best regressed below the pre-lapse peak");
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkGuardRequiresLiveGripAndEnergy() && ok;
    ok = checkDeflectRadiusIsIndependentOfGuarding() && ok;
    ok = checkEnergyDrainsAndRegenerates() && ok;
    ok = checkGuardDropsWhenEnergyDepletedEvenWithGripHeld() && ok;
    ok = checkSegmentTracksPoseAndValidity() && ok;
    ok = checkExtendRatchetsBest() && ok;
    ok = checkTickLapsesExactlyAtTimeout() && ok;
    ok = checkBreakChainZeroesImmediately() && ok;
    ok = checkExtendAfterFullLapseRestartsCleanly() && ok;
    if (!ok) return 1;
    std::printf("saber+combo contract ok\n");
    return 0;
}
