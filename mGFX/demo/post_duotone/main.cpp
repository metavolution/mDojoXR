// A bounded, static consumer for the two construction-owned duotone recipes.
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/ShaderSourceRequirements.h"
#include "ShaderProfile.h"

namespace {

struct Options {
    std::string_view implementation = "smoothstep";
    bool hidden = false;
    bool composedFxaa = false;
    double seconds = 5.0;
    std::uint64_t frames = 0; // zero means no frame limit
    float strength = 1.0f;
    std::string shaderArtifactsPath;
    std::string shaderRoot;
};

void usage(const char* program) {
    std::printf("Usage: %s [--implementation smoothstep|linear|off] [--hidden]\n"
                "       [--seconds N] [--frames N] [--strength N] [--composed-fxaa]\n"
                "       [--shader-artifacts PATH] [--shader-root PATH]\n"
                "       --shader-root contains shaders/ and include/\n"
                "       [--help]\n", program);
}

template <typename T>
T number(std::string_view text, const char* option) {
    T result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw std::invalid_argument(std::string("invalid value for ") + option);
    return result;
}

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto value = [&]() -> std::string_view {
            if (++i >= argc) throw std::invalid_argument(std::string("missing value for ") + std::string(arg));
            return argv[i];
        };
        if (arg == "--implementation") {
            options.implementation = value();
            if (options.implementation != "smoothstep" && options.implementation != "linear" &&
                options.implementation != "off")
                throw std::invalid_argument("--implementation must be smoothstep, linear, or off");
        } else if (arg == "--hidden") {
            options.hidden = true;
        } else if (arg == "--composed-fxaa") {
            options.composedFxaa = true;
        } else if (arg == "--shader-artifacts") {
            options.shaderArtifactsPath = value();
            if (options.shaderArtifactsPath.empty())
                throw std::invalid_argument("--shader-artifacts requires a nonempty path");
        } else if (arg == "--shader-root") {
            options.shaderRoot = value();
            if (options.shaderRoot.empty())
                throw std::invalid_argument("--shader-root requires a nonempty path");
        } else if (arg == "--seconds") {
            options.seconds = number<double>(value(), "--seconds");
            if (!std::isfinite(options.seconds) || options.seconds <= 0.0)
                throw std::invalid_argument("--seconds must be finite and positive");
        } else if (arg == "--frames") {
            options.frames = number<std::uint64_t>(value(), "--frames");
            if (options.frames == 0) throw std::invalid_argument("--frames must be positive");
        } else if (arg == "--strength") {
            const double strength = number<double>(value(), "--strength");
            if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0)
                throw std::invalid_argument("--strength must be finite and in [0, 1]");
            options.strength = static_cast<float>(strength);
        } else {
            throw std::invalid_argument(std::string("unknown option: ") + std::string(arg));
        }
    }
    return options;
}

// The receipt covers this program's fixed scene and construction policy, not
// arbitrary later Engine use. Refuse a changed effective graph before export.
void validateFrozenProfile(const mgfx::Engine& engine, const Options& options,
                           const mgfx::Engine::Config& requested) {
    const auto& cfg = engine.config();
    const auto& q = cfg.quality;
    const auto& route = engine.presentationPathPlan();
    if (route.path != mgfx::PresentationPath::HdrComposite || route.samples != 1 ||
        route.compositeRenderMode != mgfx::CompositeRenderMode::Uniform ||
        route.fxaa != options.composedFxaa || route.taa ||
        cfg.desktopOutputLayout != mgfx::PresentationOutputLayout::SingleView ||
        cfg.sceneRenderScale != 1.0f || cfg.enableDirectForward ||
        cfg.maxCullingDrawsPerFrame != 0 || cfg.compactInstancePipelines ||
        cfg.opaqueAlphaMaskPipelines || cfg.meshRecipes.enabled ||
        cfg.meshRecipes.selectOpaqueSolidRecipes || cfg.meshRecipes.selectOpaqueAlphaMaskRecipes ||
        cfg.digitalPanels || cfg.inlineUnlitMaterials || cfg.analyticUnlitGuides ||
        cfg.texturedUnlitMaterials || cfg.backgroundSkyEnabled || cfg.temporalWindPilot ||
        cfg.temporalInstancesEnabled ||
        q.tier != mgfx::QualityTier::Basic || q.shadowsEnabled || q.shadowAtlasEnabled ||
        q.bloomEnabled || q.translucentEnabled || !q.tonemapEnabled || q.atmosphereIBLEnabled ||
        q.envIBLEnabled || q.textOverlayEnabled || q.vignetteEnabled || q.ambientOcclusionEnabled ||
        q.screenSpaceReflectionsEnabled || q.volumetricLightingEnabled ||
        q.clusteredVolumetricFogEnabled || q.refractionEnabled || q.antialiasingTAA ||
        q.variableRateShadingEnabled || q.motionBlurEnabled ||
        q.composedImageFXAA != options.composedFxaa ||
        q.duotoneImplementation != requested.quality.duotoneImplementation ||
        cfg.postProcess.autoExposureEnabled ||
        cfg.postProcess.tonemapCurve != mgfx::pbr::TonemapCurve::Linear ||
        cfg.postProcess.exposure != 1.0f || cfg.postProcess.duotoneStrength != options.strength ||
        !cfg.validateShaderContract || !cfg.shaderSourceDir) {
        throw std::runtime_error("resolved renderer does not match post-duotone-v1 profile");
    }
    for (const auto& effect : mgfx::kPostEffectCatalog) {
        if (q.*(effect.enabledFlag) != requested.quality.*(effect.enabledFlag))
            throw std::runtime_error("resolved post effects do not match post-duotone-v1 profile");
    }
}

const char* ownerStateName(mgfx::ShaderArtifactState state) {
    switch (state) {
        case mgfx::ShaderArtifactState::Committed: return "committed";
        case mgfx::ShaderArtifactState::ShaderFree: return "shader-free";
        case mgfx::ShaderArtifactState::Absent: return "absent";
        case mgfx::ShaderArtifactState::Unreported: return "unreported";
    }
    throw std::runtime_error("unknown shader artifact owner state");
}

void exportFrozenProfile(const mgfx::Engine& engine, const mgfx::vk::Swapchain& swap,
                         const mgfx::Engine::Config& requested, const Options& options,
                         const mgfx::demo::PostDuotoneShaderProfile& profile) {
#ifndef MGFX_DEMO_IMPLICIT_GBUFFER
    throw std::runtime_error("post-duotone-v1 export requires a known implicit G-buffer build policy");
#endif
    validateFrozenProfile(engine, options, requested);
    const auto report = engine.shaderArtifactReport();
    if (report.owners.empty() || !report.complete())
        throw std::runtime_error("post-duotone-v1 has an unreported shader owner");
    const auto artifacts = report.requirements();
    profile.requireMatches(artifacts);
    const auto& sourceReport = engine.shaderContractReport();
    if (!sourceReport || !sourceReport->failures.empty())
        throw std::runtime_error("post-duotone-v1 requires successful startup shader contract inspection");

    const auto sourceRequirements = mgfx::shaderSourceRequirements(*sourceReport);
    const auto& present = sourceRequirements.present;
    const auto& absent = sourceRequirements.absent;
    const std::string sourcesPath = options.shaderArtifactsPath + ".sources";
    const std::string probesPath = options.shaderArtifactsPath + ".probes";
    std::ofstream binary(options.shaderArtifactsPath, std::ios::binary | std::ios::trunc);
    std::ofstream sources(sourcesPath, std::ios::binary | std::ios::trunc);
    std::ofstream probes(probesPath, std::ios::binary | std::ios::trunc);
    if (!binary || !sources || !probes)
        throw std::runtime_error("could not open post-duotone-v1 receipt files");
    binary << "# Profile: post-duotone-v1 (fixed consumer, current successful owners)\n"
           << "# Duotone implementation: " << options.implementation << '\n'
           << "# Composed FXAA: " << (options.composedFxaa ? "on" : "off") << '\n'
#ifdef MGFX_DEMO_IMPLICIT_GBUFFER
           << "# Implicit G-buffer build: " << (MGFX_DEMO_IMPLICIT_GBUFFER ? "on" : "off") << '\n'
#else
           << "# Implicit G-buffer build: unknown (non-CMake consumer)\n"
#endif
           << "# Native pipeline slots: " << artifacts.pipelineCount << '\n'
           << "# Presentation: HDR composite, single view, " << engine.presentationPathPlan().samples << " sample\n"
           << "# Startup color/depth formats: " << static_cast<int>(swap.colorFormat()) << '/'
           << static_cast<int>(swap.depthFormat()) << '\n'
           << "# Policy: fixed swatches; resize/format rebuild allowed; new lazy feature demand excluded\n";
    for (const auto& owner : report.owners)
        binary << "# Owner: " << owner.name << ' ' << ownerStateName(owner.state)
               << " slots=" << owner.artifacts.pipelineCount << '\n';
    for (const auto& path : artifacts.paths) binary << path << '\n';
    sources << "# post-duotone-v1: present shader-contract source/probe paths, relative to their named roots\n";
    for (const auto& path : present) sources << path << '\n';
    probes << "# post-duotone-v1: shader-contract path presence observations\n";
    for (const auto& path : present) probes << "present " << path << '\n';
    for (const auto& path : absent) probes << "absent " << path << '\n';
    binary.close(); sources.close(); probes.close();
    if (!binary || !sources || !probes)
        throw std::runtime_error("could not write post-duotone-v1 receipt files");
}

} // namespace

int main(int argc, char** argv) try {
    // Help is available even without a display, Vulkan device, or shader bundle.
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--help") {
            usage(argv[0]);
            return 0;
        }
    }
    const Options options = parseOptions(argc, argv);
    const std::string stagedShaderDir = options.shaderRoot.empty() ? std::string{} :
        (std::filesystem::path(options.shaderRoot) / "shaders").string();

    const mgfx::demo::PostDuotoneShaderProfile profile{
        options.implementation, options.composedFxaa,
#ifdef MGFX_DEMO_IMPLICIT_GBUFFER
        MGFX_DEMO_IMPLICIT_GBUFFER != 0
#else
        false
#endif
    };
    mgfx::Engine::Config cfg{};
    cfg.quality = profile.quality();
    cfg.postProcess.autoExposureEnabled = false;
    cfg.postProcess.tonemapCurve = mgfx::pbr::TonemapCurve::Linear;
    cfg.postProcess.exposure = 1.0f;
    cfg.postProcess.duotoneStrength = options.strength;
    cfg.desktopOutputLayout = mgfx::PresentationOutputLayout::SingleView;
    cfg.compactInstancePipelines = false;
    cfg.opaqueAlphaMaskPipelines = false;
    // Nine static swatches do not need GPU culling or its HZB generation.
    cfg.maxCullingDrawsPerFrame = 0;
    cfg.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    if (!stagedShaderDir.empty()) cfg.shaderSourceDir = stagedShaderDir.c_str();

    mgfx::vk::Context::CreateInfo contextInfo{};
    contextInfo.width = 1280;
    contextInfo.height = 720;
    contextInfo.title = "mGFX - duotone comparison";
    contextInfo.desktopFullscreenWindowed = false;
    contextInfo.windowVisible = !options.hidden && options.shaderArtifactsPath.empty();
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    if (!stagedShaderDir.empty()) contextInfo.shaderBinaryDirectory = stagedShaderDir;
    mgfx::vk::Context ctx(contextInfo);
    mgfx::vk::Swapchain swap(ctx);
    mgfx::vk::FrameLoop loop(ctx, swap);
    mgfx::Engine engine(ctx, swap, loop, cfg);
    if (!options.shaderArtifactsPath.empty()) {
        exportFrozenProfile(engine, swap, cfg, options, profile);
        engine.waitIdle();
        return 0;
    }
    const auto& route = engine.presentationPathPlan();
    std::printf("duotone requested=%.*s strength=%.3f; resolved presentation=%s fxaa=%s\n",
                static_cast<int>(options.implementation.size()), options.implementation.data(),
                static_cast<double>(options.strength), mgfx::presentationPathName(route.path),
                route.fxaa ? "on" : "off");

    // Nine opaque unlit gray swatches expose the two gradient responses.
    mgfx::vk::Mesh cube = mgfx::vk::Mesh::makeCube(engine.context());
    std::array<mgfx::MaterialHandle, 9> materials{};
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const float luminance = static_cast<float>(i) / static_cast<float>(materials.size() - 1);
        mgfx::pbr::Material material{};
        material.baseColorFactor = mgfx::math::vec4(luminance, luminance, luminance, 1.0f);
        materials[i] = engine.materials()->createMaterial(material);
    }
    const mgfx::Camera camera{
        .eye = mgfx::math::vec3(0.0f, 0.0f, 12.0f),
        .target = mgfx::math::vec3(0.0f),
        .fovYRad = mgfx::math::radians(45.0f),
    };

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    std::uint64_t submitted = 0;
    while (!ctx.shouldClose() &&
           std::chrono::duration<double>(Clock::now() - start).count() < options.seconds &&
           (options.frames == 0 || submitted < options.frames)) {
        ctx.pollEvents();
        const auto outcome = engine.runFrame(camera, [&](mgfx::Drawable& draw) {
            for (std::size_t i = 0; i < materials.size(); ++i) {
                const float x = (static_cast<float>(i) - 4.0f) * 1.25f;
                auto model = glm::translate(mgfx::math::mat4(1.0f), mgfx::math::vec3(x, 0.0f, 0.0f));
                draw.draw(cube, materials[i], model, mgfx::math::vec4(1.0f), mgfx::pbr::RenderMode::Unlit);
            }
        });
        if (mgfx::vk::frameOutcomeRequiresHostRecovery(outcome))
            throw std::runtime_error("presentation requires host recovery");
        if (mgfx::vk::frameOutcomeSubmitted(outcome)) ++submitted;
    }
    engine.waitIdle();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "[post duotone demo] %s\n", e.what());
    return 1;
}
