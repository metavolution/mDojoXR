#include <cstdio>
#include <stdexcept>
#include "gameplay/SimpleDojoMode.h"
#include "session/SessionReadView.h"

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
int main() {
    using namespace mdojo;
    try {
        SimpleDojoMode game;
        TrackingFrame frame;
        frame.headsetTracked = frame.rightControllerTracked = 1;
        frame.headsetPose.position[1] = 1.70f;
        frame.rightControllerPose.position[1] = 1.35f;
        frame.rightControllerPose.position[2] = 0.20f;
        game.update(0.0, 0.01f, 0.01f, frame);
        auto view = makeSessionReadView(game);
        require(view.practiceTargets.size() == 2, "completed view must expose two real targets");
        require(view.practiceTargets[0].arrival01 == 0.0f && view.practiceTargets[1].arrival01 == 0.0f,
                "initial targets must not invent a respawn cue");
        for (const auto& target : view.practiceTargets) {
            require(target.alive && glm::abs(target.position.x) >= 0.85f && target.position.z >= -0.50f &&
                    glm::length(target.position - BasicEncounterLayout::kAuthoredHead) < 1.25f,
                    "targets must be separated from player and reachable with arm plus blade");
        }
        require(view.practiceTargets[0].position.x > 0 && view.practiceTargets[1].position.x < 0,
                "targets must occupy opposite sides");
        const auto first = view.practiceTargets[0].position;
        frame.rightControllerPose.position[0] = first.x;
        frame.rightControllerPose.position[1] = first.y;
        frame.rightControllerPose.position[2] = first.z + 0.60f;
        game.breakKinematicContinuity();
        game.update(0.01, 0.01f, 0.01f, frame);
        require(game.score() == 1 && !game.practiceTargets()[0].alive && game.practiceTargets()[1].alive,
                "cut must score once and leave other target alive");
        const auto second = game.practiceTargets()[1].position;
        frame.rightControllerPose.position[0] = second.x;
        frame.rightControllerPose.position[1] = second.y;
        frame.rightControllerPose.position[2] = second.z + 0.60f;
        game.breakKinematicContinuity();
        game.update(0.02, 0.01f, 0.01f, frame);
        require(game.score() == 2 && !game.practiceTargets()[1].alive,
                "second target must have independent authoritative collision");
        frame.rightControllerTracked = 0;
        game.update(0.03, 0.01f, 0.01f, frame);
        require(game.practiceTargets().empty() && game.score() == 2,
                "tracking loss must suppress targets without fabricating cuts");

        SimpleDojoMode arrivalGame;
        TrackingFrame tracked;
        tracked.headsetTracked = tracked.rightControllerTracked = 1;
        tracked.headsetPose.position[1] = 1.70f;
        tracked.rightControllerPose.position[1] = 1.35f;
        tracked.rightControllerPose.position[2] = 0.20f;
        arrivalGame.update(0.0, 0.01f, 0.01f, tracked);
        const auto cut = [&](const glm::vec3& position, double time) {
            tracked.rightControllerPose.position[0] = position.x;
            tracked.rightControllerPose.position[1] = position.y;
            tracked.rightControllerPose.position[2] = position.z + 0.60f;
            arrivalGame.breakKinematicContinuity();
            arrivalGame.update(time, 0.01f, 0.01f, tracked);
        };
        cut(arrivalGame.practiceTargets()[0].position, 0.01);
        tracked.rightControllerPose.position[0] = 3.0f;
        arrivalGame.breakKinematicContinuity();
        arrivalGame.update(0.82, SimpleDojoMode::kRespawnSeconds + 0.01f,
                           SimpleDojoMode::kRespawnSeconds + 0.01f, tracked);
        require(arrivalGame.practiceTargets()[0].alive &&
                arrivalGame.practiceTargets()[0].arrival01 == 1.0f &&
                arrivalGame.practiceTargets()[1].arrival01 == 0.0f && arrivalGame.score() == 1,
                "respawn arrival must belong only to the respawned target");
        cut(arrivalGame.practiceTargets()[0].position, 0.83);
        require(!arrivalGame.practiceTargets()[0].alive &&
                arrivalGame.practiceTargets()[0].arrival01 == 0.0f && arrivalGame.score() == 2,
                "arriving target must be immediately cuttable and clear its arrival cue");
        std::puts("basic_practice_pair_contract: PASS");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "basic_practice_pair_contract: FAIL: %s\n", e.what());
        return 1;
    }
}
