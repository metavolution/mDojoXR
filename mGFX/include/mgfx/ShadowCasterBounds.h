#pragma once

#include "mgfx/FrameViews.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace mgfx {
// These are value-only checks; an engaged bound is a host completeness claim.
[[nodiscard]] inline bool validShadowCasterBounds(const FrameShadowCasterBounds& b) noexcept {
    for (int i=0;i<3;++i)
        if (!std::isfinite(b.minimum[i]) || !std::isfinite(b.maximum[i]) ||
            b.minimum[i]>b.maximum[i]) return false;
    return true;
}

// Light-view Z is the projection onto the receiver-to-light direction.
// The AABB support point bounds every caster without consulting draw lists.
[[nodiscard]] inline double shadowCasterUpstreamMaximum(
    const FrameShadowCasterBounds& b,const glm::dvec3& toLight) noexcept {
    double value=0;
    for (int i=0;i<3;++i)
        value+=toLight[i]*double(toLight[i]>=0 ? b.maximum[i] : b.minimum[i]);
    return value;
}

[[nodiscard]] inline std::optional<double> shadowCasterNearZ(
    const FrameShadowCasterBounds& b,const glm::dvec3& toLight,
    double receiverMinZ,double receiverMaxZ,double depthPadding) noexcept {
    if (!validShadowCasterBounds(b) || !std::isfinite(toLight.x) || !std::isfinite(toLight.y) ||
        !std::isfinite(toLight.z) || !std::isfinite(receiverMinZ) || !std::isfinite(receiverMaxZ) ||
        !std::isfinite(depthPadding) || depthPadding<0.0 || receiverMinZ>receiverMaxZ) return std::nullopt;
    const double support=shadowCasterUpstreamMaximum(b,toLight);
    const double magnitude=std::max({1.0,std::abs(support),std::abs(receiverMinZ),std::abs(receiverMaxZ),
        glm::length(glm::dvec3(b.minimum)),glm::length(glm::dvec3(b.maximum))});
    // Pad world-to-float matrix packing and far-plane conversion.
    const double margin=std::max(.05,magnitude*64.0*std::numeric_limits<float>::epsilon());
    const double result=std::max(receiverMaxZ+depthPadding,support+margin);
    return std::isfinite(result) ? std::optional<double>(result) : std::nullopt;
}

[[nodiscard]] inline glm::dvec3 reflectShadowReceiver(glm::dvec3 p,double plane) noexcept {
    p.y=2.0*plane-p.y;
    return p;
}
} // namespace mgfx
