#pragma once

#include "mgfx/vk/CapturedViewInputs.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace mdojo {

// Explicit fields avoid native padding and record only this declared scope.
// Shader bytes, additional lights, IBL and sampled pixels are separate evidence.
inline nlohmann::json capturedViewInputsJson(const mgfx::vk::CapturedViewInputs& value) {
    if (!value.valid()) throw std::invalid_argument("invalid recorded packed view inputs");
    return {{"schema","recorded-packed-view-inputs-v1"},
        {"scope","camera-key-fill-atmosphere-v1"},
        {"viewCount",value.viewCount},{"resourceViewSlot",value.resourceViewSlot},
        {"capturedEyeIndex",value.capturedEyeIndex},{"rendererSeconds",value.rendererSeconds},
        {"packedViewProjection",value.packedViewProjection},{"eyePosition",value.eyePosition},
        {"keyDirection",value.keyDirection},{"keyRadiance",value.keyRadiance},
        {"packedFill",value.packedFill},{"backgroundAtmosphere",value.backgroundAtmosphere},
        {"meshAtmosphere",value.meshAtmosphere}};
}

} // namespace mdojo
