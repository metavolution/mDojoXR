#pragma once

// Faults exist only in test-owned virtual mode callbacks. The real session,
// tracking, recorder and finalizer keep their production ownership boundaries.
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <tuple>

#include "app/SessionRuntime.h"
#include "persistence/CombatSummaryWriter.h"
#include "persistence/MovementSummaryWriter.h"

namespace session_failure_fixture {

enum class Fault { None, Update, Hud, Summary };
struct NonStandardFailure {};

class Game final : public mdojo::GameSystem {
public:
    void arm(Fault point, bool nonStandard) {
        fault = point;
        failure = nonStandard ? std::make_exception_ptr(NonStandardFailure{})
                              : std::make_exception_ptr(std::runtime_error("domain failure probe"));
    }

    const mdojo::Target* practiceTarget() const override { return nullptr; }
    mdojo::HudModel hud() const override {
        ++hudReads;
        check(Fault::Hud);
        mdojo::HudModel result{};
        result.score = 100 + ticks;
        result.deflections = ticks;
        result.bestCombo = ticks >= 3 ? 100 : 0;
        std::strcpy(result.levelLabel, "PROBE STAGE");
        return result;
    }
    mdojo::SessionSummary summary() const override {
        ++summaryReads;
        check(Fault::Summary);
        mdojo::SessionSummary result{};
        std::strcpy(result.mode, "basic");
        std::strcpy(result.stage, "probe-stage");
        result.score = 100 + ticks;
        result.deflections = ticks;
        result.bestCombo = ticks >= 3 ? 100 : 0;
        return result;
    }
    mdojo::BasicTrainingRequest requestBasicTraining(const mdojo::BasicTrainingPolicy&) override {
        ++trainingRequests;
        return mdojo::BasicTrainingRequest::Unavailable;
    }

    unsigned ticks = 0;
    unsigned trainingRequests = 0;
    mutable unsigned hudReads = 0;
    mutable unsigned summaryReads = 0;
    // After a failure, any fresh game projection must throw. Retained reads
    // and finalization must succeed without touching either callback.
    bool poisonProjections = false;
    std::exception_ptr failure;

private:
    void check(Fault point) const {
        if (fault == point || poisonProjections) std::rethrow_exception(failure);
    }
    void tick(double, float, const mdojo::TrackingFrame&) override {
        ++ticks; // Deliberately mutate before failing; this is not game rollback.
        check(Fault::Update);
    }
    Fault fault = Fault::None;
};

inline mdojo::TrackingFrame frame(unsigned index) {
    mdojo::TrackingFrame result{};
    result.frameIndex = index;
    result.appTimeSeconds = 10.0 + index * .02;
    result.sourceTimestampNs = 1'000'000 + index * 20'000'000;
    result.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    result.headsetTracked = result.rightControllerTracked = 1;
    result.headsetPose.position[1] = 1.7f;
    result.rightControllerPose.position[0] = .4f + index * .05f;
    result.rightControllerPose.position[1] = 1.4f;
    return result;
}

inline bool sameHud(const mdojo::HudModel& a, const mdojo::HudModel& b) {
    // Compare values, not struct padding.
    return std::tie(a.health, a.maxHealth, a.energy, a.maxEnergy, a.score,
                    a.combo, a.bestCombo, a.deflections, a.hitsTaken,
                    a.offHandBlocks, a.focusBonusPoints, a.playerHitFlash01) ==
           std::tie(b.health, b.maxHealth, b.energy, b.maxEnergy, b.score,
                    b.combo, b.bestCombo, b.deflections, b.hitsTaken,
                    b.offHandBlocks, b.focusBonusPoints, b.playerHitFlash01) &&
        std::strcmp(a.levelLabel, b.levelLabel) == 0 &&
        std::strcmp(a.movementPrompt, b.movementPrompt) == 0;
}

// Owning observer of the public completed evidence. Serialize every persisted
// summary field rather than comparing padding or a few convenient counters.
struct Evidence {
    explicit Evidence(const mdojo::SessionRuntime& session)
        : steps(session.completedSteps()), timing(session.timing()),
          snapshot(session.finalSnapshot()), hud(session.finalHud()),
          achievements(session.achievements().unlocked()),
          bannerVisible(session.achievements().bannerVisible()),
          banner(session.achievements().bannerText()),
          combat(mdojo::combatSummaryJson(snapshot.combat)),
          movement(mdojo::movementSummaryJson(snapshot.movement)) {}

    bool preserved(const mdojo::SessionRuntime& session) const {
        const auto current = session.finalSnapshot();
        const auto& now = session.achievements().unlocked();
        if (combat.empty() || movement.empty() || session.completedSteps() != steps ||
            session.timing().sourceElapsedSeconds != timing.sourceElapsedSeconds ||
            session.timing().rulesElapsedSeconds != timing.rulesElapsedSeconds ||
            session.timing().skippedSourceSeconds != timing.skippedSourceSeconds ||
            current.combat.durationSeconds != snapshot.combat.durationSeconds ||
            current.movement.durationSeconds != snapshot.movement.durationSeconds ||
            current.movement.rightHandTravelM != snapshot.movement.rightHandTravelM ||
            mdojo::combatSummaryJson(current.combat) != combat ||
            mdojo::movementSummaryJson(current.movement) != movement ||
            !sameHud(session.finalHud(), hud) || now.count != achievements.count ||
            session.achievements().bannerVisible() != bannerVisible ||
            session.achievements().bannerText() != banner) return false;
        for (std::size_t i = 0; i < now.count; ++i)
            if (now.ids[i] != achievements.ids[i]) return false;
        return true;
    }

    std::uint32_t steps;
    mdojo::SimulationClock::Snapshot timing;
    mdojo::SessionSnapshot snapshot;
    mdojo::HudModel hud;
    mdojo::AchievementSet achievements;
    bool bannerVisible;
    std::string banner;
    std::string combat;
    std::string movement;
};

} // namespace session_failure_fixture
