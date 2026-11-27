#pragma once
//
// mgfx/pbr/Weather.h — Weather system state and its influence on Atmosphere
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — weather as a modifying layer
// ─────────────────────────────────────────────────────────────────────────────
//
// While `Atmosphere` gives us a clear-sky baseline driven by `TimeOfDay`,
// real scenes have overcast days, rain storms, and thick fog. Rather than
// duplicating TimeOfDay logic for every weather condition, we represent
// Weather as an independent structure that *modulates* an Atmosphere.
//
// We define:
//   - cloudCoverage:   [0..1] blocks celestial bodies, dims radiance, desaturates sky.
//   - cloudDensity:    thickness of clouds, dims radiance further.
//   - fogDensity:      [0..1] overrides horizon/zenith with fogTint.
//   - rainIntensity:   [0..1] modifies global wetness.
//   - snowIntensity:   [0..1] modifies frost/snow accumulation.
//   - windSpeed:       drives foliage and particle systems.
//
// `applyWeatherToAtmosphere()` takes a base (time-of-day) Atmosphere and
// a Weather state, returning a modified Atmosphere ready for rendering.
//

#include "../math/Types.h"
#include "Atmosphere.h"

namespace mgfx::pbr {

struct Weather {
    // Cloud layer
    float cloudCoverage = 0.0f; // 0 = clear, 1 = heavy overcast
    float cloudDensity  = 1.0f; // thickness/darkness of clouds
    math::vec3 cloudTint = math::vec3(1.0f); // sun illumination on clouds

    // Volumetric/Height Fog
    float fogDensity = 0.0f;    // 0 = none, 1 = pea soup
    math::vec3 fogTint = math::vec3(0.6f, 0.6f, 0.65f);

    // Precipitation
    float rainIntensity = 0.0f; // 0 = none, 1 = torrential
    float snowIntensity = 0.0f; // 0 = none, 1 = blizzard

    // Environment/Material overrides
    float wetness = 0.0f;       // overrides PBR roughness/albedo globally
    
    // Wind
    float windSpeed = 0.0f;     
    math::vec3 windDir = math::vec3(1.0f, 0.0f, 0.0f);
};

// Lerp between two weather states for smooth transitions
Weather blendWeather(const Weather& a, const Weather& b, float t);

// Returns a new Atmosphere with weather effects applied (e.g. dimming sun, hiding stars)
Atmosphere applyWeatherToAtmosphere(const Atmosphere& base, const Weather& w);

} // namespace mgfx::pbr
