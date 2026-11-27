#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "render/DojoProceduralLightPolicy.h"

namespace {
using mgfx::pbr::LightDescriptor;
using mgfx::pbr::LightKind;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "procedural light policy contract: " << message << '\n';
        std::exit(1);
    }
}

// Bitwise comparison also checks signed zero and preserves NaN payloads.
bool sameFloat(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

bool sameVec(const mgfx::math::vec3& a, const mgfx::math::vec3& b) {
    return sameFloat(a.x, b.x) && sameFloat(a.y, b.y) && sameFloat(a.z, b.z);
}

bool sameLight(const LightDescriptor& a, const LightDescriptor& b) {
    return a.kind == b.kind && sameVec(a.positionOrDirection, b.positionOrDirection) &&
           sameVec(a.color, b.color) && sameFloat(a.radiance, b.radiance) &&
           sameVec(a.spotDirection, b.spotDirection) &&
           sameFloat(a.innerConeRadians, b.innerConeRadians) &&
           sameFloat(a.outerConeRadians, b.outerConeRadians) &&
           sameFloat(a.rangeMeters, b.rangeMeters) &&
           sameFloat(a.falloffExponent, b.falloffExponent) &&
           sameVec(a.rightVector, b.rightVector) && sameVec(a.upVector, b.upVector) &&
           sameFloat(a.width, b.width) && sameFloat(a.height, b.height) &&
           a.isStatic == b.isStatic && a.label == b.label && a.castsShadow == b.castsShadow;
}

LightDescriptor light(LightKind kind, int id) {
    LightDescriptor result;
    result.kind = kind;
    result.positionOrDirection = {float(id), 2.0f, 3.0f};
    result.color = {0.25f, 0.5f, 0.75f};
    result.radiance = 2.0f;
    result.spotDirection = {1.0f, 2.0f, 3.0f};
    result.innerConeRadians = 0.2f;
    result.outerConeRadians = 0.4f;
    result.rangeMeters = 7.0f;
    result.falloffExponent = 1.5f;
    result.rightVector = {1.0f, 2.0f, 4.0f};
    result.upVector = {3.0f, 4.0f, 5.0f};
    result.width = 6.0f;
    result.height = 8.0f;
    result.isStatic = true;
    result.label = "light-" + std::to_string(id);
    return result;
}

void checkConversion(const LightDescriptor& input, LightKind expected) {
    const auto before = input;
    const auto actual = mdojo::proceduralAccentForRenderer(input);
    auto wanted = before;
    wanted.kind = expected;
    require(sameLight(actual, wanted), "conversion changed an unexpected field or kind");
    require(sameLight(input, before), "conversion mutated the source descriptor");
}

void checkConversionBoundary() {
    constexpr std::array localKinds{LightKind::Point, LightKind::Spot,
                                     LightKind::AreaRect, LightKind::AreaDisk};
    const std::array nonfinite{std::numeric_limits<float>::quiet_NaN(),
                               std::numeric_limits<float>::infinity(),
                               -std::numeric_limits<float>::infinity()};
    for (auto kind : localKinds) {
        auto source = light(kind, 1);
        checkConversion(source, kind);
        source.radiance = -2.0f;
        checkConversion(source, kind);
        for (float zero : {0.0f, -0.0f}) {
            source = light(kind, 2);
            source.radiance = zero;
            checkConversion(source, LightKind::None);
            source = light(kind, 3);
            source.color = {zero, -0.0f, 0.0f};
            checkConversion(source, LightKind::None);
        }
        source = light(kind, 4);
        source.color = {0.0f, 0.0f, 1.0f};
        checkConversion(source, kind);
        for (float invalid : nonfinite) {
            source = light(kind, 5);
            source.radiance = invalid;
            source.color = {0.0f, 0.0f, 0.0f};
            checkConversion(source, kind);
            for (int component = 0; component < 3; ++component) {
                source = light(kind, 6);
                source.radiance = 0.0f;
                source.color[component] = invalid;
                checkConversion(source, kind);
            }
        }
        source = light(kind, 7);
        source.radiance = 0.0f;
        source.castsShadow = true;
        checkConversion(source, kind);
        source.radiance = 2.0f;
        source.color = {0.0f, -0.0f, 0.0f};
        checkConversion(source, kind);
    }
    for (auto kind : {LightKind::None, LightKind::Directional, static_cast<LightKind>(99)}) {
        auto source = light(kind, 8);
        source.radiance = 0.0f;
        checkConversion(source, kind);
        source.radiance = 1.0f;
        source.color = {0.0f, 0.0f, 0.0f};
        checkConversion(source, kind);
    }
}

void checkSelection() {
    const auto base = mdojo::dojoVisualProfile();
    {
        auto profile = base;
        profile.accentLights.push_back(light(LightKind::Point, 99));
        const auto before = profile.accentLights;
        mdojo::applyProceduralLightPolicy(profile, {});
        require(sameLight(profile.lights[0], base.lights[0]) &&
                sameLight(profile.lights[1], base.lights[1]) &&
                profile.accentLights.size() == 1 && sameLight(profile.accentLights[0], before[0]) &&
                sameFloat(profile.exposure, base.exposure), "empty input changed the profile");
    }
    {
        auto profile = base;
        const std::vector input{light(LightKind::Directional, 1)};
        mdojo::applyProceduralLightPolicy(profile, input);
        require(sameLight(profile.lights[0], base.lights[0]) &&
                sameLight(profile.lights[1], base.lights[1]) &&
                profile.accentLights.size() == 1 && sameLight(profile.accentLights[0], input[0]),
                "single directional must remain an accent");
    }
    for (std::size_t existing : {0u, 13u, 14u}) {
        auto profile = base;
        for (std::size_t i = 0; i < existing; ++i)
            profile.accentLights.push_back(light(LightKind::Spot, 100 + int(i)));
        const auto originalAccents = profile.accentLights;
        std::vector<LightDescriptor> input{light(LightKind::Directional, 1),
                                           light(LightKind::Directional, 2)};
        for (int i = 0; i < 16; ++i) input.push_back(light(LightKind::Point, i + 3));
        input[2].radiance = 0.0f;
        input[3].castsShadow = true;
        input[3].radiance = 0.0f;
        const auto originalInput = input;
        mdojo::applyProceduralLightPolicy(profile, input);
        require(sameLight(profile.lights[0], input[0]) && sameLight(profile.lights[1], input[1]),
                "leading directional pair must replace the base rig");
        require(profile.accentLights.size() == 14, "accent selection must stop at 14");
        for (std::size_t i = 0; i < existing; ++i)
            require(sameLight(profile.accentLights[i], originalAccents[i]), "existing accent changed");
        for (std::size_t i = existing; i < profile.accentLights.size(); ++i) {
            auto expected = input[2 + i - existing];
            if (i == existing) expected.kind = LightKind::None;
            require(sameLight(profile.accentLights[i], expected),
                    "accent order, shadow claimant or selected inactive slot changed");
        }
        for (std::size_t i = 0; i < input.size(); ++i)
            require(sameLight(input[i], originalInput[i]), "selection mutated source lights");
    }
    {
        auto profile = base;
        const std::vector input{light(LightKind::Directional, 1), light(LightKind::Point, 2),
                                light(LightKind::Directional, 3)};
        mdojo::applyProceduralLightPolicy(profile, input);
        require(sameLight(profile.lights[0], base.lights[0]) &&
                sameLight(profile.lights[1], base.lights[1]) &&
                profile.accentLights.size() == input.size(),
                "non-leading directional pair must not replace the base rig");
        for (std::size_t i = 0; i < input.size(); ++i)
            require(sameLight(profile.accentLights[i], input[i]), "partial pair changed accent order");
    }
}
} // namespace

int main() {
    checkConversionBoundary();
    checkSelection();
    std::cout << "procedural light policy contract passed\n";
}
