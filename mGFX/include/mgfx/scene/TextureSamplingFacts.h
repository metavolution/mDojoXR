#pragma once

// Cold adoption facts for logical texture slots. Canonical bounded histograms
// retain mixed contracts without treating the first texture as representative.
#include <array>
#include <cstdint>
#include <limits>
#include "mgfx/vk/SamplerState.h"

namespace mgfx::scene {

struct TextureSamplingKey {
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::uint32_t mipLevels = 0;
    vk::SamplerState sampler{};
    bool operator==(const TextureSamplingKey&) const = default;
    auto operator<=>(const TextureSamplingKey&) const = default;
};

struct TextureSamplingEntry {
    TextureSamplingKey key{};
    std::uint64_t count = 0;
};

struct TextureSamplingFacts {
    static constexpr std::uint32_t kMaxContracts = 16;
    bool known = false; // A default/manual handle has no adoption proof.
    std::uint64_t textureSlots = 0;
    std::uint32_t entryCount = 0;
    std::array<TextureSamplingEntry, kMaxContracts> entries{};

    [[nodiscard]] static TextureSamplingFacts begin() noexcept {
        TextureSamplingFacts facts;
        facts.known = true;
        return facts;
    }

    void observe(const vk::SamplerState* sampler, VkFormat format,
                 std::uint32_t mipLevels) noexcept {
        if (textureSlots == std::numeric_limits<std::uint64_t>::max()) {
            known = false;
            return;
        }
        ++textureSlots;
        if (!known) return;
        if (!sampler || !sampler->valid() || format == VK_FORMAT_UNDEFINED || mipLevels == 0) {
            known = false;
            return;
        }
        const TextureSamplingKey key{format, mipLevels, *sampler};
        for (std::uint32_t i = 0; i < entryCount; ++i) {
            if (entries[i].key == key) {
                ++entries[i].count;
                return;
            }
        }
        if (entryCount == kMaxContracts) {
            known = false;
            return;
        }
        // Insertion sort over at most 16 immutable value keys; order does not
        // depend on worker completion, allocation addresses or cache hit order.
        std::uint32_t position = entryCount;
        while (position > 0 && key < entries[position - 1].key) {
            entries[position] = entries[position - 1];
            --position;
        }
        entries[position] = {key, 1};
        ++entryCount;
    }
};

} // namespace mgfx::scene
