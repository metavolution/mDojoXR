#include "Recipe.h"
#include "RayShadowLab.h"
#include "mgfx/Engine.h"
#include "mgfx/vk/Common.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
template<class T> bool number(std::string_view s, T& v) {
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
    return error == std::errc{} && end == s.data() + s.size();
}
bool writePpm(const std::string& path, const mgfx::vk::CaptureResult& image) {
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool rgba = image.format == VK_FORMAT_R8G8B8A8_SRGB || image.format == VK_FORMAT_R8G8B8A8_UNORM;
    if (!image.pixels || (!bgra && !rgba)) return false;
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
    for (std::size_t i = 0, n = std::size_t(image.width)*image.height; i < n; ++i) {
        const auto* p = image.pixels + 4*i;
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
    bool noShadow = false, requireRay = false;
    std::string capture;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::cout << "nature_ray_shadow [--seed N] [--variant 0..2] [--no-shadow|--require-ray] "
                         "[--seconds N] [--capture FILE.ppm --capture-at N]\n"
                         "Arrows orbit; Space captures; Escape exits. Static opaque receiver grid; "
                         "one-shot CPU readback, no alpha/dynamic content or realtime ray rendering. "
                         "Unavailable/refused rays use a no-shadow control unless --require-ray.\n";
            return 0;
        }
        if (arg == "--no-shadow") { noShadow = true; continue; }
        if (arg == "--require-ray") { requireRay = true; continue; }
        if (++i >= argc) throw std::runtime_error("missing option value");
        const std::string_view value(argv[i]);
        if (arg == "--seed" && number(value, recipe.seed)) continue;
        if (arg == "--variant" && number(value, recipe.variant) && recipe.variant >= 0 && recipe.variant <= 2) continue;
        if (arg == "--seconds" && number(value, seconds) && std::isfinite(seconds) && seconds > 0) continue;
        if (arg == "--capture-at" && number(value, captureAt) && std::isfinite(captureAt) && captureAt >= 0) continue;
        if (arg == "--capture" && !value.empty()) { capture = value; continue; }
        throw std::runtime_error("invalid option: " + std::string(arg));
    }
    if (noShadow && requireRay) throw std::runtime_error("--no-shadow conflicts with --require-ray");
    if (!capture.empty() && seconds > 0 && captureAt >= seconds)
        throw std::runtime_error("capture time must precede shutdown");

    using namespace mgfx;
    const auto source = nature_example::build(recipe);
    const std::uint64_t geometryRevision = (std::uint64_t(recipe.seed) << 32) |
                                           (std::uint64_t(recipe.variant) + 1U);
    std::vector<nature_ray_lab::Position> positions;
    std::vector<vk::Vertex> vertices;
    positions.reserve(source.vertices.size()); vertices.reserve(source.vertices.size());
    for (const auto& v : source.vertices) {
        positions.push_back({v.p.x, v.p.y, v.p.z});
        vk::Vertex d{};
        d.position = {v.p.x, v.p.y, v.p.z}; d.normal = {v.n.x, v.n.y, v.n.z};
        d.uv = {v.uv.x, v.uv.y}; d.color = {v.c.x, v.c.y, v.c.z, v.alpha};
        vertices.push_back(d);
    }
    // Only winding changes for the raster API; the ray build sees the same
    // unoriented triangles, source positions and identity model.
    auto rasterIndices = source.indices;
    for (std::size_t i = 0; i + 2 < rasterIndices.size(); i += 3)
        std::swap(rasterIndices[i+1], rasterIndices[i+2]);

    vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX static ray shadow lab";
    contextInfo.requestRayQuery = !noShadow;
#ifdef MGFX_NATURE_SHADER_DIR
    contextInfo.shaderBinaryDirectory = MGFX_NATURE_SHADER_DIR;
#endif
    vk::Context ctx(contextInfo);
    const float invLength = 1.0f / std::sqrt(1.41f);
    constexpr std::uint32_t side = 128;
    const nature_ray_lab::ReceiverGrid grid{{-2, -0.65f, -2}, 4.0f / float(side-1),
        {-0.4f*invLength, invLength, 0.5f*invLength}, 100, side, side};
    std::vector<std::uint32_t> visibility(std::size_t(side)*side, 1);
    bool rayUsed = false;
    const bool rayRequested = !noShadow;
    const bool raySupported = ctx.device().rayQuerySupported();
    const bool rayEnabled = ctx.device().rayQueryEnabled();
    const char* rayOutcome = noShadow ? "not-requested" : "unavailable";
    std::uint32_t checked = 0, matched = 0, lit = 0, shadow = 0;
    if (!noShadow && ctx.device().rayQueryEnabled()) {
        try {
            const auto result = nature_ray_lab::trace(ctx, positions, source.indices,
                                                       {geometryRevision, true, true, true}, grid);
            visibility = result.visibility;
            rayUsed = true;
            rayOutcome = "completed-and-compared";
            checked = result.checkedSamples; matched = result.matchingSamples;
            lit = result.litSamples; shadow = result.shadowSamples;
            std::cout << "ray shadow: build and readback complete; CPU comparison "
                      << result.matchingSamples << '/' << result.checkedSamples
                      << ", lit=" << result.litSamples << ", shadow=" << result.shadowSamples
                      << ", skipped edge=" << result.ambiguousSamples << '\n';
        } catch (const nature_ray_lab::FatalRayError& error) {
            // No fence proof exists for this device session (or the device is
            // lost). Do not continue raster or destroy possibly in-flight lab
            // handles via ordinary C++ teardown. OS process teardown is the
            // only containment supplied here; it is not completion/recovery.
            std::fprintf(stderr, "ray lab fatal: %s (VkResult %d); terminating without native cleanup/completion claim\n",
                         error.what(), static_cast<int>(error.nativeResult()));
            std::fflush(nullptr);
            std::_Exit(EXIT_FAILURE);
        } catch (const std::exception& e) {
            if (requireRay) throw;
            rayOutcome = "refused";
            std::cerr << "ray shadow refused; no-shadow control: " << e.what() << '\n';
        }
    } else if (!noShadow) {
        if (requireRay) throw std::runtime_error("requested ray-query feature is not enabled: " + ctx.device().rayQueryStatusReason());
        std::cerr << "ray-query feature unavailable (" << ctx.device().rayQueryStatusReason()
                  << "); using no-shadow control\n";
    }
    std::cout << "ray-query requested=" << rayRequested << " supported=" << raySupported
              << " enabled=" << rayEnabled << " outcome=" << rayOutcome
              << " (" << ctx.device().rayQueryStatusReason() << ")\n";
    std::cout << "mode=" << (rayUsed ? "ray-query baked" : "no-shadow")
              << " seed=" << recipe.seed << " variant=" << recipe.variant
              << " recipe-revision=" << geometryRevision
              << " triangles=" << source.triangleCount() << " grid=" << side << 'x' << side
              << " (static opaque, identity transform; no alpha, wind, skinning, or implicit geometry)\n";

    std::vector<vk::Vertex> ground;
    std::vector<std::uint32_t> groundIndices;
    ground.reserve(std::size_t(side)*side);
    groundIndices.reserve(std::size_t(side-1)*(side-1)*6);
    for (std::uint32_t y = 0; y < side; ++y) for (std::uint32_t x = 0; x < side; ++x) {
        const float light = 0.25f + 0.75f * float(visibility[std::size_t(y)*side+x]);
        vk::Vertex v{};
        v.position = {grid.origin.x + x*grid.spacing, grid.origin.y, grid.origin.z + y*grid.spacing};
        v.normal = {0, 1, 0}; v.uv = {float(x)/(side-1), float(y)/(side-1)};
        v.color = {0.36f*light, 0.43f*light, 0.31f*light, 1};
        ground.push_back(v);
    }
    for (std::uint32_t y = 0; y+1 < side; ++y) for (std::uint32_t x = 0; x+1 < side; ++x) {
        const auto a=y*side+x, b=(y+1)*side+x, c=b+1, d=a+1;
        groundIndices.insert(groundIndices.end(), {a,b,c,a,c,d});
    }
    vk::Swapchain swap(ctx); vk::FrameLoop loop(ctx, swap);
    Engine::Config config{};
    config.quality.shadowsEnabled = false; // Both controls use exactly the same receiver lighting.
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(ctx, swap, loop, config);
    vk::Mesh rock(ctx, vertices, rasterIndices), receiver(ctx, ground, groundIndices);
    pbr::Material rockMaterial{}; rockMaterial.roughness = .85f;
    const auto rockHandle = engine.materials()->createMaterial(rockMaterial);
    pbr::Material groundMaterial{}; groundMaterial.unlit = true; groundMaterial.roughness = 1;
    const auto groundHandle = engine.materials()->createMaterial(groundMaterial);
    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = {-grid.towardLight.x, -grid.towardLight.y, -grid.towardLight.z};
    lights.slots[0].color = {1, .95f, .85f}; lights.slots[0].radiance = 4;
    engine.setLights(lights);

    const auto start = std::chrono::steady_clock::now(); auto previous = start;
    float yaw=.6f, elevation=.45f; bool spaceWasDown=false, requested=false, captureFailed=false;
    auto* window=ctx.window().glfw();
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        const auto now=std::chrono::steady_clock::now();
        const double elapsed=std::chrono::duration<double>(now-start).count();
        const float dt=std::min(.1f,std::chrono::duration<float>(now-previous).count()); previous=now;
        if (glfwGetKey(window,GLFW_KEY_ESCAPE)==GLFW_PRESS) break;
        yaw += dt * (float(glfwGetKey(window,GLFW_KEY_RIGHT)==GLFW_PRESS)-float(glfwGetKey(window,GLFW_KEY_LEFT)==GLFW_PRESS));
        elevation=std::clamp(elevation+dt*(float(glfwGetKey(window,GLFW_KEY_UP)==GLFW_PRESS)-float(glfwGetKey(window,GLFW_KEY_DOWN)==GLFW_PRESS)), -.3f, 1.1f);
        const bool space=glfwGetKey(window,GLFW_KEY_SPACE)==GLFW_PRESS;
        const bool automatic=!capture.empty() && !requested && elapsed>=captureAt;
        if ((space && !spaceWasDown) || automatic) {
            const auto path=capture.empty()?std::string("nature-ray-shadow.ppm"):capture;
            const auto admission=loop.requestCaptureOutcome([&,path,elapsed](const vk::CaptureOutcome& outcome) {
                if (outcome.status!=vk::CaptureStatus::Completed || !outcome.submitted ||
                    outcome.submissionSerial == 0 || !writePpm(path,outcome.image)) {
                    std::cerr << "capture failed: " << path << '\n'; captureFailed=true; return;
                }
                std::ofstream metadata(path + ".txt");
                metadata << "schema=nature-ray-shadow-lab-v1\nmode=" << (rayUsed ? "ray-query-baked" : "no-shadow")
                         << "\nseed=" << recipe.seed << "\nvariant=" << recipe.variant
                         << "\nrecipeRevision=" << geometryRevision
                         << "\ntriangles=" << source.triangleCount() << "\ngrid=" << side << 'x' << side
                         << "\nray_requested=" << rayRequested << "\nray_supported=" << raySupported
                         << "\nray_enabled=" << rayEnabled << "\nray_outcome=" << rayOutcome
                         << "\nray_scope=static-opaque-identity; no-alpha-wind-skinning-implicit; one-shot-cpu-readback; no-realtime-ray"
                         << "\nfallback_scope=no-shadow-control; not raster-shadow-equivalence"
                         << "\nchecked=" << checked << "\nmatched=" << matched
                         << "\nlit=" << lit << "\nshadow=" << shadow
                         << "\nrequestSeconds=" << elapsed << "\nsubmission=" << outcome.submissionSerial
                         << "\nobservation=completed-readback; presentation-not-certified\n";
                metadata.close();
                if (!metadata) { std::cerr << "capture metadata failed: " << path << '\n'; captureFailed=true; return; }
                std::cout << "capture requested at " << elapsed << " s; submission " << outcome.submissionSerial << " -> " << path << '\n';
            });
            if (automatic && admission==vk::CaptureAdmission::Accepted) requested=true;
        }
        spaceWasDown=space;
        Camera camera{.eye=math::vec3(4*std::cos(elevation)*std::sin(yaw), .2f+4*std::sin(elevation), 4*std::cos(elevation)*std::cos(yaw)),
                      .target=math::vec3(0,0,0), .fovYRad=math::radians(45.0f)};
        engine.runFrame(camera,[&](Drawable& draw) {
            draw.draw(rock,rockHandle,math::mat4(1)); draw.draw(receiver,groundHandle,math::mat4(1));
        });
        if (seconds>0 && elapsed>=seconds) break;
    }
    if (loop.finishCaptures()!=VK_SUCCESS) throw std::runtime_error("capture retirement failed");
    engine.waitIdle();
    return ((!capture.empty() && !requested) || captureFailed) ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"nature ray shadow: %s\n",e.what()); return 1;
}
