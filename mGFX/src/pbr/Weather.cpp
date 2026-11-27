//
// mgfx/pbr/Weather.cpp
//
#include "mgfx/pbr/Weather.h"
#include <cmath>

namespace mgfx::pbr {

Weather blendWeather(const Weather& a, const Weather& b, float t) {
    const float u = math::saturate(t);
    if (u <= 0.0f) return a;
    if (u >= 1.0f) return b;
    const float v = 1.0f - u;
    
    auto lerpf = [&](float x, float y) { return v * x + u * y; };
    auto lerp3 = [&](const math::vec3& x, const math::vec3& y) { return v * x + u * y; };

    Weather out;
    out.cloudCoverage = lerpf(a.cloudCoverage, b.cloudCoverage);
    out.cloudDensity  = lerpf(a.cloudDensity, b.cloudDensity);
    out.cloudTint     = lerp3(a.cloudTint, b.cloudTint);
    
    out.fogDensity    = lerpf(a.fogDensity, b.fogDensity);
    out.fogTint       = lerp3(a.fogTint, b.fogTint);
    
    out.rainIntensity = lerpf(a.rainIntensity, b.rainIntensity);
    out.snowIntensity = lerpf(a.snowIntensity, b.snowIntensity);
    
    out.wetness       = lerpf(a.wetness, b.wetness);
    out.windSpeed     = lerpf(a.windSpeed, b.windSpeed);
    
    const math::vec3 wd = v * a.windDir + u * b.windDir;
    const float wdLen2 = glm::dot(wd, wd);
    out.windDir = wdLen2 > 1e-6f ? wd / std::sqrt(wdLen2) : a.windDir;
    
    return out;
}

Atmosphere applyWeatherToAtmosphere(const Atmosphere& base, const Weather& w) {
    if (w.cloudCoverage <= 0.0f && w.fogDensity <= 0.0f) {
        return base;
    }
    
    Atmosphere out = base;
    
    if (w.cloudCoverage > 0.0f) {
        const float celestialVisibility = math::saturate(1.0f - w.cloudCoverage * 1.5f);
        out.starDensity      *= celestialVisibility;
        out.auroraStrength   *= celestialVisibility;
        out.galacticStrength *= celestialVisibility;
        
        const float dimFactor = math::saturate(1.0f - w.cloudCoverage * 0.6f * w.cloudDensity);
        out.worldRadiance *= dimFactor;
        
        const float tintBlend = w.cloudCoverage * 0.8f;
        const math::vec3 overcastColor = w.cloudTint * 0.8f;
        
        auto blendTint = [&](const math::vec3& original) {
            return glm::mix(original, overcastColor, tintBlend);
        };
        
        out.horizonTint = blendTint(out.horizonTint);
        out.zenithTint  = blendTint(out.zenithTint);
        out.groundTint  = glm::mix(out.groundTint, overcastColor * 0.5f, tintBlend * 0.5f);
    }
    
    if (w.fogDensity > 0.0f) {
        const float f = w.fogDensity;
        
        out.horizonTint = glm::mix(out.horizonTint, w.fogTint, f);
        out.zenithTint  = glm::mix(out.zenithTint, w.fogTint, f * 0.8f);
        out.groundTint  = glm::mix(out.groundTint, w.fogTint * 0.7f, f);
        
        const float fogObscurance = math::saturate(1.0f - w.fogDensity * 2.0f);
        out.starDensity      *= fogObscurance;
        out.auroraStrength   *= fogObscurance;
        out.galacticStrength *= fogObscurance;
    }
    
    return out;
}

} // namespace mgfx::pbr
