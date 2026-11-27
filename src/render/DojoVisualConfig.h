#pragma once

#include <cstdint>

#include "render/MeleeDroneGlow.h"

namespace mdojo {

// Runtime presentation requests for the dojo kit and optional motion cues. These are
// product values, not renderer feature switches: DojoSceneProfile resolves the
// device/quality ceiling before any GPU resource is created.
struct DojoVisualConfig {
    bool          hexGlow     = true;
    bool          ledBars     = true;
    bool          starfield   = true;
    std::uint32_t starCount   = 1500;
    std::uint32_t nebulaCount = 5;
    bool          animated    = false;
    bool          saberTrail  = false;
    // Presentation comfort only; gameplay and research evidence stay fixed.
    MeleeGlowComfort meleeGlowComfort = MeleeGlowComfort::Normal;
};

} // namespace mdojo
