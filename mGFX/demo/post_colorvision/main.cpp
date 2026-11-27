// Static, finite consumer for heuristic color-vision preview recipes.
#include "mgfx/Engine.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
struct Options {
    int mode = 1;
    mgfx::ColorVisionImplementation implementation = mgfx::ColorVisionImplementation::LinearRgbMatrix;
    bool visible = false;
    bool composedFxaa = false;
    float strength = 1.0f;
    float exposureEV = 0.0f;
    std::optional<float> autoExposureTarget;
    std::uint32_t frames = 120;
    std::uint32_t cycleEvery = 0; // zero keeps the static baseline mode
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
        if (arg != "--mode" && arg != "--implementation" && arg != "--strength" && arg != "--exposure-ev" && arg != "--auto-exposure-target" && arg != "--frames" && arg != "--seconds" && arg != "--cycle-every")
            throw std::invalid_argument("unknown option; use --help");
        if (++i >= argc) throw std::invalid_argument("missing option value");
        const std::string_view value = argv[i];
        if (arg == "--mode") {
            if (value == "off") result.mode = 0;
            else if (value == "protanopia") result.mode = 1;
            else if (value == "deuteranopia") result.mode = 2;
            else if (value == "tritanopia") result.mode = 3;
            else throw std::invalid_argument("mode must be off, protanopia, deuteranopia, or tritanopia");
        } else if (arg == "--implementation") {
            if (value == "linear") result.implementation = mgfx::ColorVisionImplementation::LinearRgbMatrix;
            else if (value == "display") result.implementation = mgfx::ColorVisionImplementation::DisplayRgbMatrix;
            else throw std::invalid_argument("implementation must be linear or display");
        } else if (arg == "--strength") {
            result.strength = number<float>(value);
            // This sample exposes the shader's bounded [0,1] amplitude. The
            // existing library packer accepts larger values, which saturate.
            if (!std::isfinite(result.strength) || result.strength < 0.0f || result.strength > 1.0f)
                throw std::invalid_argument("sample strength must be finite and in [0,1]");
        } else if (arg == "--exposure-ev") {
            const auto signedValue = value.starts_with('+') ? value.substr(1) : value;
            if (value.starts_with('+') && (signedValue.starts_with('+') || signedValue.starts_with('-')))
                throw std::invalid_argument("invalid numeric option value");
            result.exposureEV = number<float>(signedValue);
            if (!std::isfinite(result.exposureEV))
                throw std::invalid_argument("exposure-ev must be finite");
        } else if (arg == "--auto-exposure-target") {
            const float target = number<float>(value);
            if (!std::isfinite(target) || target < 0.0001f || target > 1.0f)
                throw std::invalid_argument("auto-exposure-target must be finite and in [0.0001,1]");
            result.autoExposureTarget = target;
        } else if (arg == "--cycle-every") {
            result.cycleEvery = number<std::uint32_t>(value);
            if (!result.cycleEvery) throw std::invalid_argument("cycle-every must be positive");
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
// Use successful submissions, so a skipped/retried frame keeps the same mode.
// This application sequence is independent of the renderer's presentation clock.
int previewMode(const Options& options, std::uint32_t submitted) {
    if (!options.cycleEvery) return options.mode;
    return (options.mode + static_cast<int>((submitted / options.cycleEvery) % 4U)) % 4;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: mgfx_demo_post_colorvision [--mode off|protanopia|deuteranopia|tritanopia]\n"
                  "       [--implementation linear|display] [--strength N] [--exposure-ev N]\n"
                  "       [--auto-exposure-target N]\n"
                  "       [--composed-fxaa] [--cycle-every N] [--frames N] [--seconds N] [--visible|--hidden]\n"
                  "Cycle off/protanopia/deuteranopia/tritanopia every N submissions, starting at --mode.\n"
                  "Heuristic comparison only; not a clinical simulation.\n"
                  "Exposure compensation is in stops, clamped to [-24, 24].\n"
                  "Auto-exposure target is scene-linear calibration in [0.0001, 1], not EV; providing it enables auto exposure.\n"
                  "Default: protanopia, linear, strength 1, exposure 0 EV, auto exposure off, hidden, 120 submissions with a 30-second bound.");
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
    cfg.quality.colorBlindnessEnabled = options.mode != 0 || options.cycleEvery != 0;
    cfg.quality.colorVisionImplementation = options.implementation;
    cfg.quality.antialiasingFXAA = options.composedFxaa;
    cfg.quality.composedImageFXAA = options.composedFxaa;
    cfg.quality.validateProductionPolicy(); // Refuse unavailable recipes before Context.
    cfg.postProcess.autoExposureEnabled = options.autoExposureTarget.has_value();
    if (options.autoExposureTarget)
        cfg.postProcess.autoExposureTargetLuminance = *options.autoExposureTarget;
    cfg.postProcess.tonemapCurve = pbr::TonemapCurve::Linear;
    cfg.postProcess.exposure = 1.0f;
    cfg.postProcess.exposureCompensationEV = options.exposureEV;
    cfg.postProcess.colorBlindnessType = options.mode;
    cfg.postProcess.colorBlindnessStrength = options.strength;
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
    info.title = "mGFX color-vision preview";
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
        int lastSubmittedMode = options.mode;
        const auto start = std::chrono::steady_clock::now();
        while (!context.shouldClose() && submitted < options.frames &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < options.seconds) {
            context.pollEvents();
            PostProcessFrameIntent intent{};
            const int requestedMode = previewMode(options, submitted);
            if (options.cycleEvery) intent.colorBlindnessType = requestedMode;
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
                lastSubmittedMode = requestedMode;
                ++submitted;
            }
        }
        engine.waitIdle();
        if (submitted != options.frames)
            throw std::runtime_error("run ended before requested submissions completed");
        const auto& actual = engine.config().quality;
        const char* const modes[] = {"off", "protanopia", "deuteranopia", "tritanopia"};
        const int baselineMode = engine.postProcessSettings().colorBlindnessType;
        if (baselineMode != options.mode)
            throw std::runtime_error("frame-local preview changed the baseline mode");
        const char* actualMode = actual.colorBlindnessEnabled ? modes[baselineMode] : "off";
        const char* actualImplementation = actual.colorVisionImplementation == ColorVisionImplementation::DisplayRgbMatrix
            ? "display" : "linear";
        std::printf("color-vision=%s implementation=%s strength=%.3f exposure-ev=%+.3f effective-ev=%+.3f auto-exposure=%s auto-exposure-target-linear=%.6g composed-fxaa=%s cycle-every=%u last-submitted-mode=%s submitted=%u\n",
                    actualMode, actualImplementation, static_cast<double>(options.strength),
                    static_cast<double>(engine.postProcessSettings().exposureCompensationEV),
                    static_cast<double>(std::clamp(engine.postProcessSettings().exposureCompensationEV, -24.0f, 24.0f)),
                    engine.postProcessSettings().autoExposureEnabled ? "on" : "off",
                    static_cast<double>(engine.postProcessSettings().autoExposureTargetLuminance),
                    options.composedFxaa ? "on" : "off", options.cycleEvery, modes[lastSubmittedMode], submitted);
        return 0;
    } catch (...) {
        engine.waitIdle();
        throw;
    }
} catch (const std::exception& error) {
    std::fprintf(stderr, "[post color vision] %s\n", error.what());
    return 1;
}
