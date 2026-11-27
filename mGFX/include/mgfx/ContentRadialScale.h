#pragma once

#include "mgfx/EmissionFrameSample.h"
#include "mgfx/math/AffineSphereTransform.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <limits>
#include <optional>

namespace mgfx {
struct ResolvedContentRadialScale {
    math::mat4 groupModel{1};
    math::BoundingSphere groupBounds{};
    EmissionScaleSample scale{};
};

// Resident instances already include their placement. Apply only the host and
// radial content transform here. The bound covers every admitted cycle scale,
// even when expressed before the currently sampled transform.
[[nodiscard]] inline std::optional<ResolvedContentRadialScale> resolveContentRadialScale(
    const math::mat4& worldFromContent,const math::BoundingSphere& restBounds,
    math::vec2 center,float factor,float minScale,float maxScale) noexcept {
    const EmissionScaleSample sample{true,factor,center.x,center.y};
    if(!sample.valid() || !std::isfinite(minScale) || !std::isfinite(maxScale) ||
       minScale<.25f || maxScale>1.f || minScale>factor || maxScale<factor ||
       !std::isfinite(restBounds.center.x) || !std::isfinite(restBounds.center.y) ||
       !std::isfinite(restBounds.center.z) || !std::isfinite(restBounds.radius) || restBounds.radius<0.f)
        return std::nullopt;
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)
        if(!std::isfinite(worldFromContent[c][r]))return std::nullopt;
    if(worldFromContent[0][3]!=0.f || worldFromContent[1][3]!=0.f ||
       worldFromContent[2][3]!=0.f || worldFromContent[3][3]!=1.f)return std::nullopt;
    const auto& m=worldFromContent;
    const double determinant=
        double(m[0][0])*(double(m[1][1])*m[2][2]-double(m[2][1])*m[1][2])-
        double(m[1][0])*(double(m[0][1])*m[2][2]-double(m[2][1])*m[0][2])+
        double(m[2][0])*(double(m[0][1])*m[1][2]-double(m[1][1])*m[0][2]);
    if(!std::isfinite(determinant) || determinant<=1e-9)return std::nullopt;
    // For actual scale s and any cycle scale t, t/s <= maxScale/minScale.
    // Centre the local sphere on the radial axis; this bound also retains Z.
    const double reach=std::hypot(double(restBounds.center.x)-center.x,
                                  double(restBounds.center.y)-center.y)+restBounds.radius;
    const double radius=reach*(double(maxScale)/minScale);
    const double magnitude=std::abs(double(center.x))+std::abs(double(center.y))+
                           std::abs(double(restBounds.center.z))+radius+1.0;
    const double padded=radius+64.0*std::numeric_limits<float>::epsilon()*magnitude;
    if(!std::isfinite(padded) || padded>=std::numeric_limits<float>::max())return std::nullopt;
    ResolvedContentRadialScale out;
    out.groupModel=glm::translate(worldFromContent,math::vec3(center,0.f))*
        glm::scale(math::mat4(1),math::vec3(factor,factor,1.f))*
        glm::translate(math::mat4(1),math::vec3(-center,0.f));
    out.groupBounds={{center.x,center.y,restBounds.center.z},
        std::nextafter(static_cast<float>(padded),std::numeric_limits<float>::infinity())};
    out.scale=sample;
    math::BoundingSphere worldBounds{};
    if(!math::AffineSphereTransform(out.groupModel).tryTransform(out.groupBounds,worldBounds))return std::nullopt;
    return out;
}
} // namespace mgfx
