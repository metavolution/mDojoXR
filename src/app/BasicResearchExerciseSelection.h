#pragma once

// Product-edge adapter for explicit research exercise startup spelling.
// Both desktop argv and Android launch Intent use this bounded vocabulary;
// gameplay and session truth consume only the resolved, value-only policy.
// An invalid token is never converted into a research-capable run.

#include <string_view>

#include "app/AppOptions.h"

namespace mdojo {

[[nodiscard]] inline bool selectBasicResearchExercise(
    AppOptions& options, std::string_view token) noexcept {
    if (token == "off" || token == "deflection") {
        options.basicResearchPolicy = BasicResearchPolicy::Disabled;
        options.basicTraining.exercise = BasicExercise::Deflection;
    } else if (token == "melee" || token == "mixed") {
        options.basicResearchPolicy = BasicResearchPolicy::ExactArcadeColorV1;
        options.basicTraining.exercise = token == "melee"
            ? BasicExercise::Melee : BasicExercise::Mixed;
    } else {
        return false;
    }
    return true;
}

}  // namespace mdojo
