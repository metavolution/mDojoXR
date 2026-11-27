#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/BRDF.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <glm/geometric.hpp>

namespace {

bool testDirectEnergyFit() {
    using namespace mgfx;
    constexpr float eps = 1.0e-4f;
    const math::vec3 n(0.0f, 0.0f, 1.0f);
    const math::vec3 tangent(1.0f, 0.0f, 0.0f);
    const math::vec3 bitangent(0.0f, 1.0f, 0.0f);
    const math::vec3 f0(0.04f, 0.5f, 1.0f);
    for (int ri = 0; ri <= 96; ++ri) {
        const float roughness = 0.04f + 0.96f * static_cast<float>(ri) / 96.0f;
        for (int vi = 0; vi <= 128; ++vi) {
            const float viewZ = 0.001f + 0.999f * static_cast<float>(vi) / 128.0f;
            const math::vec3 view(std::sqrt(std::max(0.0f, 1.0f - viewZ * viewZ)), 0.0f, viewZ);
            const float noV = std::clamp(glm::dot(n, view), eps, 1.0f);
            // Reconstruct the original fit, including its view-dependent term.
            const float rx = roughness * -1.0f + 1.0f;
            const float ry = roughness * -0.0275f + 0.0425f;
            const float rz = roughness * -0.572f + 1.040f;
            const float rw = roughness * 0.022f - 0.040f;
            const float a004 = std::min(rx * rx, std::exp2(-9.28f * noV)) * rx + ry;
            const float a = -1.04f * a004 + rz;
            const float b =  1.04f * a004 + rw;
            const float originalEss = std::clamp(a + b, eps, 1.0f);
            const float reducedEss = std::clamp(rz + rw, eps, 1.0f);
            if (std::abs(originalEss - reducedEss) > 3.0e-7f) {
                std::cerr << "Direct energy fit drift at roughness=" << roughness
                          << ", NoV=" << noV << '\n';
                return false;
            }

            // Isolate the base specular lobe and compare the real evaluator
            // with the old A+B expression; no KHR extension contributes.
            const math::vec3 halfVector = n + view;
            const math::vec3 h = halfVector * (1.0f / std::sqrt(glm::dot(halfVector, halfVector)));
            const float noH = std::clamp(glm::dot(n, h), eps, 1.0f);
            const float voH = std::clamp(glm::dot(view, h), eps, 1.0f);
            const float alpha = roughness * roughness;
            const float a2 = alpha * alpha;
            const float ggxV = std::sqrt(noV * noV * (1.0f - a2) + a2);
            const float ggxL = noV * std::sqrt(1.0f * (1.0f - a2) + a2);
            const float vis = 0.5f / std::max(ggxV + ggxL, eps);
            const math::vec3 expected = pbr::D_GGX(noH, alpha) * vis *
                pbr::F_Schlick(voH, f0) *
                (math::vec3(1.0f) + f0 * (1.0f / originalEss - 1.0f));
            const math::vec3 actual = pbr::evaluateBRDF(
                n, n, view, n, math::vec3(0.0f), f0, 1.0f, roughness,
                0.0f, 0.04f, math::vec3(0.0f), 0.5f, 0.0f, 1.3f, 400.0f,
                tangent, bitangent, 0.0f, 0.0f);
            for (int channel = 0; channel < 3; ++channel) {
                const float tolerance = 1.0e-5f * std::max(1.0f, std::abs(expected[channel]));
                if (!std::isfinite(actual[channel]) ||
                    std::abs(actual[channel] - expected[channel]) > tolerance) {
                    std::cerr << "Direct BRDF energy compensation drift at roughness="
                              << roughness << ", NoV=" << noV << '\n';
                    return false;
                }
            }
        }
    }
    return true;
}

}  // namespace

int main() {
    using namespace mgfx::pbr;
    if (!testDirectEnergyFit()) return 1;
    const auto id = identity();
    // Explicit failures remain active with NDEBUG in Release builds.
    if (id.baseColorFactor.w != 1.0f || id.mraoUnlit.x != 0.0f ||
        id.mraoUnlit.y != 1.0f || id.transmissionVolume.w != 0.0f) {
        std::cerr << "Material identity invariant failed.\n";
        return 1;
    }

    Material water{};
    water.sceneDepthWater = true;
    const float waterFlags = pack(water).transmissionVolume.w;
    const float combined = mergeMaterialTextureFlags(waterFlags, 21.0f);
    if (waterFlags != 32.0f || combined != 53.0f ||
        mergeMaterialTextureFlags(0.0f, combined) != 21.0f ||
        mergeMaterialTextureFlags(combined, 2.0f) != 34.0f) {
        std::cerr << "Material water and texture flag contract failed.\n";
        return 1;
    }

    const std::uint32_t highTexBits =
        kMaterialTextureFlagAlbedo | kMaterialTextureFlagSpecular |
        kMaterialTextureFlagClearcoat | kMaterialTextureFlagHeight;
    const float mergedHigh = mergeMaterialTextureFlags(waterFlags, static_cast<float>(highTexBits));
    if (static_cast<std::uint32_t>(mergedHigh) != (kMaterialFlagSceneDepthWater | highTexBits) ||
        static_cast<std::uint32_t>(mergeMaterialTextureFlags(0.0f, mergedHigh)) != highTexBits ||
        static_cast<std::uint32_t>(mergeMaterialTextureFlags(mergedHigh, 0.0f)) != kMaterialFlagSceneDepthWater) {
        std::cerr << "Extended material texture presence flag contract failed.\n";
        return 1;
    }

    // Sixteen 32-bit scalars form the original 64-byte prefix; the std430
    // vec2 viewportOrigin follows at offset 64 in both host and post.frag.
    static_assert(sizeof(PostProcessPushConstantBlock) == 72, "post push size");
    static_assert(offsetof(PostProcessPushConstantBlock, viewportOrigin) == 64,
                  "post viewport origin offset");
    static_assert(sizeof(PackedMaterialUBO) == 192, "material UBO size");
    static_assert(offsetof(PackedMaterialUBO, waterScatter) == 160, "material waterScatter offset");
    static_assert(offsetof(PackedMaterialUBO, waterOptics) == 176, "material waterOptics offset");
    static_assert(kMaterialFlagSceneDepthWater == 32u, "water flag bit");
    static_assert(sizeof(mgfx::pbr::PostProcessSettingsUBO) == 896, "size");

    std::cout << "MaterialPack math invariant tests passed.\n";
    return 0;
}
