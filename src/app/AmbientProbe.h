#pragma once

// Lightweight public vocabulary for the desktop mesh-ambient diagnostic.
// Naming/parsing belongs with the value itself; admission against a graphics
// quality envelope lives separately in AmbientProbePolicy.h.

#include <cstdint>
#include <string_view>

namespace mdojo {

enum class AmbientProbe : std::uint8_t {
    Stable,
    Zero,
    AnalyticalSky,
    EnvironmentIrradiance,
    RoomReflection,
};

[[nodiscard]] constexpr const char* ambientProbeName(AmbientProbe probe) noexcept {
    switch (probe) {
        case AmbientProbe::Stable: return "stable";
        case AmbientProbe::Zero: return "zero";
        case AmbientProbe::AnalyticalSky: return "sky";
        case AmbientProbe::EnvironmentIrradiance: return "env";
        case AmbientProbe::RoomReflection: return "room";
    }
    return "stable";
}

[[nodiscard]] constexpr bool parseAmbientProbe(std::string_view text,
                                                AmbientProbe& out) noexcept {
    if (text == "sky") {
        out = AmbientProbe::AnalyticalSky;
        return true;
    }
    if (text == "zero") {
        out = AmbientProbe::Zero;
        return true;
    }
    if (text == "env") {
        out = AmbientProbe::EnvironmentIrradiance;
        return true;
    }
    if (text == "room") {
        out = AmbientProbe::RoomReflection;
        return true;
    }
    return false;
}

}  // namespace mdojo
