#pragma once

// Composition-root adapter from raw operator options to one resolved run
// objective. The value/formatting vocabulary lives in RunObjective.h so host
// loops and review code do not inherit CLI parsing or gameplay-factory headers.

#include "app/AppOptions.h"
#include "app/RunObjective.h"
#include "app/GameMode.h"

namespace mdojo {

// Only the already resolved mode may select a finite objective. This prevents
// losing CLI flags from leaking their goals into HUD or persistence output.
inline RunObjective resolveRunObjective(GameMode mode, const AppOptions& options) {
    switch (mode) {
        case GameMode::Basic:
            return {RunObjectiveKind::Score,
                    options.basicScoreGoal > 0
                        ? static_cast<uint32_t>(options.basicScoreGoal) : 0u};
        case GameMode::Wellness:
            return {RunObjectiveKind::WellnessCycles,
                    options.wellnessCycles > 0
                        ? static_cast<uint32_t>(options.wellnessCycles) : 0u};
        case GameMode::MetaImmortal:
            return {};
    }
    return {};
}

}  // namespace mdojo
