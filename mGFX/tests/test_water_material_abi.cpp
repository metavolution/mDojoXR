#include "mgfx/MaterialLibrary.h"
#include "mgfx/pbr/MaterialMix.h"
#include "../../3dEpiSculpTMorph/water/WaterOpticalMaterial.h"

#include <cstddef>
#include <cstring>
#include <iostream>

int main() {
    using namespace mgfx;
    using namespace mgfx::pbr;
    static_assert(offsetof(PackedMaterialUBO, waterScatter) == 160);
    static_assert(offsetof(PackedMaterialUBO, waterOptics) == 176);
    static_assert(sizeof(PackedMaterialUBO) == 192);
    static_assert(static_cast<unsigned>(SurfaceWaterMode::AuthoredAlpha) == 0);
    static_assert(static_cast<unsigned>(SurfaceWaterMode::SolidTop) == 1);
    static_assert(static_cast<unsigned>(WaterOpticalDebug::ShoreContact) == 4);
    static_assert(static_cast<unsigned>(WaterOpticalDebug::ReceiverStages) == 5);
    static_assert(static_cast<unsigned>(WaterOpticalDebug::TransmittedRadiance) == 6);
    const auto identityValues = identity();
    if (identityValues.waterScatter != math::vec4(0.0f) ||
        identityValues.waterOptics != math::vec4(0.0f, 1.0f, 0.0f, 0.0f)) {
        std::cerr << "legacy material identity changed\n";
        return 1;
    }
    for (auto mode : {WaterOpticalDebug::Off,WaterOpticalDebug::ReceiverValidity,
                      WaterOpticalDebug::PathLength,WaterOpticalDebug::Transmittance,
                      WaterOpticalDebug::ShoreContact,WaterOpticalDebug::ReceiverStages,
                      WaterOpticalDebug::TransmittedRadiance}) {
        Material diagnostic;
        diagnostic.waterOpticalDebug=mode;
        if (parseWaterOpticalDebug(waterOpticalDebugName(mode)) != mode ||
            pack(diagnostic).waterOptics.z != static_cast<float>(mode)) {
            std::cerr << "optical diagnostic identity or packing failed\n";
            return 1;
        }
    }
    if (waterOpticalDebugName(WaterOpticalDebug::ShoreContact)!="contact" ||
        waterOpticalDebugName(WaterOpticalDebug::ReceiverStages)!="receiver-stages" ||
        parseWaterOpticalDebug("contact")!=WaterOpticalDebug::ShoreContact ||
        parseWaterOpticalDebug("receiver-stages")!=WaterOpticalDebug::ReceiverStages) return 1;
    if (parseWaterOpticalDebug("invalid") || parseWaterOpticalDebug("Receiver")) return 1;
    Material malformed;
    malformed.waterOpticalDebug=static_cast<WaterOpticalDebug>(255);
    if (pack(malformed).waterOptics.z!=0.0f) return 1;
    malformed.waterSurfaceMode = static_cast<SurfaceWaterMode>(255);
    if (pack(malformed).waterOptics.w != 0.0f) return 1;
    // Adapter admission must retain the old material on invalid profile and
    // carry every admitted medium value through the actual packed consumer.
    auto optical = epi_sculpt::water::makeWaterOpticalPreset(epi_sculpt::water::WaterOpticalPreset::ClearFreshwater);
    Material admitted;
    if (!epi_sculpt::water::applyWaterOpticalProfile(admitted, optical) ||
        !admitted.naturalWaterOptics || admitted.clearcoatFactor != 0 ||
        admitted.waterScatterStrength != optical.scatterStrength ||
        admitted.transmissionFactor != 1) return 1;
    const auto beforeInvalid = pack(admitted);
    optical.version = 0;
    if (epi_sculpt::water::applyWaterOpticalProfile(admitted, optical)) return 1;
    const auto afterInvalid = pack(admitted);
    if (std::memcmp(&beforeInvalid, &afterInvalid, sizeof(beforeInvalid))) return 1;
    optical.version = 1;
    optical.mediumEnabled = false;
    if (!epi_sculpt::water::applyWaterOpticalProfile(admitted, optical) ||
        admitted.attenuationColor != math::vec3(1) || admitted.waterScatterStrength != 0 ||
        admitted.waterMediumEnabled) return 1;
    Material a;
    Material b;
    b.sceneDepthWater = true;
    b.naturalWaterOptics = true;
    b.waterMediumEnabled = false;
    b.waterOpticalDebug = WaterOpticalDebug::PathLength;
    b.waterSurfaceMode = SurfaceWaterMode::SolidTop;
    b.waterScatterTint = math::vec3(0.2f, 0.4f, 0.6f);
    b.waterScatterStrength = 0.8f;
    const auto packed = pack(b);
    if (packed.waterScatter != math::vec4(0.2f, 0.4f, 0.6f, 0.8f) ||
        packed.waterOptics != math::vec4(1.0f, 0.0f, 2.0f, 1.0f)) {
        std::cerr << "water optical values were not packed\n";
        return 1;
    }
    const auto halfway = mix(a, b, 0.5f, MixMask::Volume);
    const auto after = mix(a, b, 0.51f, MixMask::Volume);
    const auto unselected = mix(a, b, 1.0f, MixMask::None);
    if (halfway.naturalWaterOptics || !halfway.waterMediumEnabled || halfway.sceneDepthWater ||
        halfway.waterScatterTint != math::vec3(0.1f, 0.2f, 0.3f) || halfway.waterScatterStrength != 0.4f ||
        halfway.waterOpticalDebug!=WaterOpticalDebug::Off || halfway.waterSurfaceMode != SurfaceWaterMode::AuthoredAlpha ||
        !after.naturalWaterOptics || after.waterMediumEnabled || !after.sceneDepthWater ||
        after.waterOpticalDebug!=WaterOpticalDebug::PathLength || after.waterSurfaceMode != SurfaceWaterMode::SolidTop ||
        unselected.naturalWaterOptics || !unselected.waterMediumEnabled || unselected.waterScatterStrength != 0.0f ||
        unselected.waterSurfaceMode != SurfaceWaterMode::AuthoredAlpha) {
        std::cerr << "water optical material mix failed\n";
        return 1;
    }
    MaterialKey k1, k2;
    std::memset(&k1, 0, sizeof(k1));
    std::memset(&k2, 0, sizeof(k2));
    k1.ubo = pack(a);
    k2.ubo = pack(a);
    if (!(k1 == k2) || MaterialKeyHash{}(k1) != MaterialKeyHash{}(k2)) {
        std::cerr << "identical material keys differ\n";
        return 1;
    }
    for (int field = 0; field < 6; ++field) {
        Material changed = a;
        if (field == 0) changed.naturalWaterOptics = true;
        if (field == 1) changed.waterMediumEnabled = false;
        if (field == 2) changed.waterScatterTint.x = 0.25f;
        if (field == 3) changed.waterScatterStrength = 0.5f;
        if (field == 4) changed.waterOpticalDebug = WaterOpticalDebug::ReceiverValidity;
        if (field == 5) changed.waterSurfaceMode = SurfaceWaterMode::SolidTop;
        k2.ubo = pack(changed);
        if (k1 == k2) {
            std::cerr << "material key ignored a water optics field\n";
            return 1;
        }
    }
    Material contact,stages;
    contact.waterOpticalDebug=WaterOpticalDebug::ShoreContact;
    stages.waterOpticalDebug=WaterOpticalDebug::ReceiverStages;
    k1.ubo=pack(contact);k2.ubo=pack(stages);
    if(k1==k2) {
        std::cerr << "material key aliased the two new water diagnostics\n";
        return 1;
    }
}
