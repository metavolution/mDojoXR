#pragma once

#include "mgfx/EmissionFrameSample.h"
#include "mgfx/math/AffineSphereTransform.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <limits>
#include <optional>

namespace mgfx {

struct ResolvedContentTranslation {
    math::mat4 groupModel{1};
    math::BoundingSphere groupBounds{};
    EmissionOffsetSample offset{};
};

// The model and receipt describe the same resolved translation. The enlarged
// local sphere covers every permitted offset even when its submitted model is
// translated by a different permitted offset.
[[nodiscard]] inline std::optional<ResolvedContentTranslation> resolveContentTranslation(
    const math::mat4& worldFromContent, const math::BoundingSphere& restBounds,
    math::vec2 offset, float maxOffsetMetres) noexcept {
    for (int column=0; column<4; ++column)
        for (int row=0; row<4; ++row)
            if (!std::isfinite(worldFromContent[column][row])) return std::nullopt;
    if (worldFromContent[0][3]!=0.f || worldFromContent[1][3]!=0.f ||
        worldFromContent[2][3]!=0.f || worldFromContent[3][3]!=1.f) return std::nullopt;

    // Evaluate the orientation in double precision so finite float matrix
    // elements cannot overflow the determinant calculation.
    const auto& m=worldFromContent;
    const double determinant =
        double(m[0][0])*(double(m[1][1])*m[2][2]-double(m[2][1])*m[1][2]) -
        double(m[1][0])*(double(m[0][1])*m[2][2]-double(m[2][1])*m[0][2]) +
        double(m[2][0])*(double(m[0][1])*m[1][2]-double(m[1][1])*m[0][2]);
    if (!std::isfinite(determinant) || determinant<=1e-9 ||
        !std::isfinite(restBounds.center.x) || !std::isfinite(restBounds.center.y) ||
        !std::isfinite(restBounds.center.z) || !std::isfinite(restBounds.radius) || restBounds.radius<0.f ||
        !std::isfinite(maxOffsetMetres) || maxOffsetMetres<0.f || maxOffsetMetres>.15f ||
        !std::isfinite(offset.x) || !std::isfinite(offset.y) ||
        std::abs(offset.x)>maxOffsetMetres || std::abs(offset.y)>maxOffsetMetres*.5f) return std::nullopt;

    const double sweep=2.0*std::hypot(double(maxOffsetMetres),double(maxOffsetMetres)*.5);
    const double magnitude=std::abs(double(restBounds.center.x)) + std::abs(double(restBounds.center.y)) +
                           std::abs(double(restBounds.center.z)) + double(restBounds.radius) + sweep + 1.0;
    const double radius=double(restBounds.radius)+sweep+
                        8.0*std::numeric_limits<float>::epsilon()*magnitude;
    if (!std::isfinite(radius) || radius>std::numeric_limits<float>::max()) return std::nullopt;
    ResolvedContentTranslation result;
    result.groupModel=glm::translate(worldFromContent, math::vec3(offset,0.f));
    result.groupBounds={restBounds.center,std::nextafter(float(radius),std::numeric_limits<float>::infinity())};
    result.offset={true,offset.x,offset.y};
    math::BoundingSphere worldBounds{};
    if (!math::AffineSphereTransform(result.groupModel).tryTransform(result.groupBounds,worldBounds)) return std::nullopt;
    return result;
}

} // namespace mgfx
