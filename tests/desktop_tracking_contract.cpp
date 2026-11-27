#include <cmath>
#include <cstdio>
#include <cstring>

#include "gameplay/Saber.h"
#include "gameplay/SaberContactPolicy.h"
#include "movement/MovementCoverage.h"
#include "tracking/DesktopDemoSequence.h"
#include "tracking/DesktopTrackingSource.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

constexpr float kDt = 1.0f / 60.0f;

bool nearf(float a, float b, float eps = 1.0e-4f) { return std::fabs(a - b) <= eps; }

bool checkGalleryHover() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;
    in.aimEngaged = false;
    in.galleryHover = true;
    const auto first = src.sample(in, 0.0, 0.0f);
    const auto later = src.sample(in, 5.0, kDt);
    const auto blade = mdojo::saberBladeFromGripPose(later.rightPose,
        mdojo::SaberGeometry::kEmitterOffsetFromGrip,
        mdojo::SaberGeometry::kBladeLength);
    const glm::vec3 midpoint = (blade.base + blade.tip) * 0.5f;
    const glm::vec3 eye = mdojo::DesktopTrackingSource::kHeadOffset +
        mdojo::kDesktopBasicEyeOffset;
    const float depth = eye.z - midpoint.z;
    const float ndcY = (midpoint.y - eye.y) /
        (depth * std::tan(glm::radians(mdojo::kDesktopViewFovYDegrees) * 0.5f));
    if (!nearf(midpoint.x, eye.x) || !nearf(ndcY, -5.0f / 7.0f) ||
        !nearf(blade.base.y, blade.tip.y) || !nearf(blade.base.z, blade.tip.z))
        return fail("gallery blade midpoint must be horizontal at screen (1/2, 6/7)");
    for (int i = 0; i < 3; ++i) {
        if (!nearf(first.rightPose.position[i], later.rightPose.position[i]))
            return fail("gallery hover moved over time");
    }
    if (glm::length(glm::vec3(later.rightPose.position[0], later.rightPose.position[1],
                              later.rightPose.position[2]) -
                    mdojo::DesktopTrackingSource::kHeadOffset) >
        mdojo::DesktopTrackingSource::kReachReferenceM)
        return fail("gallery grip exceeds the authored desktop reach reference");
    return true;
}

bool checkCentreAimRest() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;  // centred aim, no keys, no swing
    const mdojo::XRSample s = src.sample(in, 0.0, 0.0f);

    if (!s.headTracked || !s.rightTracked || !s.leftTracked) {
        return fail("desktop sample must report all bodies tracked");
    }
    if (!nearf(s.head.position[1], 1.70f)) return fail("head not at standing height");

    // Ready stance: blade upright at the neutral pitch, no yaw.
    const mdojo::SaberSegment saber = mdojo::saberFromPose(s.rightPose);
    const glm::vec3 dir = glm::normalize(saber.tip - saber.base);
    const float np = mdojo::DesktopTrackingSource::kNeutralPitchRad;
    if (!nearf(dir.x, 0.0f) ||
        !nearf(dir.y, std::sin(np)) || !nearf(dir.z, -std::cos(np))) {
        return fail("centred aim did not hold the blade upright at neutral pitch");
    }
    // The hand itself stays at chest height, extended straight ahead.
    const float reach = mdojo::DesktopTrackingSource::kRestReach;
    if (!nearf(s.rightPose.position[0], 0.20f) ||
        !nearf(s.rightPose.position[1], 1.40f) ||
        !nearf(s.rightPose.position[2], -reach)) {
        return fail("rest grip not at chest height ahead of the shoulder");
    }
    if (s.rightState.trigger != 0.0f) return fail("trigger high without swing");
    return true;
}

bool checkAimDirections() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;

    in.aimX = 0.5f;
    mdojo::XRSample s = src.sample(in, 0.0, 0.0f);
    glm::vec3 dir = glm::normalize(
        mdojo::saberFromPose(s.rightPose).tip - mdojo::saberFromPose(s.rightPose).base);
    if (dir.x <= 0.1f) return fail("aim right did not point the blade towards +X");

    in.aimX = 0.0f;
    in.aimY = 0.5f;
    s = src.sample(in, kDt, kDt);
    const mdojo::SaberSegment up = mdojo::saberFromPose(s.rightPose);
    dir = glm::normalize(up.tip - up.base);
    if (dir.y <= 0.1f) return fail("aim up did not pitch the blade upward");
    return true;
}

bool checkSwingExtendsReach() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;
    in.swing = true;

    double t = 0.0;
    mdojo::XRSample s{};
    for (int i = 0; i < 120; ++i) {  // 2 s of held LMB
        t += kDt;
        s = src.sample(in, t, kDt);
    }
    if (s.rightState.trigger != 1.0f) return fail("swing did not raise trigger");
    if (s.rightState.buttons == 0) return fail("swing did not set a button bit");
    const glm::vec3 grip(s.rightPose.position[0], s.rightPose.position[1],
                         s.rightPose.position[2]);
    const float reach =
        glm::length(grip - mdojo::DesktopTrackingSource::kShoulderOffset);
    if (!nearf(reach, mdojo::DesktopTrackingSource::kSwingReach, 0.02f)) {
        return fail("held swing did not converge to swing reach");
    }
    return true;
}

bool checkWalkIntegrates() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;
    in.moveZ = 1.0f;  // W held

    double t = 0.0;
    mdojo::XRSample s{};
    for (int i = 0; i < 60; ++i) {  // 1 s forward
        t += kDt;
        s = src.sample(in, t, kDt);
    }
    const float walked = -s.head.position[2];  // forward = -Z
    const float expected = mdojo::DesktopTrackingSource::kWalkSpeed;
    if (std::fabs(walked - expected) > 0.02f) {
        return fail("1s of W did not walk ~kWalkSpeed metres forward");
    }
    if (!nearf(s.head.position[0], 0.0f)) return fail("forward walk drifted sideways");
    return true;
}

bool checkFlyIntegratesAndClampsAtFloor() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState in;
    in.moveY = 1.0f;  // E held

    double t = 0.0;
    mdojo::XRSample s{};
    for (int i = 0; i < 60; ++i) {  // 1 s up
        t += kDt;
        s = src.sample(in, t, kDt);
    }
    const float risen = s.head.position[1] - 1.70f;
    if (std::fabs(risen - mdojo::DesktopTrackingSource::kWalkSpeed) > 0.02f) {
        return fail("1s of E did not fly ~kWalkSpeed metres up");
    }

    in.moveY = -1.0f;  // Q held, well past the floor
    for (int i = 0; i < 240; ++i) {
        t += kDt;
        s = src.sample(in, t, kDt);
    }
    if (!nearf(s.head.position[1], 1.70f, 0.02f)) {
        return fail("Q did not clamp the root at the floor");
    }
    return true;
}

bool checkOffHandGuardRaisesOnlyTheTrackedPose() {
    mdojo::DesktopTrackingSource src;
    mdojo::DesktopInputState rest;
    const mdojo::XRSample atRest = src.sample(rest, 0.0, 0.0f);

    mdojo::DesktopInputState guard;
    guard.offHandGuard = true;
    const mdojo::XRSample raised = src.sample(guard, kDt, kDt);

    const float restRelativeY = atRest.leftPose.position[1] - atRest.head.position[1];
    const float guardRelativeY = raised.leftPose.position[1] - raised.head.position[1];
    if (restRelativeY >= -mdojo::MovementCoverage::kOffHandRaiseBandM) {
        return fail("desktop off-hand rest pose unexpectedly arms guard");
    }
    if (guardRelativeY < -mdojo::MovementCoverage::kOffHandRaiseBandM) {
        return fail("desktop off-hand guard did not clear the shared guard band");
    }
    const glm::vec3 expectedGuard =
        mdojo::BodyPosture::offHandGuardStationPosition(raised.head);
    const glm::vec3 actualGuard(raised.leftPose.position[0], raised.leftPose.position[1],
                                raised.leftPose.position[2]);
    if (glm::length(actualGuard - expectedGuard) > 1.0e-5f) {
        return fail("desktop F guard did not use the shared guard station");
    }
    if (raised.leftState.trigger != 0.0f || raised.leftState.grip != 0.0f) {
        return fail("desktop off-hand guard invented controller button state");
    }
    return true;
}

bool checkDeterminism() {
    mdojo::DesktopTrackingSource a, b;
    double t = 0.0;
    for (int i = 0; i < 90; ++i) {
        t += kDt;
        mdojo::DesktopInputState in;
        in.aimX  = std::sin(static_cast<float>(i) * 0.13f);
        in.aimY  = std::cos(static_cast<float>(i) * 0.07f) * 0.5f;
        in.swing = (i % 20) < 8;
        in.moveX = (i % 30) < 10 ? 1.0f : 0.0f;
        in.moveY = (i % 25) < 9 ? 1.0f : -0.5f;
        in.moveZ = (i % 45) < 15 ? -1.0f : 0.0f;
        const mdojo::XRSample sa = a.sample(in, t, kDt);
        const mdojo::XRSample sb = b.sample(in, t, kDt);
        if (std::memcmp(&sa, &sb, sizeof(sa)) != 0) {
            return fail("same input sequence produced diverging samples");
        }
    }
    return true;
}

bool checkDesktopDemoSequenceAndMerge() {
    // Repeat the production synthetic schedule with unrelated host-delay histories.
    // Compare semantic pose fields, not padded raw sample bytes.
    mdojo::DesktopTrackingSource first, second;
    double previous = 0.0;
    double hostA = 0.0, hostB = 0.0;
    for (std::uint32_t n = 0; n < 1120; ++n) {
        hostA += 0.008;
        hostB += n % 3 ? 0.024 : 0.004;
        const double t = mdojo::desktopBenchmarkTime(n);
        const float dt = n ? static_cast<float>(t - previous) : 0.0f;
        const auto input = mdojo::sampleDesktopDemoSequence(n, t);
        const auto a = first.sample(input, t, dt);
        const auto b = second.sample(input, t, dt);
        if (a.sourceTimestampNs != b.sourceTimestampNs ||
            a.head.position[0] != b.head.position[0] ||
            a.head.position[2] != b.head.position[2] ||
            a.rightPose.position[2] != b.rightPose.position[2] ||
            a.rightPose.orientation[0] != b.rightPose.orientation[0])
            return fail("fixed desktop schedule changed semantic poses");
        previous = t;
    }
    if (hostA == hostB || mdojo::desktopBenchmarkTime(60) != 1.0)
        return fail("benchmark schedule/cadence separation failed");

    // Phase 1 (0..3s): Room 01 Walk & Panoramic Look
    const mdojo::DesktopInputState phase1 = mdojo::sampleDesktopDemoSequence(30, 0.5);
    if (phase1.moveZ <= 0.0f || phase1.swing || phase1.block) {
        return fail("Phase 1 of desktop demo sequence should walk/look without swinging or blocking");
    }

    // Phase 2 (3..8s): Bilateral Lateral Target Cuts (1.25s beats: Beat 0 left, Beat 1 right)
    const mdojo::DesktopInputState leftCut = mdojo::sampleDesktopDemoSequence(210, 3.5);
    const mdojo::DesktopInputState rightCut = mdojo::sampleDesktopDemoSequence(285, 4.75);
    if (leftCut.aimX >= -0.3f || !leftCut.swing || !leftCut.autoSwing) {
        return fail("Phase 2a of desktop demo sequence did not aim left and cut");
    }
    if (rightCut.aimX <= 0.3f || !rightCut.swing || !rightCut.autoSwing) {
        return fail("Phase 2b of desktop demo sequence did not aim right and cut");
    }

    // Phase 3 (8..12s): RMB Floating Vertical Saber Auto-Deflect
    const mdojo::DesktopInputState phase3 = mdojo::sampleDesktopDemoSequence(540, 9.0);
    if (!phase3.block || !phase3.offHandGuard || phase3.swing) {
        return fail("Phase 3 of desktop demo sequence did not engage RMB block + offHandGuard");
    }

    // Phase 4 (12..15s): Mixed Finale
    const mdojo::DesktopInputState phase4Cut = mdojo::sampleDesktopDemoSequence(750, 12.5);
    if (!phase4Cut.swing || !phase4Cut.autoSwing) {
        return fail("Phase 4a of desktop demo sequence did not perform finale cut");
    }

    // Verify mergeDesktopDemoInput preserves scripted pose when live is idle,
    // and yields to live operator aim/move when active.
    mdojo::DesktopInputState idleLive{};
    const mdojo::DesktopInputState mergedIdle =
        mdojo::mergeDesktopDemoInput(idleLive, leftCut);
    if (!nearf(mergedIdle.aimX, leftCut.aimX) || !mergedIdle.swing) {
        return fail("mergeDesktopDemoInput lost scripted input when live operator was idle");
    }

    mdojo::DesktopInputState activeLive{};
    activeLive.aimX = 0.75f;
    activeLive.moveX = -1.0f;
    const mdojo::DesktopInputState mergedActive =
        mdojo::mergeDesktopDemoInput(activeLive, leftCut);
    if (!nearf(mergedActive.aimX, 0.75f) || !nearf(mergedActive.moveX, -1.0f)) {
        return fail("mergeDesktopDemoInput did not yield to active live operator input");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkCentreAimRest() && ok;
    ok = checkGalleryHover() && ok;
    ok = checkAimDirections() && ok;
    ok = checkSwingExtendsReach() && ok;
    ok = checkWalkIntegrates() && ok;
    ok = checkFlyIntegratesAndClampsAtFloor() && ok;
    ok = checkOffHandGuardRaisesOnlyTheTrackedPose() && ok;
    ok = checkDeterminism() && ok;
    ok = checkDesktopDemoSequenceAndMerge() && ok;
    if (!ok) return 1;
    std::printf("desktop tracking contract ok\n");
    return 0;
}
