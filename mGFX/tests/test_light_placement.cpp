#include "mgfx/pbr/LightPlacement.h"

#include <bit>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace mgfx;
using namespace mgfx::pbr;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool sameFloat(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}
bool sameVector(const math::vec3& a, const math::vec3& b) {
    return sameFloat(a.x, b.x) && sameFloat(a.y, b.y) && sameFloat(a.z, b.z);
}
// Compare authored fields rather than padding or the representation of string.
bool sameLight(const LightDescriptor& a, const LightDescriptor& b) {
    return a.kind == b.kind && sameVector(a.positionOrDirection, b.positionOrDirection) &&
        sameVector(a.color, b.color) && sameFloat(a.radiance, b.radiance) &&
        sameVector(a.spotDirection, b.spotDirection) &&
        sameFloat(a.innerConeRadians, b.innerConeRadians) &&
        sameFloat(a.outerConeRadians, b.outerConeRadians) &&
        sameFloat(a.rangeMeters, b.rangeMeters) && sameFloat(a.falloffExponent, b.falloffExponent) &&
        sameVector(a.rightVector, b.rightVector) && sameVector(a.upVector, b.upVector) &&
        sameFloat(a.width, b.width) && sameFloat(a.height, b.height) &&
        a.isStatic == b.isStatic && a.label == b.label && a.castsShadow == b.castsShadow;
}

LightDescriptor authored(LightKind kind) {
    LightDescriptor light;
    light.kind = kind;
    light.positionOrDirection = {1.0f, -2.0f, 3.0f};
    light.color = {0.25f, -0.0f, std::bit_cast<float>(std::uint32_t{0x7fc12345})};
    light.radiance = 7.0f;
    light.spotDirection = {0.25f, -1.0f, -0.0f};
    light.innerConeRadians = 0.125f;
    light.outerConeRadians = 0.75f;
    light.rangeMeters = 5.0f;
    light.falloffExponent = 1.5f;
    light.rightVector = {0.0f, 1.0f, -0.0f};
    light.upVector = {0.0f, 0.0f, 1.0f};
    light.width = 3.0f;
    light.height = 4.0f;
    light.isStatic = true;
    light.label = "authored light";
    light.castsShadow = true;
    return light;
}

void expectRejected(LightDescriptor light, float scale, math::vec3 translation,
                    const char* message) {
    const auto before = light;
    require(!placeLightUniform(light, scale, translation), message);
    require(sameLight(light, before), "rejected placement changed a descriptor field");
}

void successfulPlacements() {
    for (LightKind kind : {LightKind::Point, LightKind::Spot, LightKind::AreaRect, LightKind::AreaDisk}) {
        auto light = authored(kind);
        auto expected = light;
        expected.positionOrDirection = {3.5f, -2.0f, 8.0f};
        expected.rangeMeters = 10.0f;
        if (kind == LightKind::AreaRect || kind == LightKind::AreaDisk) expected.width = 6.0f;
        if (kind == LightKind::AreaRect) expected.height = 8.0f;
        require(placeLightUniform(light, 2.0f, {1.5f, 2.0f, 2.0f}),
                "valid positional light rejected");
        require(sameLight(light, expected), "positional placement changed wrong values or inactive fields");
    }

    for (LightKind kind : {LightKind::None, LightKind::Directional}) {
        auto light = authored(kind);
        // These fields are not active for either kind; placement is not validation.
        light.positionOrDirection.x = std::numeric_limits<float>::infinity();
        light.rangeMeters = -1.0f;
        const auto expected = light;
        require(placeLightUniform(light, 2.0f, {1.5f, 2.0f, 2.0f}), "no-op light rejected");
        require(sameLight(light, expected), "None or Directional light was modified");
    }

    for (LightKind kind : {LightKind::Point, LightKind::Spot, LightKind::AreaRect, LightKind::AreaDisk}) {
        auto light = authored(kind);
        light.rangeMeters = -0.0f;
        if (kind == LightKind::AreaRect || kind == LightKind::AreaDisk) light.width = -0.0f;
        if (kind == LightKind::AreaRect) light.height = 0.0f;
        auto expected = light;
        expected.positionOrDirection = {3.5f, -2.0f, 8.0f};
        require(placeLightUniform(light, 2.0f, {1.5f, 2.0f, 2.0f}), "zero length sentinel rejected");
        require(sameLight(light, expected), "zero sentinel or inactive field changed");
    }

    // Inactive dimensions must neither reject placement nor be overwritten.
    for (LightKind kind : {LightKind::Point, LightKind::Spot, LightKind::AreaDisk}) {
        auto light = authored(kind);
        light.height = std::bit_cast<float>(std::uint32_t{0x7fc12345});
        if (kind != LightKind::AreaDisk) light.width = std::bit_cast<float>(std::uint32_t{0xffc23456});
        auto expected = light;
        expected.positionOrDirection = {3.5f, -2.0f, 8.0f};
        expected.rangeMeters = 10.0f;
        if (kind == LightKind::AreaDisk) expected.width = 6.0f;
        require(placeLightUniform(light, 2.0f, {1.5f, 2.0f, 2.0f}), "inactive dimensions rejected");
        require(sameLight(light, expected), "inactive dimensions were changed");
    }

    // 2*max overflows float before adding -max, but its double result is max.
    const float max = std::numeric_limits<float>::max();
    auto light = authored(LightKind::Point);
    light.positionOrDirection.x = max;
    auto expected = light;
    expected.positionOrDirection = {max, -4.0f, 6.0f};
    expected.rangeMeters = 10.0f;
    require(placeLightUniform(light, 2.0f, {-max, 0.0f, 0.0f}), "representable cancellation rejected");
    require(sameLight(light, expected), "double-intermediate cancellation changed result");
}

void rejectedPlacements() {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::bit_cast<float>(std::uint32_t{0x7fc12345});
    const float max = std::numeric_limits<float>::max();
    const float tiny = std::numeric_limits<float>::denorm_min();
    const math::vec3 translation(1.5f, 2.0f, 2.0f);

    auto invalidKind = authored(static_cast<LightKind>(99));
    expectRejected(invalidKind, 2.0f, translation, "unsupported kind accepted");
    for (float scale : {0.0f, -0.0f, -1.0f, inf, -inf, nan})
        expectRejected(authored(LightKind::Point), scale, translation, "invalid scale accepted");

    // Global placement inputs are validated even for nonspatial kinds.
    for (LightKind kind : {LightKind::None, LightKind::Directional}) {
        expectRejected(authored(kind), 0.0f, translation, "no-op light accepted invalid scale");
        expectRejected(authored(kind), 2.0f, {0.0f, nan, 0.0f},
                       "no-op light accepted invalid translation");
    }

    for (int axis = 0; axis < 3; ++axis) {
        for (float invalid : {inf, -inf, nan}) {
            auto badTranslation = translation;
            badTranslation[axis] = invalid;
            expectRejected(authored(LightKind::Point), 2.0f, badTranslation,
                           "nonfinite translation accepted");
            auto badPosition = authored(LightKind::Point);
            badPosition.positionOrDirection[axis] = invalid;
            expectRejected(badPosition, 2.0f, translation, "nonfinite position accepted");
        }
        auto overflow = authored(LightKind::Point);
        overflow.positionOrDirection[axis] = max;
        expectRejected(overflow, 2.0f, math::vec3(0.0f), "overflowing position accepted");
    }

    // Exercise each kind/field combination: a future kind-specific path must
    // retain the same checks. Rect height fails after range and width.
    struct ActiveLength { LightKind kind; float LightDescriptor::* field; };
    for (const ActiveLength active : {
             ActiveLength{LightKind::Point, &LightDescriptor::rangeMeters},
             ActiveLength{LightKind::Spot, &LightDescriptor::rangeMeters},
             ActiveLength{LightKind::AreaRect, &LightDescriptor::rangeMeters},
             ActiveLength{LightKind::AreaDisk, &LightDescriptor::rangeMeters},
             ActiveLength{LightKind::AreaRect, &LightDescriptor::width},
             ActiveLength{LightKind::AreaDisk, &LightDescriptor::width},
             ActiveLength{LightKind::AreaRect, &LightDescriptor::height}}) {
        for (float invalid : {-1.0f, inf, -inf, nan}) {
            auto light = authored(active.kind);
            light.*active.field = invalid;
            expectRejected(light, 2.0f, translation, "invalid active length accepted");
        }
        auto overflow = authored(active.kind);
        overflow.*active.field = max;
        expectRejected(overflow, 2.0f, translation, "overflowing active length accepted");
        auto underflow = authored(active.kind);
        underflow.*active.field = tiny;
        expectRejected(underflow, 0.25f, translation, "positive length narrowing to zero accepted");
    }
}
} // namespace

int main() {
    try {
        successfulPlacements();
        rejectedPlacements();
        std::cout << "light placement: all kinds, spatial values, sentinels and transactional failures passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
