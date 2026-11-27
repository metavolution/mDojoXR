#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include "mgfx/pbr/Light.h"

namespace mgfx::detail {

// A full registry may contain data even in inactive slots. Copy into reusable
// heap storage before publishing, so a failed label allocation cannot leave a
// partially updated registry with the old revision.
inline void replaceWholeLightRegistry(
    pbr::LightSourceRegistry& registry, const pbr::LightSourceRegistry& source,
    std::vector<pbr::LightDescriptor>& scratch) {
    static_assert(std::is_nothrow_swappable_v<pbr::LightDescriptor>);
    scratch.resize(pbr::kMaxLightSlots);
    for (std::size_t i = 0; i < scratch.size(); ++i)
        scratch[i] = source.slots[i];
    const std::uint32_t active = source.activeCount;
    // Swapping recycles old labels in scratch for future copies and cannot
    // fail after publication begins. Source may alias registry.
    for (std::size_t i = 0; i < scratch.size(); ++i)
        std::swap(registry.slots[i], scratch[i]);
    registry.activeCount = active;
}

// previousSpan bounds every possibly non-default descriptor, including None
// slots with labels. Preparing copies first keeps allocation failures atomic.
[[nodiscard]] inline std::size_t replaceLightRegistry(
    pbr::LightSourceRegistry& registry, std::size_t previousSpan,
    std::span<const pbr::LightDescriptor> lights) {
    if (lights.size() > pbr::kMaxLightSlots)
        throw std::length_error("Engine light rig exceeds registry capacity");
    std::vector<pbr::LightDescriptor> prepared(lights.begin(), lights.end());
    static_assert(std::is_nothrow_move_assignable_v<pbr::LightDescriptor>);
    const std::size_t limit = std::max(
        std::min(previousSpan, registry.slots.size()), prepared.size());
    std::uint32_t active = 0;
    for (std::size_t i = 0; i < limit; ++i) {
        registry.slots[i] = i < prepared.size()
            ? std::move(prepared[i]) : pbr::LightDescriptor{};
        if (registry.slots[i].kind != pbr::LightKind::None) ++active;
    }
    registry.activeCount = active;
    return prepared.size();
}

} // namespace mgfx::detail
