#pragma once

// Composition-root adapter from raw operator options to the stable gameplay
// construction vocabulary in GameSystemSpec.h. Keep this dependency direction
// one-way: gameplay construction consumes the resolved spec and never reaches
// back into AppOptions.

#include <cstdint>

#include "app/AppOptions.h"
#include "app/GameMode.h"
#include "gameplay/GameSystemSpec.h"
#include "gameplay/immortal/ImmortalLevelPolicy.h"

namespace mdojo {

[[nodiscard]] inline GameSystemSpec resolveGameSystemSpec(
    GameMode mode,
    const AppOptions& options,
    const SessionTuning& tuning = {}) {
    GameSystemSpec spec;
    spec.mode = mode;
    spec.immortalLevel = parseImmortalLevel(options.level);
    spec.basicScoreGoal = options.basicScoreGoal > 0
        ? static_cast<std::uint32_t>(options.basicScoreGoal)
        : 0u;
    spec.wellnessCycles = options.wellnessCycles > 0
        ? static_cast<std::uint32_t>(options.wellnessCycles)
        : 0u;
    // This value also feeds run-context publication. Resolve effective bias
    // here rather than recording raw intent that only the runtime later clamps.
    spec.tuning = normalizedSessionTuning(tuning);
    spec.saberContactMode = options.saberContactMode;
    if (mode == GameMode::Basic) {
        spec.basicResearchPolicy = validBasicResearchPolicy(options.basicResearchPolicy)
            ? options.basicResearchPolicy : BasicResearchPolicy::Disabled;
        spec.basicTraining = resolveBasicTrainingPolicy(options.basicTraining,
                                                       spec.basicResearchPolicy);
    }
    return spec;
}

}  // namespace mdojo
