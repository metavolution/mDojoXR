// Production fog resolver with minimal frame and view doubles.
#include "mgfx/FogObservation.h"
#include <vulkan/vulkan.h>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <type_traits>

template<class T> T handle(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
namespace mgfx {
namespace vk {
using ResourceID = std::uint32_t;
constexpr ResourceID kInvalidResourceID = ~ResourceID{0};
struct FrameContext { std::uint32_t frameIndex = 0; };
}
struct FrameFogVolumeObservation {
    FogVolumeIdentity identity{};
    vk::ResourceID resource = vk::kInvalidResourceID;
    VkImage image = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};
struct FrameViewContext {
    std::uint32_t resourceViewSlot = 0;
    std::uint64_t targetGeneration = 9, renderSequence = 21;
    FogObservationPlan fog{};
    FrameFogVolumeObservation fogVolume{};
};
#include "fog_composition_methods.inc"
}

int main() {
    using namespace mgfx;
    const vk::FrameContext frame{1};
    FrameViewContext left{}, right{};
    right.resourceViewSlot = 1;
    left.fog = resolveFogObservation(true, false, 0.5f, 0.02f, false);
    right.fog = resolveFogObservation(true, true, 0.5f, 0.02f, true);
    right.fogVolume = {{1, 1, 9, 21}, 7, handle<VkImage>(10),
                       handle<VkImageView>(11), handle<VkSampler>(12)};
    assert(resolveViewFogMode(frame, left) == FogMode::Analytical);
    assert(resolveViewFogMode(frame, right) == FogMode::Froxel);

    FrameViewContext missing = right;
    missing.fogVolume = {};
    assert(resolveViewFogMode(frame, missing) == FogMode::Analytical);
    missing.fog.effective = FogMode::Disabled;
    assert(resolveViewFogMode(frame, missing) == FogMode::Disabled);
    missing.fog.effective = FogMode::Analytical;
    assert(resolveViewFogMode(frame, missing) == FogMode::Analytical);

    const auto rejects = [&](const FrameViewContext& view) {
        try { (void)resolveViewFogMode(frame, view); }
        catch (const std::logic_error&) { return true; }
        return false;
    };
    FrameViewContext stale = right;
    stale.fogVolume.identity.frameIndex = 0;
    assert(rejects(stale));
    stale = right; stale.fogVolume.identity.viewSlot = 0;
    assert(rejects(stale));
    stale = right; stale.fogVolume.identity.targetGeneration = 8;
    assert(rejects(stale));
    stale = right; stale.fogVolume.identity.renderSequence = 20;
    assert(rejects(stale));
    stale = right; stale.fogVolume.image = VK_NULL_HANDLE;
    assert(rejects(stale));
    stale = right; stale.fogVolume.imageView = VK_NULL_HANDLE;
    assert(rejects(stale));
    stale = right; stale.fogVolume.sampler = VK_NULL_HANDLE;
    assert(rejects(stale));
    stale = right; stale.fog.effective = FogMode::Analytical;
    assert(rejects(stale));

    // A missing resource may not carry any part of a publication.
    stale = missing; stale.fogVolume.image = handle<VkImage>(10);
    assert(rejects(stale));
    stale = missing; stale.fogVolume.imageView = handle<VkImageView>(11);
    assert(rejects(stale));
    stale = missing; stale.fogVolume.sampler = handle<VkSampler>(12);
    assert(rejects(stale));
    stale = missing; stale.fogVolume.identity.targetGeneration = 9;
    assert(rejects(stale));
    stale = missing; stale.fogVolume.identity.renderSequence = 21;
    assert(rejects(stale));
    std::cout << "fog composition: per-eye modes and publication identity passed\n";
}
