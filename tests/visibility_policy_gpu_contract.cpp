// Hidden WSI pixels through Engine, adoption, static cache and native readback.
// Usage: visibility_policy_gpu_contract basic|mobile|standard|high [capture.ppm]
#include "mgfx/Engine.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/StaticSceneDrawCache.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void expect(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}
}

int main(int argc, char** argv) try {
    using namespace mgfx;
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) return 77;
    const std::string tier = argc > 1 ? argv[1] : "basic";
    const auto quality = tier == "basic" ? RenderQuality::basic() :
        tier == "mobile" ? RenderQuality::mobile() :
        tier == "standard" ? RenderQuality::standard() :
        tier == "high" ? RenderQuality::high() : throw std::invalid_argument("unknown tier");
    vk::Context::CreateInfo ci;
    ci.appName = ci.title = "VisibilityPolicyContract";
    ci.width = 320; ci.height = 240;
    ci.windowVisible = false;
    ci.desktopFullscreenWindowed = false;
    ci.preferX11CurrentMode = false;
    ci.shaderBinaryDirectory = std::filesystem::current_path() / "shaders";
    vk::Context context(ci);
    vk::Swapchain swap(context);
    vk::FrameLoop loop(context, swap);
    Engine::Config config{};
    config.quality = quality;
    config.postProcess.autoExposureEnabled = false;
    config.enableDirectForward = tier == "basic" || tier == "mobile";
    config.inlineUnlitMaterials = config.enableDirectForward;
    if (config.enableDirectForward) config.quality.presentationPath = PresentationPath::DirectForward;
    if (config.enableDirectForward) config.maxCullingDrawsPerFrame = 0;
    config.desktopOutputLayout = PresentationOutputLayout::SingleView;
    Engine engine(context, swap, loop, config);

    scene::Scene source;
    scene::MeshData quad;
    for (const auto& p : std::array<math::vec3, 4>{{{-.5f,-.5f,0},{.5f,-.5f,0},
                                                  {.5f,.5f,0},{-.5f,.5f,0}}}) {
        scene::Vertex v;
        v.position = p; v.normal = {0,0,1};
        quad.vertices.push_back(v);
    }
    quad.indices = {0,1,2,0,2,3};
    source.meshes.push_back(std::move(quad));
    scene::MaterialDef material;
    material.unlit = material.doubleSided = true;
    material.baseColorFactor.w = .7f; // Inline alpha bits must never become flags.
    material.emissiveStrength = 0; // Exercise the signed-zero visibility payload.
    source.materials.push_back(material);
    const auto panel = [&](float x, float y, float z, VisibilityPolicy visibility,
                           math::vec4 tint, float size = 1.0f) {
        scene::SceneObject object;
        object.mesh = object.material = 0;
        object.castShadows = false;
        object.visibility = visibility;
        object.baseColorTint = tint;
        const float distance = std::abs(z);
        // Camera has a 90-degree vertical field; x is scaled for 4:3 output.
        object.transform = glm::translate(math::mat4(1), math::vec3(x*distance*4/3, y*distance, z)) *
            glm::scale(math::mat4(1), math::vec3(.3f*distance*4/3*size, .45f*distance*size, 1));
        source.objects.push_back(object);
    };
    constexpr auto normal = VisibilityPolicy::Normal;
    constexpr auto always = VisibilityPolicy::AlwaysRender;
    const math::vec4 blue{0,0,1,1}, green{0,1,0,1}, red{1,0,0,1};
    panel(-.6f, .55f, -500, normal, red); // Must remain clipped.
    panel(0, .55f, -500, always, blue);
    panel(.6f, .55f, -1e6f, always, blue);
    panel(-.6f, -.55f, -4, always, blue);
    panel(0, -.55f, -500, always, blue);
    panel(0, -.55f, -3, normal, green, .5f); // Must occlude marked far blue.
    panel(-.6f, .55f, 500, always, blue); // Behind camera must stay clipped.
    expect(!scene::validateScene(source).hasErrors(), "fixture source rejected");
    auto adopted = engine.adopt(source);
    // One mesh/material/shadow tuple must still split by visibility intent.
    expect(adopted.staticOpaqueBatches.size() >= 2, "different policies merged at adoption");
    for (const auto& object : adopted.objects)
        expect(object.visibility == source.objects[object.sourceObjectIndex].visibility,
               "adoption lost per-object visibility");
    scene::StaticSceneDrawCache cache(adopted);
    // Finish native use before destroying the borrowed scene/cache resources.
    struct Drain { Engine& engine; ~Drain() { try { engine.waitIdle(); } catch (...) {} } } drain{engine};
    pbr::Atmosphere atmosphere;
    atmosphere.horizonTint = atmosphere.zenithTint = atmosphere.groundTint = math::vec3(0,.3f,0);
    atmosphere.worldRadiance = 1;
    engine.setAtmosphere(atmosphere);
    Camera camera{.eye={0,0,0}, .target={0,0,-1}, .fovYRad=math::radians(90.0f)};
    expect(camera.zfar == 100, "fixture must exercise normal100m projection");
    std::vector<unsigned char> pixels;
    unsigned width = 0, height = 0;
    bool requested = false;
    unsigned frames = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(35);
    while (frames < 6) {
        expect(std::chrono::steady_clock::now() < deadline, "native deadline exceeded");
        context.pollEvents();
        if (frames >= 3 && !requested) {
            expect(loop.requestCaptureOutcome([&](const vk::CaptureOutcome& result) {
                if (result.status != vk::CaptureStatus::Completed) return;
                const auto& image = result.image;
                width = image.width; height = image.height;
                const bool bgra = image.format == VK_FORMAT_B8G8R8A8_UNORM ||
                                  image.format == VK_FORMAT_B8G8R8A8_SRGB;
                pixels.resize(std::size_t(width)*height*3);
                for (std::size_t i = 0; i < std::size_t(width)*height; ++i) {
                    pixels[i*3] = image.pixels[i*4+(bgra?2:0)];
                    pixels[i*3+1] = image.pixels[i*4+1];
                    pixels[i*3+2] = image.pixels[i*4+(bgra?0:2)];
                }
            }) == vk::CaptureAdmission::Accepted, "native capture rejected");
            requested = true;
        }
        const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
            draw.drawStaticScene(cache);
            // The direct typed path uses the same policy without scene adoption.
            DrawOptions options;
            options.visibility = always;
            options.features.shadows = false;
            const auto& object = source.objects[1];
            auto model = object.transform;
            model[3].x = -.3f * 500 * 4/3;
            model[3].y = 0;
            draw.draw(*adopted.meshes[0], adopted.materials[0], model, blue, options);
            // The retained dynamic replay path must carry the same authored
            // policy. Reuse resident resources without changing their owner.
            auto dynamic = adopted.objects[1];
            dynamic.staticBatched = false;
            dynamic.instances.clear();
            dynamic.transform = model;
            dynamic.transform[3].x = .3f * 500 * 4/3;
            scene::detail::submitDynamicSceneObject(draw, adopted, dynamic,
                math::mat4(1), math::vec4(1), 1, false, std::nullopt);
        });
        expect(!vk::frameOutcomeRequiresHostRecovery(outcome), "native recovery required");
        if (vk::frameOutcomeSubmitted(outcome)) ++frames;
    }
    expect(loop.finishCaptures() == VK_SUCCESS && !pixels.empty(), "capture not retired");
    if (argc > 2) {
        std::ofstream out(argv[2], std::ios::binary);
        out << "P6\n" << width << ' ' << height << "\n255\n";
        out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        expect(bool(out), "capture write failed");
    }
    const auto sample = [&](float x, float y) {
        const auto px = std::min(width-1, static_cast<unsigned>((x+1)*.5f*width));
        const auto py = std::min(height-1, static_cast<unsigned>((1-y)*.5f*height));
        const auto offset = (std::size_t(py)*width+px)*3;
        return std::array<unsigned,3>{pixels[offset],pixels[offset+1],pixels[offset+2]};
    };
    const auto isBlue = [&](float x, float y) {
        const auto p = sample(x,y);
        return p[2] > 80 && p[2] > p[0]+40 && p[2] > p[1]+40;
    };
    const auto hidden = sample(-.6f,.55f), behind = sample(.6f,-.55f), front = sample(0,-.55f);
    expect(hidden[0] < 40, "normal far panel escaped ordinary clipping");
    expect(behind[2] < 40, "behind-camera marked panel escaped near clipping");
    expect(hidden[1] > 40 && behind[1] > 40,
           "sky failed to fill untouched depth behind clipped geometry");
    expect(isBlue(0,.55f) && isBlue(.6f,.55f), "marked far panels missing");
    expect(isBlue(-.6f,-.55f) && isBlue(-.3f,0) && isBlue(.3f,0),
           "marked near/direct/dynamic panel missing");
    expect(front[1] > front[2]+40 && front[1] > front[0]+40, "far policy broke foreground occlusion");
    expect(isBlue(.11f,-.55f), "far surface missing around occluder");
    std::cout << "visibility_policy_gpu_contract: " << tier << " OK; GPU=" <<
        context.device().deviceName() << "; frames=" << frames << "; capture=" << width << 'x' << height << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
