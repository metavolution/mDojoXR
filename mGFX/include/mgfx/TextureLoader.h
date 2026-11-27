#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/core/TaskGraph.h"
#include <memory>
#include <string>
#include <future>

namespace mgfx {

class TextureLoader {
public:
    static std::unique_ptr<vk::Image> load2D(vk::Context& ctx, const std::string& path, bool srgb = true, bool generateMips = true);

    // Enqueues decode and GPU upload on the provided TaskGraph, or returns a
    // ready future when it is null. ctx is a non-null borrow and must outlive
    // queued work and any returned Image (including an Image held by a future).
    // Drain/join the pool before releasing Context; waiting for task completion
    // alone does not destroy future-owned images. Callers own these lifetimes.
    static std::future<std::unique_ptr<vk::Image>> load2DAsync(vk::Context* ctx, core::TaskGraph* taskGraph, const std::string& path, bool srgb = true, bool generateMips = true);
};

} // namespace mgfx
