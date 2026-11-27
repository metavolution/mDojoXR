// CPU contract for the production material packer and direct-admission gate.
#include "../mGFX/src/MaterialFiniteValidation.h"
#include "mgfx/pbr/Material.h"

#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace mgfx;
using namespace mgfx::pbr;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expectField(const PackedMaterialUBO& packed, const char* expected) {
    const char* actual = detail::nonFiniteMaterialField(packed);
    if (!actual || std::string_view(actual) != expected)
        throw std::runtime_error(std::string("expected non-finite field ") + expected);
}

constexpr std::array badValues{
    std::numeric_limits<float>::quiet_NaN(),
    std::numeric_limits<float>::infinity(),
    -std::numeric_limits<float>::infinity()};

void everyPackedLane() {
    struct Field { const char* name; math::vec4 PackedMaterialUBO::*member; };
    constexpr Field fields[] = {
        {"baseColorFactor", &PackedMaterialUBO::baseColorFactor},
        {"mraoUnlit", &PackedMaterialUBO::mraoUnlit},
        {"emissive", &PackedMaterialUBO::emissive},
        {"normalAlphaIor", &PackedMaterialUBO::normalAlphaIor},
        {"specularColorClearcoat", &PackedMaterialUBO::specularColorClearcoat},
        {"ccSheenAniso", &PackedMaterialUBO::ccSheenAniso},
        {"sheenColorRoughness", &PackedMaterialUBO::sheenColorRoughness},
        {"iridescence", &PackedMaterialUBO::iridescence},
        {"transmissionVolume", &PackedMaterialUBO::transmissionVolume},
        {"attenuationColor", &PackedMaterialUBO::attenuationColor},
    };
    require(!detail::nonFiniteMaterialField(pack(Material{})), "default material must pass");
    for (const auto& field : fields) {
        for (int lane = 0; lane < 4; ++lane) {
            for (float bad : badValues) {
                auto packed = pack(Material{});
                (packed.*(field.member))[lane] = bad;
                expectField(packed, field.name);
            }
        }
    }
}

void materialInputsAndSentinels() {
    struct Scalar { float Material::*member; const char* packedField; };
    constexpr Scalar scalars[] = {
        {&Material::metallic, "mraoUnlit"},
        {&Material::roughness, "mraoUnlit"},
        {&Material::occlusionStrength, "mraoUnlit"},
        {&Material::emissiveStrength, "emissive"},
        {&Material::normalScale, "normalAlphaIor"},
        {&Material::ior, "normalAlphaIor"},
        {&Material::specularWeight, "normalAlphaIor"},
        {&Material::clearcoatFactor, "specularColorClearcoat"},
        {&Material::clearcoatRoughnessFactor, "ccSheenAniso"},
        {&Material::anisotropyStrength, "ccSheenAniso"},
        {&Material::anisotropyRotation, "ccSheenAniso"},
        {&Material::clearcoatNormalScale, "ccSheenAniso"},
        {&Material::sheenRoughnessFactor, "sheenColorRoughness"},
        {&Material::iridescenceFactor, "iridescence"},
        {&Material::iridescenceIor, "iridescence"},
        {&Material::iridescenceThicknessMin, "iridescence"},
        {&Material::iridescenceThicknessMax, "iridescence"},
        {&Material::transmissionFactor, "transmissionVolume"},
        {&Material::thicknessFactor, "transmissionVolume"},
        {&Material::attenuationDistance, "transmissionVolume"},
        {&Material::parallaxHeightScale, "attenuationColor"},
    };
    struct Color { math::vec3 Material::*member; const char* packedField; };
    constexpr Color colors[] = {
        {&Material::emissiveFactor, "emissive"},
        {&Material::specularColorFactor, "specularColorClearcoat"},
        {&Material::sheenColorFactor, "sheenColorRoughness"},
        {&Material::attenuationColor, "attenuationColor"},
    };
    for (const auto& field : scalars) {
        for (float bad : badValues) {
            Material material;
            material.*(field.member) = bad;
            expectField(pack(material), field.packedField);
        }
    }
    for (const auto& field : colors) {
        for (int lane = 0; lane < 3; ++lane) {
            for (float bad : badValues) {
                Material material;
                (material.*(field.member))[lane] = bad;
                expectField(pack(material), field.packedField);
            }
        }
    }
    for (int lane = 0; lane < 4; ++lane) {
        for (float bad : badValues) {
            Material material;
            material.baseColorFactor[lane] = bad;
            expectField(pack(material), "baseColorFactor");
        }
    }
    for (float bad : badValues) {
        Material material;
        material.alphaCutoff = bad;
        for (auto mode : {AlphaMode::Opaque, AlphaMode::Blend}) {
            material.alphaMode = mode;
            const auto packed = pack(material);
            require(packed.normalAlphaIor.y == kAlphaCutoffDisabled &&
                    !detail::nonFiniteMaterialField(packed),
                    "unused cutoff must pack the finite disabled sentinel");
        }
        material.alphaMode = AlphaMode::Mask;
        expectField(pack(material), "normalAlphaIor");
    }
    Material hdr;
    hdr.baseColorFactor = {-2.0f, 4.0f, 8.0f, 1.0f};
    hdr.emissiveFactor = {10.0f, -1.0f, 2.0f};
    hdr.attenuationDistance = kAttenuationDistanceInf;
    require(!detail::nonFiniteMaterialField(pack(hdr)),
            "finite HDR, negative values and attenuation sentinel must pass");
}
} // namespace

int main() {
    try {
        everyPackedLane();
        materialInputsAndSentinels();
        std::puts("material_finite_admission_contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "material_finite_admission_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
