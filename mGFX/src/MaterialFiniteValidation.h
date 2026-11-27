#pragma once

#include <cmath>

#include "mgfx/pbr/MaterialPack.h"

namespace mgfx::detail {

// Check named shader-facing fields, not padding or a reinterpretation of the UBO.
inline const char* nonFiniteMaterialField(const pbr::PackedMaterialUBO& packed) noexcept {
    struct Field { const char* name; const math::vec4* value; };
    const Field fields[] = {
        {"baseColorFactor", &packed.baseColorFactor},
        {"mraoUnlit", &packed.mraoUnlit},
        {"emissive", &packed.emissive},
        {"normalAlphaIor", &packed.normalAlphaIor},
        {"specularColorClearcoat", &packed.specularColorClearcoat},
        {"ccSheenAniso", &packed.ccSheenAniso},
        {"sheenColorRoughness", &packed.sheenColorRoughness},
        {"iridescence", &packed.iridescence},
        {"transmissionVolume", &packed.transmissionVolume},
        {"attenuationColor", &packed.attenuationColor},
    };
    for (const auto& field : fields) {
        const auto& v = *field.value;
        if (!std::isfinite(v.x) || !std::isfinite(v.y) ||
            !std::isfinite(v.z) || !std::isfinite(v.w)) return field.name;
    }
    return nullptr;
}

} // namespace mgfx::detail
