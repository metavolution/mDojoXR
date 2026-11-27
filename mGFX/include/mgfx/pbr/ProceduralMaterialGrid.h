#pragma once
//
// mgfx/pbr/ProceduralMaterialGrid.h
//
// A renderer-facing 4x4 material corpus for demos and diagnostics that need
// internally-authored assets only. The descriptors live in pbr/ because they
// describe material intent and primitive selection, not Vulkan resources. A
// backend demo maps TestGridShape to vk::Mesh primitives and registers the
// Material values through Engine::createMaterial().

#include <array>
#include <cstdint>

#include "Material.h"
#include "MaterialPresets.h"
#include "../math/Types.h"

namespace mgfx::pbr::procedural_grid {

enum class TestGridShape : std::uint8_t {
    Sphere,
    Cube,
    Cylinder,
    Bottle,
};

struct TestGridCell {
    const char*   name = "";
    const char*   row = "";
    TestGridShape shape = TestGridShape::Sphere;
    Material      material{};
    bool          translucent = false;
    float         scale = 1.0f;
};

inline Material opaqueDielectric(const math::vec4& baseColor,
                                 float roughness) noexcept {
    Material m{};
    m.baseColorFactor = baseColor;
    m.metallic = 0.0f;
    m.roughness = roughness;
    return m;
}

inline Material opaqueMetal(const math::vec4& baseColor,
                            float roughness,
                            float anisotropy = 0.0f) noexcept {
    Material m{};
    m.baseColorFactor = baseColor;
    m.metallic = 1.0f;
    m.roughness = roughness;
    m.anisotropyStrength = anisotropy;
    return m;
}

inline Material alphaBlendDielectric(const math::vec4& baseColor,
                                     float roughness) noexcept {
    Material m = opaqueDielectric(baseColor, roughness);
    m.alphaMode = AlphaMode::Blend;
    m.doubleSided = true;
    return m;
}

inline Material transmissiveDielectric(const math::vec4& baseColor,
                                       float roughness,
                                       float ior,
                                       float transmission,
                                       float thickness,
                                       const math::vec3& attenuation) noexcept {
    Material m = alphaBlendDielectric(baseColor, roughness);
    m.ior = ior;
    m.transmissionFactor = transmission;
    m.thicknessFactor = thickness;
    m.attenuationColor = attenuation;
    return m;
}

inline std::array<TestGridCell, 16> materialTestGrid() noexcept {
    constexpr const char* row0 = "opaque surface";
    constexpr const char* row1 = "opaque complex";
    constexpr const char* row2 = "alpha translucent";
    constexpr const char* row3 = "transmission volume";

    Material clearcoat = preset::clearCoatCarPaint();
    clearcoat.baseColorFactor = math::vec4(0.82f, 0.10f, 0.08f, 1.0f);

    Material emissiveCrystal = transmissiveDielectric(
        math::vec4(0.88f, 0.82f, 1.00f, 1.0f),
        0.08f,
        1.55f,
        0.95f,
        1.8f,
        math::vec3(0.95f, 0.78f, 1.00f));
    emissiveCrystal.emissiveFactor = math::vec3(0.80f, 0.35f, 1.20f);
    emissiveCrystal.emissiveStrength = 1.0f;

    return {{
        { "matte white", row0, TestGridShape::Sphere,
          preset::mattePaint(), false, 1.0f },
        { "plastic red", row0, TestGridShape::Sphere,
          preset::plasticRed(), false, 1.0f },
        { "procedural wood", row0, TestGridShape::Cylinder,
          opaqueDielectric(math::vec4(0.55f, 0.32f, 0.14f, 1.0f), 0.78f),
          false, 1.0f },
        { "clearcoat shell", row0, TestGridShape::Sphere,
          clearcoat, false, 1.0f },

        { "brushed silver", row1, TestGridShape::Cube,
          opaqueMetal(math::vec4(0.86f, 0.86f, 0.88f, 1.0f), 0.42f, 0.55f),
          false, 0.40f },
        { "chrome mirror", row1, TestGridShape::Cube,
          preset::chrome(), false, 0.40f },
        { "brushed gold", row1, TestGridShape::Cube,
          preset::brushedGold(), false, 0.40f },
        { "rough copper", row1, TestGridShape::Cube,
          opaqueMetal(math::vec4(0.95f, 0.58f, 0.42f, 1.0f), 0.58f),
          false, 0.40f },

        { "blue glass tint", row2, TestGridShape::Sphere,
          alphaBlendDielectric(math::vec4(0.55f, 0.75f, 1.00f, 0.42f), 0.12f),
          true, 1.0f },
        { "clear alpha shell", row2, TestGridShape::Cube,
          alphaBlendDielectric(math::vec4(0.92f, 0.97f, 1.00f, 0.30f), 0.05f),
          true, 0.40f },
        { "frosted alpha", row2, TestGridShape::Sphere,
          alphaBlendDielectric(math::vec4(0.86f, 0.90f, 0.96f, 0.58f), 0.68f),
          true, 1.0f },
        { "amber plastic", row2, TestGridShape::Cylinder,
          alphaBlendDielectric(math::vec4(0.95f, 0.58f, 0.22f, 0.50f), 0.34f),
          true, 1.0f },

        { "glass cube", row3, TestGridShape::Cube,
          transmissiveDielectric(math::vec4(0.96f, 0.99f, 1.00f, 1.0f),
                                 0.04f, 1.50f, 1.0f, 1.0f,
                                 math::vec3(0.98f, 0.99f, 1.00f)),
          true, 0.40f },
        { "ice cube", row3, TestGridShape::Cube,
          transmissiveDielectric(math::vec4(0.92f, 0.97f, 1.00f, 1.0f),
                                 0.20f, 1.31f, 0.85f, 2.0f,
                                 math::vec3(0.82f, 0.92f, 1.00f)),
          true, 0.42f },
        { "water bottle", row3, TestGridShape::Bottle,
          transmissiveDielectric(math::vec4(0.94f, 0.99f, 1.00f, 1.0f),
                                 0.05f, 1.33f, 1.0f, 0.8f,
                                 math::vec3(0.90f, 0.97f, 1.00f)),
          true, 0.55f },
        { "crystal lantern", row3, TestGridShape::Cylinder,
          emissiveCrystal, true, 1.0f },
    }};
}

inline const char* shapeName(TestGridShape shape) noexcept {
    switch (shape) {
        case TestGridShape::Sphere:   return "sphere";
        case TestGridShape::Cube:     return "cube";
        case TestGridShape::Cylinder: return "cylinder";
        case TestGridShape::Bottle:   return "bottle";
    }
    return "unknown";
}

}  // namespace mgfx::pbr::procedural_grid
