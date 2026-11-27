#pragma once
#include "mgfx/Camera.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include <cstddef>
#include <deque>
namespace mgfx {
class Drawable;
class Engine {
public:
    struct Config {
        RenderQuality quality{};
        std::size_t maxSceneAdoptionPayloadBytes = 1024ULL * 1024ULL * 1024ULL;
        std::size_t maxDecodedTextureBytes = 256ULL * 1024ULL * 1024ULL;
        std::size_t maxConcurrentDecodedTextureBytes = 256ULL * 1024ULL * 1024ULL;
        std::size_t maxTexturePreparationWorkspaceBytes = 512ULL * 1024ULL * 1024ULL;
        std::uint32_t maxTextureDimension = 16384;
        bool adoptNormalMeanMips = false;
    };
    Engine() { ctx.device().physicalProps.limits.maxImageDimension2D = 16384; }
    [[nodiscard]] Config& config() noexcept { return cfg; }
    [[nodiscard]] const Config& config() const noexcept { return cfg; }
    [[nodiscard]] vk::Context& context() noexcept { return ctx; }
    enum class Retirement { Ready, Busy, Throw };
    scene::SceneHandle adopt(const scene::Scene&);
    bool tryRetireScene(scene::SceneHandle&);
    [[nodiscard]] MaterialLibrary* materials() noexcept { return materialOwner; }
    [[nodiscard]] vk::FrameLoop& frameLoop() noexcept { return frame; }
    MaterialLibrary* materialOwner = nullptr;
    vk::FrameLoop frame;
    Config cfg;
    vk::Context ctx;
    bool failAdopt = false;
    bool failAllocationOnReturn = false;
    std::size_t adoptCalls = 0;
    std::size_t retireCalls = 0;
    std::deque<Retirement> decisions;
};
}
