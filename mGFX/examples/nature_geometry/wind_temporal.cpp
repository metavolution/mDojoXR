#include "Recipe.h"
#include "mgfx/Engine.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
template<class T> bool number(std::string_view s, T& value) {
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && end == s.data() + s.size();
}

bool writePpm(const std::string& path, const mgfx::vk::CaptureResult& image) {
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool rgba = image.format == VK_FORMAT_R8G8B8A8_SRGB || image.format == VK_FORMAT_R8G8B8A8_UNORM;
    if (!image.pixels || (!bgra && !rgba)) return false;
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
    for (std::size_t i = 0, n = std::size_t(image.width) * image.height; i < n; ++i) {
        const auto* p = image.pixels + 4 * i;
        const char rgb[3]{char(p[bgra ? 2 : 0]), char(p[1]), char(p[bgra ? 0 : 2])};
        out.write(rgb, 3);
    }
    out.close();
    return bool(out);
}
}

int main(int argc, char** argv) try {
    nature_example::Recipe recipe;
    double seconds = 0, captureAt = 5;
    std::string capture;
    bool spatial = true, pausedWind = false, gusts = true, hidden = false;
    bool layoutSelected = false;
    auto layout = mgfx::TemporalDepthHistoryMode::PackedMotion;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::cout << "nature_wind_temporal [--seed N] [--variant 0..2] [--seconds N] "
                         "[--capture FILE.ppm --capture-at N]\n"
                         "[--spatial | --temporal [--layout packed|separate]] "
                         "[--pause-wind] [--no-gust] [--hidden]\n"
                         "Defaults to spatial wind; temporal wind defaults to packed depth history.\n"
                         "Arrows orbit, space captures, Escape exits.\n";
            return 0;
        }
        if (arg == "--spatial") { spatial = true; continue; }
        if (arg == "--temporal") { spatial = false; continue; }
        if (arg == "--pause-wind") { pausedWind = true; continue; }
        if (arg == "--no-gust") { gusts = false; continue; }
        if (arg == "--hidden") { hidden = true; continue; }
        if (++i >= argc) throw std::runtime_error("missing option value");
        const std::string_view value(argv[i]);
        if (arg == "--seed" && number(value, recipe.seed)) continue;
        if (arg == "--variant" && number(value, recipe.variant) && recipe.variant >= 0 && recipe.variant <= 2) continue;
        if (arg == "--seconds" && number(value, seconds) && std::isfinite(seconds) && seconds > 0) continue;
        if (arg == "--capture-at" && number(value, captureAt) && std::isfinite(captureAt) && captureAt >= 0) continue;
        if (arg == "--capture" && !value.empty()) { capture = value; continue; }
        if (arg == "--layout") {
            if (layoutSelected) throw std::runtime_error("duplicate layout");
            layoutSelected = true;
            if (value == "packed") layout = mgfx::TemporalDepthHistoryMode::PackedMotion;
            else if (value == "separate") layout = mgfx::TemporalDepthHistoryMode::SeparateExpectedDepth;
            else throw std::runtime_error("layout must be packed or separate");
            continue;
        }
        throw std::runtime_error("invalid option or value: " + std::string(arg));
    }
    if (!capture.empty() && seconds > 0 && captureAt >= seconds)
        throw std::runtime_error("capture time must precede shutdown");
    if (spatial && layoutSelected)
        throw std::runtime_error("--layout requires --temporal");
    if (!spatial && !mgfx::temporalDepthHistoryBuilt())
        throw std::runtime_error("--temporal requires MGFX_ENABLE_DEPTH_TAA=ON");
#if defined(MGFX_ENABLE_IMPLICIT_GBUFFER) && MGFX_ENABLE_IMPLICIT_GBUFFER
    if (!spatial)
        throw std::runtime_error("--temporal requires MGFX_ENABLE_IMPLICIT_GBUFFER=OFF");
#endif

    using namespace mgfx;
    const auto source = epi_sculpt::forest_opus::buildGrassTuftMesh(recipe.seed, recipe.variant);
    std::vector<vk::Vertex> vertices;
    vertices.reserve(source.vertices.size());
    for (const auto& v : source.vertices) {
        vk::Vertex d{};
        d.position = {v.p.x, v.p.y, v.p.z};
        d.normal = {v.n.x, v.n.y, v.n.z};
        d.uv = {v.uv.x, v.uv.y};
        d.color = {v.c.x, v.c.y, v.c.z, v.alpha};
        const auto ref = std::fabs(v.n.y) < 0.9f ? epi_sculpt::forest_opus::V3{0, 1, 0} : epi_sculpt::forest_opus::V3{1, 0, 0};
        const auto t = epi_sculpt::forest_opus::normalize(epi_sculpt::forest_opus::cross(ref, v.n), {1, 0, 0});
        d.tangent = {t.x, t.y, t.z, 1};
        vertices.push_back(d);
    }
    auto indices = source.indices;
    // mGFX raster winding is opposite the source's outward-normal convention.
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);

    vk::Context ctx(vk::Context::CreateInfo{
        .title = "mGFX nature wind",
#ifdef MGFX_NATURE_SHADER_DIR
        .shaderBinaryDirectory = MGFX_NATURE_SHADER_DIR,
#endif
        .windowVisible = !hidden,
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    Engine::Config config{};
    config.quality = RenderQuality::high();
    config.quality.antialiasingTAA = !spatial;
    config.temporalWindPilot = !spatial;
    if (!spatial) {
        config.temporalDepthHistoryMode = layout;
        config.quality.presentationPath = PresentationPath::HdrComposite;
        config.quality.compositeSamples = 1;
        config.quality.translucentEnabled = false;
        config.compactInstancePipelines = false;
        config.opaqueAlphaMaskPipelines = false;
        config.digitalPanels = false;
    }
    config.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(ctx, swap, loop, config);
    auto mesh = std::make_shared<vk::Mesh>(ctx, vertices, indices);
    pbr::Material material{};
    material.baseColorFactor = math::vec4(1.0f);
    material.metallic = 0.0f;
    material.roughness = 0.85f;
    const auto materialHandle = engine.materials()->createMaterial(material);
    pbr::Atmosphere atmosphere{};
    atmosphere.horizonTint = {0.7f, 0.75f, 0.8f};
    atmosphere.zenithTint = {0.2f, 0.35f, 0.55f};
    atmosphere.worldRadiance = 0.7f;
    engine.setAtmosphere(atmosphere);
    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = {0.4f, -1.0f, -0.5f};
    lights.slots[0].color = {1.0f, 0.95f, 0.85f};
    lights.slots[0].radiance = 4.0f;
    engine.setLights(lights);

    PostProcessFrameIntent post{};
    if (!spatial) post.temporalSampling = TemporalSampling::Jittered;
    const auto start = std::chrono::steady_clock::now();
    auto previous = start;
    float yaw = 0.6f, elevation = 0.35f;
    bool spaceWasDown = false, requested = false, captureFailed = false;
    auto* window = ctx.window().glfw();
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - start).count();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - previous).count());
        previous = now;
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) break;
        yaw += dt * (float(glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS) - float(glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS));
        elevation = std::clamp(elevation + dt * (float(glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS) - float(glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS)), -1.1f, 1.1f);
        const bool space = glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS;
        const bool automatic = !capture.empty() && !requested && elapsed >= captureAt;
        if ((space && !spaceWasDown) || automatic) {
            const auto path = capture.empty() ? std::string("nature-capture.ppm") : capture;
            const auto admission = loop.requestCaptureOutcome([&, path, elapsed](const vk::CaptureOutcome& outcome) {
                if (outcome.status != vk::CaptureStatus::Completed || !writePpm(path, outcome.image)) {
                    std::cerr << "capture failed: " << path << '\n'; captureFailed = true; return;
                }
                std::cout << "capture requested at " << elapsed << " s; submission " << outcome.submissionSerial << " -> " << path << '\n';
            });
            if (automatic && admission == vk::CaptureAdmission::Accepted) requested = true;
        }
        spaceWasDown = space;
        Camera camera{.eye = math::vec3(1.8f * std::cos(elevation) * std::sin(yaw), 0.3f + 1.8f * std::sin(elevation), 1.8f * std::cos(elevation) * std::cos(yaw)),
                      .target = math::vec3(0, 0.3f, 0), .fovYRad = math::radians(45.0f)};
        DeformationFrameIntent wind{};
        wind.phaseSeconds = pausedWind ? 0.0f : float(elapsed);
        wind.windVelocity = math::vec3(0.8f, 0.0f, 0.3f);
        wind.gustStrength = gusts ? 1.0f : 0.0f;
        // This camera moves continuously; a host camera/scene cut must increment it.
        wind.temporalViewEpoch = 1;
        engine.runFrame(camera, [&](Drawable& draw) {
            if (!draw.tryDrawMesh(mesh, materialHandle, math::mat4(1.0f), math::vec4(1.0f),
                                  pbr::RenderMode::Full,
                                  pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust,
                                  true, false, math::vec4(0.0f), TemporalObjectId{1, 1}))
                throw std::runtime_error("pilot mesh admission failed");
        }, post, wind);
        static std::uint32_t previousRejection = ~0u;
        static bool previousViewValid = false;
        const auto rejection = engine.lastTemporalHistoryAdmission().rejectionMask;
        const bool viewValid = engine.lastTemporalViewPredecessorValid();
        if (rejection != previousRejection || viewValid != previousViewValid) {
            std::cout << "temporal recording admission mask=" << rejection
                      << " view-predecessor=" << viewValid << '\n';
            previousRejection = rejection;
            previousViewValid = viewValid;
        }
        if (seconds > 0 && elapsed >= seconds) break;
    }
    if (loop.finishCaptures() != VK_SUCCESS) throw std::runtime_error("capture retirement failed");
    engine.waitIdle();
    if ((!capture.empty() && !requested) || captureFailed) return 1;
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "nature wind pilot: %s\n", e.what());
    return 1;
}
