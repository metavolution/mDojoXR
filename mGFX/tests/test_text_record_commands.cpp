#include "../src/TextOverlayLayout.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
struct Draw { std::uint32_t count, first, viewMask; VkViewport viewport; VkRect2D scissor; };
VkViewport viewport{};
VkRect2D scissor{};
std::uint32_t activeViewMask = 0xFFFFFFFFu;
std::vector<Draw> draws;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkViewport* p) { viewport = *p; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkRect2D* p) { scissor = *p; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, std::uint32_t vertices, std::uint32_t count, std::uint32_t, std::uint32_t first) {
    check(vertices == 6, "unexpected glyph geometry"); draws.push_back({count, first, activeViewMask, viewport, scissor});
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, std::uint32_t, std::uint32_t, const VkDescriptorSet*, std::uint32_t, const std::uint32_t*) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t, std::uint32_t size, const void* data) {
    if (data && size >= 8) {
        std::memcpy(&activeViewMask, static_cast<const std::uint8_t*>(data) + 4, sizeof(activeViewMask));
    }
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkBuffer*, const VkDeviceSize*) {}

namespace mgfx {
namespace pbr { struct TextPushConstantBlock { float gammaPow = 1.0f; std::uint32_t activeViewMask = 0xFFFFFFFFu; }; }
namespace vk {
struct Pipeline { void bind(VkCommandBuffer) const {} VkPipelineLayout layout() const { return VK_NULL_HANDLE; } };
struct Buffer { VkBuffer handle() const { return VK_NULL_HANDLE; } };
}
struct TextPass {
    struct Batch { text_overlay::Scope scope; std::uint32_t viewSlot, first, count; VkExtent2D extent; text_overlay::Bounds bounds; };
    struct Arena { std::uint32_t glyphCount; bool gpuUploaded = false; vk::Buffer* buf; vk::Buffer* gpuBuf = nullptr; std::vector<Batch> batches; };
    struct { bool enabled = true; } m_cfg;
    vk::Pipeline pipeline, *m_textPipeline = &pipeline;
    vk::Buffer buffer;
    struct OwnedSet { VkDescriptorSet value; VkDescriptorSet get() const { return value; } };
    std::vector<OwnedSet> m_textSets{{VK_NULL_HANDLE}};
    std::vector<Arena> m_textArenas{{0, false, &buffer, nullptr, {}}};
    std::size_t frameSlotIndex(std::uint32_t frame) const { return frame; }
    void recordCommands(VkCommandBuffer, std::uint32_t, VkExtent2D, VkOffset2D, bool, std::uint32_t, bool) const;
    void recordMultiviewStereoCommands(VkCommandBuffer, std::uint32_t, VkExtent2D, VkOffset2D, VkExtent2D, VkOffset2D) const;
};
#include "text_record_commands.inc"
}

int main() {
    try {
        using namespace mgfx;
        using text_overlay::Scope;
        TextPass pass;
        auto& arena = pass.m_textArenas[0];
        arena.glyphCount = 9;
        arena.batches = {
            {Scope::OutputGlobal, 0, 0, 2, {1001, 600}, {495, 10, 506, 30}},
            {Scope::ViewLocal, 0, 2, 3, {500, 600}, {8, 18, 50, 40}},
            {Scope::ViewLocal, 1, 5, 4, {501, 600}, {8, 18, 50, 40}},
        };
        auto record = [&](VkOffset2D offset, VkExtent2D extent, bool setViewport, std::uint32_t eye, bool desktop) {
            draws.clear(); viewport = {}; scissor = {};
            pass.recordCommands(VK_NULL_HANDLE, 0, extent, offset, setViewport, eye, desktop);
        };
        record({500, 0}, {501, 600}, false, 1, true);
        check(draws.size() == 2 && draws[0].first == 0 && draws[0].count == 2 && draws[1].first == 5 && draws[1].count == 4,
              "right view drew wrong batches with inherited viewport");
        check(draws[0].viewport.x == 0 && draws[0].viewport.width == 1001 && draws[0].scissor.offset.x == 500 &&
              draws[1].viewport.x == 500 && draws[1].viewport.width == 501 && draws[1].scissor.offset.x == 506,
              "right view used wrong global or local coordinate domain");
        record({0, 0}, {500, 600}, true, 0, true);
        check(draws.size() == 2 && draws[0].first == 0 && draws[1].first == 2 &&
              draws[0].scissor.offset.x + static_cast<int>(draws[0].scissor.extent.width) == 500,
              "left view selected or clipped batches incorrectly");
        record({0, 0}, {501, 600}, false, 1, false);
        check(draws.size() == 1 && draws[0].first == 5 && draws[0].viewport.width == 501,
              "XR accepted global or other-eye text");
        draws.clear(); viewport = {}; scissor = {}; activeViewMask = 0xFFFFFFFFu;
        pass.recordMultiviewStereoCommands(VK_NULL_HANDLE, 0, {500, 600}, {0, 0}, {501, 600}, {0, 0});
        check(draws.size() == 2 &&
              draws[0].first == 2 && draws[0].count == 3 && draws[0].viewMask == 0x1u &&
              draws[0].viewport.width == 500 &&
              draws[1].first == 5 && draws[1].count == 4 && draws[1].viewMask == 0x2u &&
              draws[1].viewport.width == 501,
              "multiview stereo text emitted wrong per-eye batches or view masks");
        record({0, 0}, {500, 600}, false, 1, false);
        check(draws.empty(), "stale local extent accepted");
        arena.batches.clear();
        record({0, 0}, {500, 600}, false, 0, true);
        check(draws.empty(), "missing batch metadata drew unscoped glyphs");
        std::puts("text record commands: scope and viewport checks passed");
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
