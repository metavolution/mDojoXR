#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>

namespace mgfx {
namespace vk {
class Context {};
class Image;
class Buffer;
class FrameLoop {
public:
    std::uint32_t framesInFlight() const { return frames; }
    std::uint32_t frames = 1;
};
} // namespace vk
enum class MraoAlphaMeaning { Unused, Wetness };
class Engine {
public:
    vk::Context& context() { return context_; }
    vk::FrameLoop& frameLoop() { return loop_; }
private:
    vk::Context context_;
    vk::FrameLoop loop_;
};
} // namespace mgfx
