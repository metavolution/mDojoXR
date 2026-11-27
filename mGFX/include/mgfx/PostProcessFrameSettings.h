#pragma once

#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/ReflectionObservation.h"

#include <cstdint>

namespace mgfx {

// One display-intent snapshot for an entire view family. This is renderer-local
// data, not a scientific clock, native resource owner, or submission receipt.
// The orchestrator retains it through synchronous graph declaration/execution;
// callbacks borrow it instead of copying the large packed settings per view.
struct PostProcessFrameSettings {
    std::uint32_t frameIndex = 0;
    std::uint64_t targetGeneration = 0;
    pbr::PostProcessPushConstantBlock pushConstants{};
    pbr::PostProcessSettingsUBO settings{};
    ReflectionTraceSettings reflections{};
    bool autoExposureEnabled = false;
    float autoExposureMinLogLum = 0.0f;
    float autoExposureMaxLogLum = 0.0f;
    float deltaSeconds = 0.0f;
    float motionBlurStrength = 0.0f;
};

} // namespace mgfx
