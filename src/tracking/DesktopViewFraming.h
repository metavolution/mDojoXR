#pragma once

#include <glm/glm.hpp>

namespace mdojo {

// Shared by the desktop Basic camera and its synthetic startup grip pose.
inline constexpr float kDesktopViewFovYDegrees = 55.0f;
inline constexpr glm::vec3 kDesktopBasicEyeOffset{0.0f, 0.05f, 0.30f};
inline constexpr glm::vec3 kDesktopBasicTargetOffset{0.0f, 0.05f, -1.5f};

}  // namespace mdojo
