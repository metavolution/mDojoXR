#include "render/procedural2B/Room03BLighting.h"

namespace mdojo::procedural2B::detail {

using namespace mgfx::procedural2B;

[[nodiscard]] surfaces::SculpturalLightRig buildBaseSanctuaryLightRig(
    const worlds::FormLanguageVector& form,
    float floorY) noexcept {
    surfaces::SculpturalLightRig rig{};
    rig.skyIrradiance = glm::mix(
        mgfx::math::vec3(0.32f, 0.38f, 0.52f),
        mgfx::math::vec3(0.84f, 0.88f, 0.96f),
        form.sacredLuminance);
    rig.groundIrradiance = glm::mix(
        mgfx::math::vec3(0.12f, 0.11f, 0.13f),
        mgfx::math::vec3(0.38f, 0.34f, 0.29f),
        form.sacredLuminance);
    rig.keyDirection = glm::normalize(mgfx::math::vec3(-0.38f, 0.82f, -0.42f));
    rig.keyColor = glm::mix(
        mgfx::math::vec3(0.76f, 0.82f, 1.00f),
        mgfx::math::vec3(1.08f, 0.96f, 0.84f),
        form.sacredLuminance);
    rig.floorY = floorY;
    return rig;
}

} // namespace mdojo::procedural2B::detail
