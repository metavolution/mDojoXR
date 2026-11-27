#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

#include <algorithm>
#include <cmath>

namespace mgfx::procedural2B::surfaces {

void bakeSculpturalVertexLighting(
    scene::MeshData& mesh,
    const SculpturalLightRig& rig,
    PerformanceTier tier,
    SemanticMaterialRole materialRole,
    const math::mat4& worldTransform) {
    if (mesh.vertices.empty()) return;

    const bool willRunTexturedUnlit =
        (tier != PerformanceTier::High) &&
        (materialRole == SemanticMaterialRole::ArchitecturalBackdrop);

    const math::vec3 keyDir = glm::length(rig.keyDirection) > 1.0e-5f
        ? glm::normalize(rig.keyDirection)
        : math::vec3(0.0f, 1.0f, 0.0f);
    const float keyWeight = willRunTexturedUnlit ? rig.keyStrengthOnUnlit : rig.keyStrengthOnPbr;

    const math::mat3 normalMat = glm::transpose(glm::inverse(math::mat3(worldTransform)));

    for (auto& v : mesh.vertices) {
        const math::vec3 worldPos = math::vec3(worldTransform * math::vec4(v.position, 1.0f));
        math::vec3 worldNormal = normalMat * v.normal;
        const float nLen = glm::length(worldNormal);
        worldNormal = (nLen > 1.0e-5f) ? (worldNormal / nLen) : math::vec3(0.0f, 1.0f, 0.0f);

        // 1. Hemisphere sky/ground ambient irradiance:
        const float hemi = 0.5f + 0.5f * worldNormal.y;
        math::vec3 lighting = glm::mix(rig.groundIrradiance, rig.skyIrradiance, hemi);

        // 2. Wrapped key-light directional relief (primarily for Med TexturedUnlit):
        if (keyWeight > 1.0e-4f) {
            const float wrappedNdotL = std::clamp((glm::dot(worldNormal, keyDir) + 0.35f) / 1.35f, 0.0f, 1.0f);
            lighting += rig.keyColor * (keyWeight * wrappedNdotL);
        }

        // 3. Floor contact AO & optional custom SDF/alcove AO:
        float ao = 1.0f;
        if (rig.floorContactAoRange > 1.0e-4f && rig.floorContactAoStrength > 0.0f) {
            const float hAboveFloor = std::max(0.0f, worldPos.y - rig.floorY);
            const float floorProximity = 1.0f - std::clamp(hAboveFloor / rig.floorContactAoRange, 0.0f, 1.0f);
            // Upward-facing floor itself shouldn't self-darken purely from y == floorY; weight by horizontal normal:
            const float verticalWallFactor = std::clamp(1.0f - std::max(0.0f, worldNormal.y) * 0.75f, 0.25f, 1.0f);
            ao *= (1.0f - rig.floorContactAoStrength * floorProximity * floorProximity * verticalWallFactor);
        }
        if (rig.customAmbientOcclusion) {
            ao *= std::clamp(rig.customAmbientOcclusion(worldPos), 0.1f, 1.0f);
        }

        lighting *= ao;

        // 4. Colored emissive bounce halos from nearby L3 luminaires/circuits/lanterns:
        const float bounceScale = willRunTexturedUnlit ? 1.0f : 0.38f;
        for (const auto& em : rig.bounceEmitters) {
            if (em.radius <= 1.0e-3f || em.intensity <= 0.0f) continue;
            const math::vec3 toLight = em.position - worldPos;
            const float dist = glm::length(toLight);
            if (dist >= em.radius) continue;

            const float u = 1.0f - dist / em.radius;
            const float falloff = u * u * (3.0f - 2.0f * u);
            const math::vec3 dir = (dist > 1.0e-4f) ? (toLight / dist) : worldNormal;
            const float facing = 0.35f + 0.65f * std::max(0.0f, glm::dot(worldNormal, dir));
            lighting += em.linearColor * (em.intensity * bounceScale * falloff * facing);
        }

        // For PBR surfaces on High tier, blend gently toward neutral white so baseColor albedo stays calibrated:
        if (!willRunTexturedUnlit) {
            lighting = glm::mix(math::vec3(ao), lighting, 0.35f);
        }

        const math::vec3 clampedLight = glm::clamp(lighting, math::vec3(0.08f), math::vec3(1.65f));
        v.color = {
            v.color.x * clampedLight.x,
            v.color.y * clampedLight.y,
            v.color.z * clampedLight.z,
            v.color.w,
        };
    }
}

} // namespace mgfx::procedural2B::surfaces
