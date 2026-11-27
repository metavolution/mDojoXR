// demo/window/main.cpp — first runnable: open a window, render a clear color
// that animates with the atmosphere preset.
//
// What this demonstrates:
//   - Vulkan 1.3 backend boot (Context = window + instance + surface + device)
//   - Swapchain with depth attachment via dynamic rendering
//   - Per-frame acquire / record / submit / present cadence
//   - Phase 0 PBR primitives (Atmosphere) driving a per-frame value
//
// What is intentionally NOT here yet:
//   - any geometry (next pass)
//   - any pipeline / shaders / descriptor sets (next pass)
//   - texture loading, IBL prefilter (Phase 2)
//
// Run with:
//     cmake --build build --target mgfx_demo_window
//     ./build/mgfx_demo_window

#include <cmath>
#include <cstdio>
#include <stdexcept>

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/math/Color.h"

using namespace mgfx;

int main() try {
    vk::Context ctx({
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — phase 1.0 clear-color demo",
    });

    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    // Authoring-side: pick an atmosphere preset. Phase 0 ships Atmosphere as
    // a plain CPU struct; here we lerp horizon→zenith over time so the demo
    // window visibly cycles colors.
    pbr::Atmosphere atmo{};
    atmo.horizonTint  = math::vec3(0.95f, 0.55f, 0.30f);   // warm sunset
    atmo.zenithTint   = math::vec3(0.10f, 0.20f, 0.55f);   // dusk blue
    atmo.worldRadiance = 1.0f;

    while (!ctx.window().shouldClose()) {
        ctx.window().pollEvents();

        loop.drawFrame([&](const vk::FrameContext& fc) {
            // Cycle clear color: horizon ↔ zenith over 6 seconds, ease-in-out.
            const float t = static_cast<float>(0.5 + 0.5 * std::sin(fc.totalSeconds));
            math::vec3 c = (1.0f - t) * atmo.horizonTint + t * atmo.zenithTint;

            // The swapchain's color image is sRGB-encoded by the driver at
            // store time, so we write *linear* values.
            VkClearValue clearColor{};
            clearColor.color = { { c.r, c.g, c.b, 1.0f } };

            VkClearValue clearDepth{};
            clearDepth.depthStencil = { 1.0f, 0 };

            VkRenderingAttachmentInfo color{};
            color.sType        = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color.imageView    = fc.swapchainImageView;
            color.imageLayout  = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp       = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp      = VK_ATTACHMENT_STORE_OP_STORE;
            color.clearValue   = clearColor;

            VkRenderingAttachmentInfo depth{};
            depth.sType        = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth.imageView    = fc.depthImageView;
            depth.imageLayout  = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth.loadOp       = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth.storeOp      = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth.clearValue   = clearDepth;

            VkRenderingInfo ri{};
            ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea.offset    = {0, 0};
            ri.renderArea.extent    = fc.extent;
            ri.layerCount           = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments    = &color;
            ri.pDepthAttachment     = &depth;

            vkCmdBeginRendering(fc.cmd, &ri);
            // No draws yet — just a clear. Next pass adds a textured cube.
            vkCmdEndRendering(fc.cmd);
        });
    }

    loop.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx demo] fatal: %s\n", e.what());
    return 1;
}
