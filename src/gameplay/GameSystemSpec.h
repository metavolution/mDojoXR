#pragma once

// Value-only description of one concrete gameplay system construction.
//
// The application resolves operator spelling and persisted training intent
// before crossing this boundary. The gameplay factory therefore receives only
// stable semantic values; it never needs to inspect AppOptions or duplicate CLI
// precedence rules.

#include <cstdint>

#include "app/GameMode.h"
#include "gameplay/SessionTuning.h"
#include "gameplay/BasicTrainingPolicy.h"
#include "gameplay/SaberContactPolicy.h"
#include "gameplay/immortal/ImmortalLevel.h"

namespace mdojo {

struct GameSystemSpec {
    GameMode mode = GameMode::Basic;
    ImmortalLevel immortalLevel = ImmortalLevel::Marksman;
    std::uint32_t basicScoreGoal = 0;
    std::uint32_t wellnessCycles = 0;
    SessionTuning tuning{};
    SaberContactMode saberContactMode = SaberContactMode::MinimalForgiveness;
    BasicTrainingPolicy basicTraining{};
    BasicResearchPolicy basicResearchPolicy = BasicResearchPolicy::Disabled;
};

}  // namespace mdojo
