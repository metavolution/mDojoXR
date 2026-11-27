#pragma once

// Stable identity of the gameplay interpretation selected for one run.
//
// Keep the value type independent of CLI parsing and concrete GameSystem
// implementations: persistence, objectives, and finalization need to name the
// mode without inheriting the construction dependencies of that mode.

namespace mdojo {

enum class GameMode {
    Basic,         // free-play dojo (SimpleDojoMode) -- the default
    MetaImmortal,  // MeTaImmOrTaL combat campaign
    Wellness,      // FlowGuideMode movement-wellness session
};

}  // namespace mdojo
