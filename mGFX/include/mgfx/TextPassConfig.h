#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>

namespace mgfx {

struct TextPassConfig {
    bool enabled = true;
    std::uint32_t framesInFlight = 2;
    std::uint32_t maxTextGlyphsPerFrame = 4096;
    VkFormat colorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    const char* fontPath = nullptr;
    float fontPixelHeight = 32.0f;
    std::uint32_t fontAtlasSize = 512;
    // Input demand is independent of visible output: whitespace and unsupported
    // bytes still cost a scan, while many short calls still cost setup.
    std::uint32_t maxTextBytesPerFrame = 16384;
    std::uint32_t maxTextCallsPerFrame = 256;
    // Direct-forward scope: text is drawn inside the MSAA scene scope, so its
    // pipeline must declare that scope's depth format and sample count (it
    // neither tests nor writes depth). Defaults keep the established
    // single-sample, depth-less composition-pass pipeline.
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
    bool fragmentDensityMap = false;
    std::uint32_t viewMask = 0;
};

} // namespace mgfx
