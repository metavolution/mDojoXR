#include <cstdio>
#include <stdexcept>

#include "gameplay/CombatGameSystem.h"
#include "render/GameplayImpactFx.h"
#include "tracking/DesktopTrackingSource.h"

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void checkFloatingPoseAndRelease() {
    using namespace mdojo;
    DesktopTrackingSource source;
    DesktopInputState input;
    input.autoSwing = true;
    source.sample(input, 0.0, 0.01f); // Begin an unfinished scripted swing.
    input.block = input.swing = true;
    input.aimX = 1.0f;
    input.aimY = -1.0f;
    input.moveX = 1.0f;
    const auto guarded = source.sample(input, .01, .01f);
    const auto blade = saberFromPose(guarded.rightPose);
    const auto direction = glm::normalize(blade.tip - blade.base);
    require(glm::length(direction - glm::vec3(0, 1, 0)) < 1.0e-5f,
            "RMB must override aim and unfinished swing with a vertical blade");
    const auto grip = posePosition(guarded.rightPose);
    const auto head = posePosition(guarded.head);
    require(glm::length(grip - head - (DesktopTrackingSource::kGuardGripOffset -
            DesktopTrackingSource::kHeadOffset)) < 1.0e-5f,
            "floating saber must remain centred ahead of the moving player");
    require(guarded.rightState.grip == 1 && guarded.rightState.trigger == 0 &&
            guarded.rightState.buttons == 0, "RMB must suppress thrust and swing input");
    input.block = input.swing = input.autoSwing = false;
    const auto released = source.sample(input, .02, .01f);
    require(released.rightState.grip == 0 &&
            glm::length(glm::normalize(saberFromPose(released.rightPose).tip -
            saberFromPose(released.rightPose).base) - direction) > .1f,
            "release must immediately restore normal aim and disarm the assist");
}

void checkCanonicalOptIn() {
    using namespace mdojo;
    TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = 1;
    frame.rightController.grip = 1;
    SaberController saber;
    for (auto source : {TrackingSourceKind::LiveXR, TrackingSourceKind::MockSaber,
                        TrackingSourceKind::Desktop, TrackingSourceKind::MockGuardDrill}) {
        frame.sourceKind = static_cast<uint8_t>(source);
        saber.update(60.0f, frame); // Guard assistance is independent of empty energy.
        require(buildCombatInput(saber, frame, 60, .01f).desktopAutoDeflect ==
                (source == TrackingSourceKind::Desktop), "only canonical desktop grip may opt in");
    }
    frame.sourceKind = static_cast<uint8_t>(TrackingSourceKind::Desktop);
    frame.headsetTracked = 0;
    require(!buildCombatInput(saber, frame, 60, .01f).desktopAutoDeflect,
            "missing head must disarm automatic returns");
    frame.headsetTracked = 1;
    frame.rightControllerTracked = 0;
    saber.update(.01f, frame);
    require(!buildCombatInput(saber, frame, 60, .01f).desktopAutoDeflect,
            "missing saber hand must disarm automatic returns");
    frame.rightControllerTracked = 1;
    frame.rightController.grip = 0;
    saber.update(.01f, frame);
    require(!buildCombatInput(saber, frame, 60, .01f).desktopAutoDeflect,
            "released grip must disarm automatic returns");
}

void checkIncomingShots(bool guarded) {
    using namespace mdojo;
    CombatArena arena;
    // Front, rear, both sides and elevated fire must share the same protection.
    for (auto anchor : {glm::vec3(0, 1.7f, -3), glm::vec3(0, 1.7f, 3),
                        glm::vec3(3, 1.7f, 0), glm::vec3(-3, 1.7f, 0),
                        glm::vec3(2, 4, -2), glm::vec3(-2, 4, 2)})
        arena.addDrone(DroneVariant::Marksman, anchor, 0);
    CombatArena::Input input;
    input.head = {0, 1.7f, 0};
    input.saber = {{20, 20, 20}, {20, 21, 20}};
    input.saberValid = true;
    input.desktopAutoDeflect = guarded;
    input.dt = 1.0f / 72;
    int assistedCues = 0;
    for (int step = 0; step < 72 * 20; ++step) {
        input.appTime = step * double(input.dt);
        arena.update(input);
        for (const auto& cue : arena.cues()) if (cue.id == CueId::BoltDeflect) {
            require(cue.assistedContact && !cue.impactMotionAvailable,
                    "automatic return must not claim physical blade motion");
            if (assistedCues == 0) {
                SessionReadView view;
                view.combat.cues = std::span<const PresentationCue>(&cue, 1);
                GameplayImpactFx fx;
                fx.observe(view);
                require(fx.samples().size() == 1 &&
                            fx.samples()[0].kind == GameplayImpactFxKind::AssistedBoltDeflect,
                        "automatic return must reach the assisted presentation path");
                GameplayImpactVisual visual;
                require(resolveGameplayImpactVisual(fx.samples()[0], visual) &&
                            visual.tint.r > visual.tint.b,
                        "automatic return must produce the warm assisted burst");
            }
            ++assistedCues;
        }
    }
    if (guarded) {
        require(arena.deflections() >= 6 && arena.hitsTaken() == 0 && assistedCues >= 6,
                "RMB must return incoming shots from every direction without player damage");
    } else {
        require(arena.hitsTaken() > 0 && arena.deflections() == 0,
                "normal input must retain physical-contact requirements");
    }
}
}

int main() {
    try {
        checkFloatingPoseAndRelease();
        checkCanonicalOptIn();
        checkIncomingShots(true);
        checkIncomingShots(false);
        std::puts("desktop auto-deflect contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "desktop auto-deflect contract: FAIL: %s\n", error.what());
        return 1;
    }
}
