#include "mgfx/OpaqueSceneCapturePolicy.h"

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
    using namespace mgfx;
    constexpr auto half = OpaqueSceneCaptureMode::HalfResolutionPyramid;
    constexpr auto full = OpaqueSceneCaptureMode::FullResolutionReference;
    constexpr auto baseline = resolveOpaqueSceneCaptureLayout(half, 3577, 2013);
    static_assert(baseline.width == 1788 && baseline.height == 1006 && baseline.mipLevels == 3);
    constexpr auto reference = resolveOpaqueSceneCaptureLayout(full, 3577, 2013);
    static_assert(reference.width == 3577 && reference.height == 2013 && reference.mipLevels == 3);
    constexpr auto tinyHalf = resolveOpaqueSceneCaptureLayout(half, 1, 1);
    static_assert(tinyHalf.width == 1 && tinyHalf.height == 1 && tinyHalf.mipLevels == 1);
    constexpr auto tinyFull = resolveOpaqueSceneCaptureLayout(full, 1, 2);
    static_assert(tinyFull.width == 1 && tinyFull.height == 2 && tinyFull.mipLevels == 2);
    static_assert(!resolveOpaqueSceneCaptureLayout(full, 0, 1).valid());
    static_assert(!resolveOpaqueSceneCaptureLayout(half, 1, 0).valid());
    static_assert(!resolveOpaqueSceneCaptureLayout(static_cast<OpaqueSceneCaptureMode>(255), 1, 1).valid());
    constexpr auto large = resolveOpaqueSceneCaptureLayout(full, UINT32_MAX, UINT32_MAX);
    static_assert(large.width == UINT32_MAX && large.height == UINT32_MAX && large.mipLevels == 3);

    for (std::uint32_t w = 1; w < 32; ++w) for (std::uint32_t h = 1; h < 32; ++h) {
        const auto a = resolveOpaqueSceneCaptureLayout(half, w, h);
        const auto b = resolveOpaqueSceneCaptureLayout(full, w, h);
        assert(a.valid() && b.valid());
        assert(a.width == (w > 1 ? w / 2 : 1));
        assert(a.height == (h > 1 ? h / 2 : 1));
        assert(b.width == w && b.height == h);
        assert(a.mipLevels <= kOpaqueSceneMaxMips && b.mipLevels <= kOpaqueSceneMaxMips);
    }
}
