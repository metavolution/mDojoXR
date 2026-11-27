#pragma once

// Value-only cross-session adaptive gameplay bias.
//
// The training planner resolves evidence into these normalized per-pillar
// intents. Spec resolution and GameSystem share the same finite [0,1] policy;
// individual modes only read the effective value and scale their own mechanic.
// Keeping this POD separate
// prevents session planning/provenance from importing the entire gameplay
// interface merely to carry three floats.

#include <algorithm>
#include <cmath>

namespace mdojo {

struct SessionTuning {
    float reachEmphasis = 0.0f;
    float symmetryEmphasis = 0.0f;
    float smoothnessEmphasis = 0.0f;
};

// Invalid configuration carries no usable focus strength. Neutralize only
// that knob; preserve finite neighbors and clamp ordinary out-of-range intent.
// The app spec and direct runtime callers use this idempotent value boundary,
// so resolved run specs agree with the effective gameplay bias.
[[nodiscard]] inline SessionTuning normalizedSessionTuning(const SessionTuning& requested) noexcept {
    const auto emphasis = [](float value) {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    };
    return {
        .reachEmphasis = emphasis(requested.reachEmphasis),
        .symmetryEmphasis = emphasis(requested.symmetryEmphasis),
        .smoothnessEmphasis = emphasis(requested.smoothnessEmphasis),
    };
}

}  // namespace mdojo
