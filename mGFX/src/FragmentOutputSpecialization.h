#pragma once

// Bounded fragment specialization shared by mesh and direct sky construction.
// ID0 is mesh coverage; ID1 is the optional direct tone-map curve;
// ID2 is the optional layered-terrain recipe; ID3 is single-cascade shadow
// specialization for DirectForward Stage-1 pipelines. Info values
// borrow this object's data: keep both alive through synchronous Pipeline
// creation, never retain them in a returned factory result beyond that scope.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>

#include <vulkan/vulkan.h>

#include "mgfx/pbr/Tonemap.h"

namespace mgfx {

class FragmentOutputSpecialization {
public:
    explicit FragmentOutputSpecialization(
            std::optional<pbr::TonemapCurve> curve,
            bool translucent = false,
            bool terrainLayers = false,
            bool singleShadowCascade = false) {
        if (curve) {
            const auto id = static_cast<std::int32_t>(*curve);
            if (id < 0 || id >= pbr::kTonemapCurveCount) {
                throw std::invalid_argument("Direct tone-map specialization requires a valid curve");
            }
            m_data.tonemapCurve = id;
        }
        m_data.translucentSurface = translucent ? VK_TRUE : VK_FALSE;
        m_data.terrainLayers = terrainLayers ? VK_TRUE : VK_FALSE;
        m_data.singleShadowCascade = singleShadowCascade ? VK_TRUE : VK_FALSE;
    }

    [[nodiscard]] VkSpecializationInfo meshInfo() const & noexcept {
        const std::uint32_t curveCount = m_data.tonemapCurve >= 0 ? 1u : 0u;
        if (m_data.terrainLayers && m_data.singleShadowCascade)
            return {3u + curveCount, kTerrainSingleCascadeEntries.data(), sizeof(Data), &m_data};
        if (m_data.terrainLayers)
            return {2u + curveCount, kTerrainEntries.data(), sizeof(Data), &m_data};
        if (m_data.singleShadowCascade)
            return {2u + curveCount, kSingleCascadeEntries.data(), sizeof(Data), &m_data};
        return {1u + curveCount, kEntries.data(), sizeof(Data), &m_data};
    }

    [[nodiscard]] VkSpecializationInfo directInfo() const & noexcept {
        // Sky/minimal-unlit have literal coverage and do not declare ID0/ID3.
        return {1u, kEntries.data() + 1, sizeof(Data), &m_data};
    }

    // An info borrowed from a temporary would already dangle at the next line.
    VkSpecializationInfo meshInfo() const && = delete;
    VkSpecializationInfo directInfo() const && = delete;

private:
    struct Data {
        VkBool32 translucentSurface = VK_FALSE;
        std::int32_t tonemapCurve = -1; // shared GLSL runtime-selection sentinel
        VkBool32 terrainLayers = VK_FALSE;
        VkBool32 singleShadowCascade = VK_FALSE;
    };

    inline static constexpr std::array<VkSpecializationMapEntry, 2> kEntries{{
        {0u, static_cast<std::uint32_t>(offsetof(Data, translucentSurface)), sizeof(VkBool32)},
        {1u, static_cast<std::uint32_t>(offsetof(Data, tonemapCurve)), sizeof(std::int32_t)},
    }};
    inline static constexpr std::array<VkSpecializationMapEntry, 3> kTerrainEntries{{
        {0u, static_cast<std::uint32_t>(offsetof(Data, translucentSurface)), sizeof(VkBool32)},
        {2u, static_cast<std::uint32_t>(offsetof(Data, terrainLayers)), sizeof(VkBool32)},
        {1u, static_cast<std::uint32_t>(offsetof(Data, tonemapCurve)), sizeof(std::int32_t)},
    }};
    inline static constexpr std::array<VkSpecializationMapEntry, 3> kSingleCascadeEntries{{
        {0u, static_cast<std::uint32_t>(offsetof(Data, translucentSurface)), sizeof(VkBool32)},
        {3u, static_cast<std::uint32_t>(offsetof(Data, singleShadowCascade)), sizeof(VkBool32)},
        {1u, static_cast<std::uint32_t>(offsetof(Data, tonemapCurve)), sizeof(std::int32_t)},
    }};
    inline static constexpr std::array<VkSpecializationMapEntry, 4> kTerrainSingleCascadeEntries{{
        {0u, static_cast<std::uint32_t>(offsetof(Data, translucentSurface)), sizeof(VkBool32)},
        {2u, static_cast<std::uint32_t>(offsetof(Data, terrainLayers)), sizeof(VkBool32)},
        {3u, static_cast<std::uint32_t>(offsetof(Data, singleShadowCascade)), sizeof(VkBool32)},
        {1u, static_cast<std::uint32_t>(offsetof(Data, tonemapCurve)), sizeof(std::int32_t)},
    }};
    Data m_data{};
};

} // namespace mgfx
