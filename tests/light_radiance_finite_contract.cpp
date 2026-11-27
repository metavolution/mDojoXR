#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/ShadowUniformPacker.h"

namespace {
using namespace mgfx::pbr;
using mgfx::math::vec3;

void require(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "light radiance finite contract: %s\n", message);
        std::exit(1);
    }
}

void check(const vec3& color, float radiance, const vec3& expected) {
    LightSourceRegistry registry{};
    for (std::size_t i = 0; i < 3; ++i) {
        auto& light = registry.slots[i];
        light.kind = i == 2 ? LightKind::Point : LightKind::Directional;
        light.positionOrDirection = {0.0f, -1.0f, 0.0f};
        light.color = color;
        light.radiance = radiance;
        light.falloffExponent = 1.5f;
    }
    std::array<GPULightBlock, 3> packed{};
    registry.packSpanInto(packed, 3);
    for (const auto& entry : packed) {
        require(vec3(entry.colorRadiance) == expected && entry.colorRadiance.w == 1.5f,
                "packed radiance or falloff differs from expected value");
    }
    const auto sun = resolveFirstDirectionalSun(registry, 3);
    const auto fill = resolveSecondDirectionalFill(registry, 3);
    require(sun.found && fill.found && sun.preMultipliedColor == expected &&
            fill.preMultipliedColor == expected,
            "directional summary differs from packed radiance");
}
} // namespace

int main() {
    const float max = std::numeric_limits<float>::max();
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    check({0.5f, 1.0f, 2.0f}, 4.0f, {2.0f, 4.0f, 8.0f});
    check({-0.5f, 1.0f, 2.0f}, 2.0f, {-1.0f, 2.0f, 4.0f});
    check({1.0f, 2.0f, 3.0f}, -1.0f, vec3(0.0f));
    check({max, 1.0f, 1.0f}, 0.5f, {max * 0.5f, 0.5f, 0.5f});
    for (int component = 0; component < 3; ++component) {
        vec3 color(1.0f);
        color[component] = max;
        check(color, 2.0f, vec3(0.0f));
        color[component] = -max;
        check(color, 2.0f, vec3(0.0f));
        color[component] = nan;
        check(color, 1.0f, vec3(0.0f));
        color[component] = inf;
        check(color, 1.0f, vec3(0.0f));
    }
    check(vec3(1.0f), inf, vec3(0.0f));
    check(vec3(1.0f), -inf, vec3(0.0f));
    check(vec3(1.0f), nan, vec3(0.0f));
    std::puts("light radiance finite contract passed");
}
