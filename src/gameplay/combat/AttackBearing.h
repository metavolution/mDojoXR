#pragma once

#include <cmath>
#include <glm/glm.hpp>
#include "gameplay/combat/AttackExposure.h"

namespace mdojo {
// Current-head-relative origin, expressed in a frozen horizontal encounter frame.
// Do not substitute current head yaw: that would move the curriculum's coordinate frame.
[[nodiscard]] inline AttackBearing sampleAttackBearing(const glm::vec3& origin,
    const glm::vec3& head, const glm::vec3& right, const glm::vec3& forward, bool frameValid) noexcept {
    const auto finite = [](const glm::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!frameValid || !finite(origin) || !finite(head) || !finite(right) || !finite(forward) ||
        std::abs(right.y) > 1e-5f || std::abs(forward.y) > 1e-5f ||
        std::abs(glm::dot(right, right) - 1.0f) > 1e-4f ||
        std::abs(glm::dot(forward, forward) - 1.0f) > 1e-4f ||
        std::abs(glm::dot(right, forward)) > 1e-4f ||
        glm::cross(right, forward).y < 0.9999f) return {};
    const glm::vec3 delta = origin - head;
    const float x = glm::dot(delta, right), z = glm::dot(delta, forward);
    const float length2 = x * x + z * z;
    if (!std::isfinite(length2) || length2 <= 1e-8f) return {};
    constexpr float pi = 3.14159265358979323846f;
    float angle = std::atan2(x, z);
    if (angle >= pi) angle = -pi; // one half-open seam at the rear
    const auto lane = static_cast<unsigned>((angle + pi) / (pi / 4.0f)) % 8;
    return {angle * (180.0f / pi), static_cast<std::uint8_t>(lane), true};
}
} // namespace mdojo
