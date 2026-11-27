#include "room.h"
#include "mgfx/Engine.h"
#include "mgfx/vk/FrameOutcome.h"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) try {
    bool quiet = false;
    unsigned frameLimit = 0;
    std::filesystem::path capturePath;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::puts("Usage: mini-dojo [--quiet] [--frames N] [--capture image.ppm]\n"
                      "Room only. Close the window to exit. Quiet/capture defaults to 24 frames.\n"
                      "Bounded runs stop after 120 seconds; no keyboard or mouse polling.");
            return 0;
        } else if (arg == "--quiet") quiet = true;
        else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view value(argv[++i]);
            const auto [end, error] = std::from_chars(value.data(), value.data()+value.size(), frameLimit);
            if (error != std::errc{} || end != value.data()+value.size() || !frameLimit || frameLimit > 10000)
                throw std::invalid_argument("--frames requires an integer from 1 to 10000");
        } else if (arg == "--capture" && i + 1 < argc) capturePath = argv[++i];
        else throw std::invalid_argument("Unknown/incomplete option; use --help");
    }
    if ((quiet || !capturePath.empty()) && !frameLimit) frameLimit = 24;

    // Capture state outlives FrameLoop and all its callbacks, including unwind.
    bool captured = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    const auto runtime = std::filesystem::absolute(argv[0]).parent_path();
    mgfx::vk::Context::CreateInfo host{};
    host.title = "Mini Dojo - room only";
    host.width = 960; host.height = 600;
    host.desktopFullscreenWindowed = false;
    host.preferX11CurrentMode = false;
    host.windowVisible = !quiet;
    host.enableValidation = false;
    host.shaderBinaryDirectory = runtime / "shaders";
    mgfx::vk::Context context(host);
    mgfx::vk::Swapchain swapchain(context);
    mgfx::vk::FrameLoop loop(context, swapchain);
    mgfx::Engine::Config config{};
    config.quality = mgfx::RenderQuality::basic();
    config.desktopOutputLayout = mgfx::PresentationOutputLayout::SingleView;
    config.enableDirectForward = true;
    config.compactInstancePipelines = false;
    config.opaqueAlphaMaskPipelines = false;
    mgfx::Engine engine(context, swapchain, loop, config);
    auto cube = mgfx::vk::Mesh::makeCube(context);
    // On success or exception, finish submitted work before cube destruction.
    struct Drain {
        mgfx::Engine& engine;
        ~Drain() { try { engine.waitIdle(); } catch (...) {} }
    } drain{engine};

    const std::array<mgfx::math::vec3,5> colors{{
        {0.32f,0.35f,0.40f}, {0.07f,0.11f,0.17f}, {0.12f,0.15f,0.20f},
        {0.12f,0.75f,0.9f}, {0.75f,0.12f,0.07f}
    }};
    std::array<mgfx::MaterialHandle,5> materials;
    for (unsigned i = 0; i < colors.size(); ++i) {
        mgfx::pbr::Material material{};
        material.baseColorFactor = mgfx::math::vec4(colors[i],1);
        material.unlit = true; // Stable factor-only surfaces: no maps or lights.
        materials[i] = engine.materials()->createMaterial(material);
    }
    mgfx::Camera camera{
        .eye = {0,1.65f,5.5f}, .target = {0,1.65f,-8},
        .fovYRad = mgfx::math::radians(65.0f),
    };
    if (!capturePath.empty()) {
        const auto admission = loop.requestCaptureOutcome([&](const mgfx::vk::CaptureOutcome& outcome) {
            if (outcome.status != mgfx::vk::CaptureStatus::Completed) return;
            const auto& image = outcome.image;
            const bool bgra = image.format == VK_FORMAT_B8G8R8A8_UNORM || image.format == VK_FORMAT_B8G8R8A8_SRGB;
            if (!bgra && image.format != VK_FORMAT_R8G8B8A8_UNORM && image.format != VK_FORMAT_R8G8B8A8_SRGB) return;
            std::ofstream out(capturePath, std::ios::binary);
            out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
            for (std::size_t p = 0; p < std::size_t(image.width)*image.height; ++p) {
                const auto* rgba = image.pixels + p*4;
                const char rgb[]{char(rgba[bgra?2:0]), char(rgba[1]), char(rgba[bgra?0:2])};
                out.write(rgb,3);
            }
            out.close(); captured = bool(out);
        });
        if (admission != mgfx::vk::CaptureAdmission::Accepted)
            throw std::runtime_error("Capture request rejected");
    }

    unsigned submitted = 0;
    while (!context.shouldClose() && (!frameLimit || submitted < frameLimit)) {
        if (frameLimit && std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("Bounded render deadline exceeded");
        context.pollEvents();
        const auto outcome = engine.runFrame(camera, [&](mgfx::Drawable& draw) {
            for (const auto& box : mini_dojo::room)
                draw.draw(cube, materials[box.material], mini_dojo::transform(box));
        });
        if (mgfx::vk::frameOutcomeRequiresHostRecovery(outcome))
            throw std::runtime_error("Native surface/device recovery required; restart the viewer");
        if (mgfx::vk::frameOutcomeSubmitted(outcome)) ++submitted;
    }
    if (loop.finishCaptures() != VK_SUCCESS) throw std::runtime_error("GPU retirement failed");
    if (!capturePath.empty() && !captured) throw std::runtime_error("Requested capture did not complete");
    if (frameLimit && submitted < frameLimit) throw std::runtime_error("Window closed before frame limit");
    std::printf("[mini-dojo] submitted=%u boxes=%zu capture=%s\n", submitted,
                mini_dojo::room.size(), captured ? "written" : "not-requested");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "[mini-dojo] %s\n", error.what());
    return 1;
}
