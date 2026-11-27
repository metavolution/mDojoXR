// A finite swatch study of linear-RGB and display-RGB photographic negatives.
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
enum class Mode { Off, Linear, Display };
struct Options {
    Mode mode = Mode::Linear;
    float strength = 1.0f;
    bool visible = false;
    bool composedFxaa = false;
    std::uint32_t frames = 120;
    double seconds = 30.0;
    std::uint32_t fadeFrames = 0; // zero keeps the static baseline strength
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
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--visible") { options.visible = true; continue; }
        if (argument == "--hidden") { options.visible = false; continue; }
        if (argument == "--composed-fxaa") { options.composedFxaa = true; continue; }
        if (argument != "--mode" && argument != "--strength" &&
            argument != "--frames" && argument != "--seconds" && argument != "--fade-frames")
            throw std::invalid_argument("unknown option; use --help");
        if (++i >= argc) throw std::invalid_argument("missing option value");
        const std::string_view value = argv[i];
        if (argument == "--mode") {
            if (value == "off") options.mode = Mode::Off;
            else if (value == "linear") options.mode = Mode::Linear;
            else if (value == "display") options.mode = Mode::Display;
            else throw std::invalid_argument("mode must be off, linear, or display");
        } else if (argument == "--strength") {
            options.strength = number<float>(value);
            if (!std::isfinite(options.strength) || options.strength < 0.0f || options.strength > 1.0f)
                throw std::invalid_argument("strength must be finite and in [0,1]");
        } else if (argument == "--frames") {
            options.frames = number<std::uint32_t>(value);
            if (!options.frames) throw std::invalid_argument("frames must be positive");
        } else if (argument == "--fade-frames") {
            options.fadeFrames = number<std::uint32_t>(value);
            if (!options.fadeFrames) throw std::invalid_argument("fade-frames must be positive");
        } else {
            options.seconds = number<double>(value);
            if (!std::isfinite(options.seconds) || options.seconds <= 0.0 || options.seconds > 3600.0)
                throw std::invalid_argument("seconds must be finite and in (0,3600]");
        }
    }
    return options;
}

// Application sequencing follows accepted submissions, so a skipped/retried
// frame requests the same strength. Widen before doubling the ramp length.
float previewStrength(const Options& options, std::uint32_t submitted) {
    if (options.mode == Mode::Off) return 0.0f;
    if (!options.fadeFrames) return options.strength;
    const std::uint64_t ramp = options.fadeFrames;
    const std::uint64_t phase = std::uint64_t{submitted} % (2U * ramp);
    const std::uint64_t distance = phase <= ramp ? phase : 2U * ramp - phase;
    return options.strength * static_cast<float>(static_cast<double>(distance) /
                                                  static_cast<double>(ramp));
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: mgfx_demo_post_negative [--mode off|linear|display] [--strength N]\n"
                  "       [--composed-fxaa] [--fade-frames N] [--frames N] [--seconds N] [--visible|--hidden]\n"
                  "Compare linear-RGB inversion with an sRGB-space negative.\n"
                  "Fade zero to --strength and back, with N submissions per ramp; off stays off.\n"
                  "Default: linear, strength 1, hidden, 120 submissions with a 30-second bound.");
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
    cfg.quality.colorInvertEnabled = options.mode != Mode::Off;
    cfg.quality.colorInvertImplementation = options.mode == Mode::Display
        ? ColorInvertImplementation::DisplayRgb : ColorInvertImplementation::LinearRgb;
    cfg.quality.antialiasingFXAA = options.composedFxaa;
    cfg.quality.composedImageFXAA = options.composedFxaa;
    cfg.quality.validateProductionPolicy(); // Refuse missing modules before Context.
    cfg.postProcess.tonemapCurve = pbr::TonemapCurve::Linear;
    cfg.postProcess.exposure = 1.0f;
    cfg.postProcess.autoExposureEnabled = false;
    cfg.postProcess.colorInvertStrength = options.strength;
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
    info.title = "mGFX photographic negative study";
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
    try {
        const std::array<math::vec4, 9> colors{
            math::vec4(0.0f, 0.0f, 0.0f, 1.0f), math::vec4(0.18f, 0.18f, 0.18f, 1.0f),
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
        float lastSubmittedStrength = previewStrength(options, 0);
        const auto start = std::chrono::steady_clock::now();
        while (!context.shouldClose() && submitted < options.frames &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < options.seconds) {
            context.pollEvents();
            const float requestedStrength = previewStrength(options, submitted);
            PostProcessFrameIntent intent{};
            if (options.fadeFrames) intent.colorInvertStrength = requestedStrength;
            const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
                for (std::size_t i = 0; i < materials.size(); ++i) {
                    const float x = (static_cast<float>(i % 3) - 1.0f) * 1.5f;
                    const float y = (1.0f - static_cast<float>(i / 3)) * 1.5f;
                    draw.draw(cube, materials[i], glm::translate(math::mat4(1.0f), math::vec3(x, y, 0.0f)),
                              math::vec4(1.0f), pbr::RenderMode::Unlit);
                }
            }, intent);
            if (vk::frameOutcomeRequiresHostRecovery(outcome))
                throw std::runtime_error("presentation requires host recovery");
            if (vk::frameOutcomeSubmitted(outcome)) {
                lastSubmittedStrength = requestedStrength;
                ++submitted;
            }
        }
        engine.waitIdle();
        if (submitted != options.frames)
            throw std::runtime_error("run ended before requested submissions completed");
        if (engine.postProcessSettings().colorInvertStrength != options.strength)
            throw std::runtime_error("frame-local negative changed the configured baseline strength");
        const auto& quality = engine.config().quality;
        const char* mode = !quality.colorInvertEnabled ? "off"
            : quality.colorInvertImplementation == ColorInvertImplementation::DisplayRgb ? "display" : "linear";
        std::printf("negative=%s strength=%.3f composed-fxaa=%s fade-frames=%u last-submitted-strength=%.3f submitted=%u\n", mode,
                    static_cast<double>(engine.postProcessSettings().colorInvertStrength),
                    options.composedFxaa ? "on" : "off", options.fadeFrames,
                    static_cast<double>(lastSubmittedStrength), submitted);
        return 0;
    } catch (...) {
        engine.waitIdle();
        throw;
    }
} catch (const std::exception& error) {
    std::fprintf(stderr, "[post negative] %s\n", error.what());
    return 1;
}
