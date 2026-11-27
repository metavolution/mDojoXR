#pragma once

// Stable campaign-level identity. Kept separate from LevelDirector so
// provenance/review code can name a level without importing combat simulation,
// GLM, arena state, or any other concrete runtime dependency.

namespace mdojo {

enum class ImmortalLevel {
    Marksman,  // Level 1 -- pure laser deflection
    Buzzsaw,   // Level 2 -- pure touch-intercept
    Survival,  // Level 3 -- endless mixed
};

}  // namespace mdojo
