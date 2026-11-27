#pragma once

// makeGameSystem — the one place that constructs a concrete gameplay system.
//
// The factory consumes a value-only GameSystemSpec. Operator/CLI parsing and
// cross-session training policy are resolved before this boundary, which keeps
// concrete gameplay construction deterministic and app-option agnostic.

#include <memory>

#include "gameplay/GameSystem.h"
#include "gameplay/GameSystemSpec.h"
#include "gameplay/SimpleDojoMode.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"
#include "gameplay/wellness/FlowGuideMode.h"

namespace mdojo {

inline std::unique_ptr<GameSystem> makeGameSystem(const GameSystemSpec& spec) {
    std::unique_ptr<GameSystem> system;
    switch (spec.mode) {
        case GameMode::MetaImmortal:
            system = std::make_unique<MeTaImmOrTaLSystem>(spec.immortalLevel);
            break;
        case GameMode::Wellness:
            system = std::make_unique<FlowGuideMode>(spec.wellnessCycles);
            break;
        case GameMode::Basic:
            system = std::make_unique<SimpleDojoMode>(spec.basicScoreGoal, spec.basicTraining,
                                                      spec.basicResearchPolicy);
            break;
    }
    system->setSessionTuning(spec.tuning);
    system->setSaberContactMode(spec.saberContactMode);
    return system;
}

}  // namespace mdojo
