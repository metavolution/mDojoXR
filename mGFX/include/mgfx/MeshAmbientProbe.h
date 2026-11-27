#pragma once

#include <cstdint>

namespace mgfx {

// Construction-only diagnostic selection. Stable is the production default;
// the remaining values isolate one ambient producer without owning renderer state.
enum class MeshAmbientProbe : std::uint8_t {
    Stable = 0,
    Zero = 1,
    AnalyticalSky = 2,
    EnvironmentIrradiance = 3,
    EnvironmentFull = 4,
};

} // namespace mgfx
