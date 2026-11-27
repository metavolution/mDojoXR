// Static, finite consumer for the optional bleach-bypass post recipe.
#include "mgfx/Engine.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace {
enum class BleachMode { Off, Overlay, LumaChroma };

struct Options {
    BleachMode mode = BleachMode::Overlay;
    bool visible = false;
    bool composedFxaa = false;
    float strength = 1.0f;
    std::uint32_t frames = 120;
    double seconds = 30.0;
};

template <typename T>
T number(std::string_view text) {
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument("invalid numeric option value");
    return value;
}

Options parseOptions(int argc, char** argv) {
    Options result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--visible") { result.visible = true; continue; }
        if (arg == "--hidden") { result.visible = false; continue; }
        if (arg == "--composed-fxaa") { result.composedFxaa = true; continue; }
        if (arg != "--mode" && arg != "--strength" && arg != "--frames" && arg != "--seconds")
            throw std::invalid_argument("unknown option; use --help");
        if (++i >= argc) throw std::invalid_argument("missing option value");
        const std::string_view value = argv[i];
        if (arg == "--mode") {
            if (value == "off") result.mode = BleachMode::Off;
            else if (value == "on" || value == "a" || value == "overlay")
                result.mode = BleachMode::Overlay;
            else if (value == "b" || value == "luma-chroma")
                result.mode = BleachMode::LumaChroma;
            else throw std::invalid_argument("mode must be off, on, a, b, overlay, or luma-chroma");
        } else if (arg == "--strength") {
            result.strength = number<float>(value);
            // The sample compares ordinary strengths. The library retains its
            // existing finite, nonnegative extrapolation contract above one.
            if (!std::isfinite(result.strength) || result.strength < 0.0f || result.strength > 1.0f)
                throw std::invalid_argument("sample strength must be finite and in [0,1]");
        } else if (arg == "--frames") {
            result.frames = number<std::uint32_t>(value);
            if (!result.frames) throw std::invalid_argument("frames must be positive");
        } else {
            result.seconds = number<double>(value);
            if (!std::isfinite(result.seconds) || result.seconds <= 0.0 || result.seconds > 3600.0)
                throw std::invalid_argument("seconds must be finite and in (0,3600]");
        }
    }
    return result;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: mgfx_demo_post_bleach [--mode off|on|a|b|overlay|luma-chroma] [--strength N]\n"
                  "       [--composed-fxaa] [--frames N] [--seconds N] [--visible|--hidden]\n"
                  "Modes: off; A (on, a, overlay): experimental overlay;\n"
                  "       B (b, luma-chroma): luma/chroma contrast.\n"
                  "Default: A, strength 1, hidden, 120 submissions with a 30-second bound.");
        return 0;
    }
    const auto options = parseOptions(argc, argv);
    using namespace mgfx;
    Engine::Config cfg{};
    cfg.quality = RenderQuality::basic();
    cfg.quality.presentationPath = PresentationPath::HdrComposite;
    cfg.quality.compositeSamples = 1;
    cfg.quality.translucentEnabled = false;
    cfg.quality.textOverlayEnabled = false;
    cfg.quality.bleachBypassEnabled = options.mode != BleachMode::Off;
    cfg.quality.bleachBypassImplementation = options.mode == BleachMode::LumaChroma
        ? BleachBypassImplementation::LumaChromaContrast
        : BleachBypassImplementation::ExperimentalOverlay;
    cfg.quality.antialiasingFXAA = options.composedFxaa;
    cfg.quality.composedImageFXAA = options.composedFxaa;
    cfg.quality.validateProductionPolicy(); // Refuse unavailable recipes before Context.
    cfg.postProcess.autoExposureEnabled = false;
    cfg.postProcess.tonemapCurve = pbr::TonemapCurve::Linear;
    cfg.postProcess.exposure = 1.0f;
    cfg.postProcess.bleachBypassStrength = options.strength;
    cfg.desktopOutputLayout = PresentationOutputLayout::SingleView;
    cfg.compactInstancePipelines = false;
    cfg.opaqueAlphaMaskPipelines = false;
    cfg.backgroundSkyEnabled = false;
    cfg.maxCullingDrawsPerFrame = 0;
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    vk::Context::CreateInfo info{};
    info.title = "mGFX bleach bypass";
    info.width = 960;
    info.height = 720;
    info.windowVisible = options.visible;
    info.desktopFullscreenWindowed = false;
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    info.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context context(info);
    vk::Swapchain swapchain(context);
    vk::FrameLoop loop(context, swapchain);
    Engine engine(context, swapchain, loop, cfg);
    vk::Mesh cube = vk::Mesh::makeCube(context);
    const std::array<math::vec4, 9> colors{
        math::vec4(0.0f, 0.0f, 0.0f, 1.0f), math::vec4(0.25f, 0.25f, 0.25f, 1.0f),
        math::vec4(0.5f, 0.5f, 0.5f, 1.0f), math::vec4(0.75f, 0.75f, 0.75f, 1.0f),
        math::vec4(1.0f), math::vec4(1.0f, 0.0f, 0.0f, 1.0f),
        math::vec4(0.0f, 1.0f, 0.0f, 1.0f), math::vec4(0.0f, 0.0f, 1.0f, 1.0f),
        math::vec4(0.9f, 0.5f, 0.1f, 1.0f)};
    std::array<MaterialHandle, colors.size()> materials{};
    for (std::size_t i = 0; i < colors.size(); ++i) {
        pbr::Material material{};
        material.baseColorFactor = colors[i];
        materials[i] = engine.materials()->createMaterial(material);
    }
    const Camera camera{.eye = math::vec3(0.0f, 0.0f, 7.0f),
                        .target = math::vec3(0.0f), .fovYRad = math::radians(45.0f)};
    std::uint32_t submitted = 0;
    const auto start = std::chrono::steady_clock::now();
    try {
        while (!context.shouldClose() && submitted < options.frames &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < options.seconds) {
            context.pollEvents();
            const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
                for (std::size_t i = 0; i < materials.size(); ++i) {
                    const float x = (static_cast<float>(i % 3) - 1.0f) * 1.5f;
                    const float y = (1.0f - static_cast<float>(i / 3)) * 1.5f;
                    draw.draw(cube, materials[i], glm::translate(math::mat4(1.0f), math::vec3(x, y, 0.0f)),
                              math::vec4(1.0f), pbr::RenderMode::Unlit);
                }
            });
            if (vk::frameOutcomeRequiresHostRecovery(outcome))
                throw std::runtime_error("presentation requires host recovery");
            if (vk::frameOutcomeSubmitted(outcome)) ++submitted;
        }
    } catch (...) {
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    if (submitted != options.frames)
        throw std::runtime_error("run ended before requested submissions completed");
    const char* modeName = options.mode == BleachMode::Off ? "off"
        : options.mode == BleachMode::Overlay ? "A (experimental overlay)"
                                              : "B (luma/chroma contrast)";
    std::printf("bleach=%s strength=%.3f composed-fxaa=%s submitted=%u\n",
                modeName, static_cast<double>(options.strength),
                options.composedFxaa ? "on" : "off", submitted);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "[post bleach] %s\n", error.what());
    return 1;
}
