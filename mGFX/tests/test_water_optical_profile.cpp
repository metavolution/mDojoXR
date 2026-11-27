#include "../../3dEpiSculpTMorph/water/WaterOpticalProfile.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace water = epi_sculpt::water;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

bool near(float a, float b) { return std::abs(a - b) < 1.0e-6f; }
}

int main() {
    for (const auto preset : {water::WaterOpticalPreset::ClearFreshwater,
                              water::WaterOpticalPreset::SandyCoast,
                              water::WaterOpticalPreset::ModeratelyTurbid}) {
        const auto id = water::waterOpticalPresetId(preset);
        require(!id.empty() && water::parseWaterOpticalPresetId(id) == preset, "preset ID failed round-trip");
        require(water::validateWaterOpticalProfile(water::makeWaterOpticalPreset(preset)).empty(), "invalid preset");
    }
    require(!water::parseWaterOpticalPresetId("water-optics/v2/clear-freshwater"), "unsupported preset version accepted");
    water::WaterOpticalProfile profile;
    profile.transmissionAtDistance = {0.25f, 0.5f, 1.0f};
    profile.distanceMetres = 4.0f;
    require(water::validateWaterOpticalProfile(profile).empty(), "valid profile rejected");
    const auto zero = water::waterOpticalTransmittance(profile, 0.0f);
    const auto one = water::waterOpticalTransmittance(profile, 4.0f);
    const auto two = water::waterOpticalTransmittance(profile, 8.0f);
    require(zero && one && two, "valid paths rejected");
    for (std::size_t i = 0; i < 3; ++i) {
        require(near((*zero)[i], 1.0f), "zero path is not identity");
        require(near((*one)[i], profile.transmissionAtDistance[i]), "authored distance mismatch");
        require(near((*two)[i], (*one)[i] * (*one)[i]), "Beer transmittance is not multiplicative");
    }
    const auto longPath = water::waterOpticalTransmittance(profile, std::numeric_limits<float>::max());
    require(longPath && std::isfinite((*longPath)[0]) && (*longPath)[2] == 1.0f,
            "long finite path lost zero-extinction identity");
    profile.mediumEnabled = false;
    const auto disabled = water::waterOpticalTransmittance(profile, 10.0f);
    require(disabled && (*disabled)[0] == 1.0f && (*disabled)[1] == 1.0f && (*disabled)[2] == 1.0f,
            "disabled medium is not identity");
    require(!water::waterOpticalTransmittance(profile, -1.0f), "negative travel accepted");
    require(!water::waterOpticalTransmittance(profile, std::numeric_limits<float>::infinity()), "infinite travel accepted");
    profile.version++;
    require(!water::validateWaterOpticalProfile(profile).empty(), "unsupported version accepted");
    profile.version = water::WaterOpticalProfile::kVersion;
    profile.transmissionAtDistance[0] = 0.0f;
    require(!water::validateWaterOpticalProfile(profile).empty(), "zero transmission accepted");
    profile.transmissionAtDistance[0] = water::WaterOpticalProfile::kMinimumTransmission;
    profile.distanceMetres = water::WaterOpticalProfile::kMinimumDistanceMetres;
    require(water::validateWaterOpticalProfile(profile).empty(), "shader floors rejected");
    profile.distanceMetres = 0.0f;
    require(!water::validateWaterOpticalProfile(profile).empty(), "zero distance accepted");
    profile.distanceMetres = 1.0f;
    profile.ior = std::numeric_limits<float>::quiet_NaN();
    require(!water::validateWaterOpticalProfile(profile).empty(), "NaN IOR accepted");
    profile.ior = 1.0f;
    require(!water::validateWaterOpticalProfile(profile).empty(), "unity IOR accepted");
    profile.ior = MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN;
    require(!water::validateWaterOpticalProfile(profile).empty(), "shader cutoff IOR accepted");
    profile.ior = std::nextafter(MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN,
                                 std::numeric_limits<float>::infinity());
    require(water::validateWaterOpticalProfile(profile).empty(), "first supported IOR rejected");
    profile.ior = 3.0f;
    require(water::validateWaterOpticalProfile(profile).empty(), "maximum IOR rejected");
    profile.ior = std::nextafter(3.0f, std::numeric_limits<float>::infinity());
    require(!water::validateWaterOpticalProfile(profile).empty(), "above-maximum IOR accepted");
    profile.ior = 1.333f;
    profile.scatterStrength = 1.01f;
    require(!water::validateWaterOpticalProfile(profile).empty(), "unbounded scatter accepted");
}
