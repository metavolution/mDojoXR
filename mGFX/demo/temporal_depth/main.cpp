// Bounded rigid, wind and CPU-instance consumers for temporal-depth TAA.
#include "mgfx/Engine.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>

namespace {
enum class Scene { Rigid, Wind, Instances };

struct Options {
    mgfx::TemporalDepthHistoryMode layout = mgfx::TemporalDepthHistoryMode::Disabled;
    Scene scene = Scene::Rigid;
    std::uint32_t frames = 120;
    double seconds = 0.0;
    bool visible = false;
};

template <class T>
bool parseNumber(std::string_view text, T& result) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    return error == std::errc{} && end == text.data() + text.size();
}

Options parseOptions(int argc, char** argv) {
    Options options;
    bool durationSelected = false;
    bool layoutSelected = false;
    bool sceneSelected = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--visible") {
            options.visible = true;
            continue;
        }
        if (arg != "--layout" && arg != "--scene" && arg != "--frames" && arg != "--seconds")
            throw std::invalid_argument("unknown option; use --help for usage");
        if (++i >= argc || !argv[i][0]) throw std::invalid_argument("missing option value");
        const std::string_view value = argv[i];
        if (arg == "--layout") {
            if (layoutSelected) throw std::invalid_argument("duplicate layout");
            layoutSelected = true;
            if (value == "legacy") options.layout = mgfx::TemporalDepthHistoryMode::Disabled;
            else if (value == "packed") options.layout = mgfx::TemporalDepthHistoryMode::PackedMotion;
            else if (value == "separate") options.layout = mgfx::TemporalDepthHistoryMode::SeparateExpectedDepth;
            else throw std::invalid_argument("layout must be legacy, packed or separate");
        } else if (arg == "--scene") {
            if (sceneSelected) throw std::invalid_argument("duplicate scene");
            sceneSelected = true;
            if (value == "rigid") options.scene = Scene::Rigid;
            else if (value == "wind") options.scene = Scene::Wind;
            else if (value == "instances") options.scene = Scene::Instances;
            else throw std::invalid_argument("scene must be rigid, wind or instances");
        } else {
            if (durationSelected) throw std::invalid_argument("choose one frame or time limit");
            durationSelected = true;
            if (arg == "--frames") {
                if (!parseNumber(value, options.frames) || options.frames == 0)
                    throw std::invalid_argument("frames must be a positive integer");
            } else {
                if (!parseNumber(value, options.seconds) || !std::isfinite(options.seconds) ||
                    options.seconds <= 0.0 || options.seconds > 3600.0)
                    throw std::invalid_argument("seconds must be finite and in (0, 3600]");
                options.frames = 0;
            }
        }
    }
    if (options.scene != Scene::Rigid && options.layout == mgfx::TemporalDepthHistoryMode::Disabled)
        throw std::invalid_argument("wind and instances scenes require --layout packed or separate");
    return options;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Usage: mgfx_demo_temporal_depth [--layout legacy|packed|separate]"
                  " [--scene rigid|wind|instances]"
                  " [--frames N | --seconds S] [--visible]\n"
                  "Default: legacy rigid, hidden, 120 submitted frames with a 30-second timeout.\n"
                  "Wind requires packed or separate; phase pauses at 30 and resumes at 50,\n"
                  "with wind changes at 40 and 80 submissions. Camera cut at 60.\n"
                  "Gust turns off at 90; sway turns off at 100 and both resume at 110.\n"
                  "Instances require packed or separate: reorder at 30, birth at 45,\n"
                  "removal at 70, reappearance at 85 and revision/tint change at 100.");
        return 0;
    }
    const Options options = parseOptions(argc, argv);
    using namespace mgfx;

    vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX temporal depth";
    contextInfo.width = 960;
    contextInfo.height = 540;
    contextInfo.windowVisible = options.visible;
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context context(contextInfo);
    vk::Swapchain swapchain(context);
    vk::FrameLoop loop(context, swapchain);

    Engine::Config config{};
    config.desktopOutputLayout = PresentationOutputLayout::SingleView;
    config.quality = RenderQuality::basic();
    config.quality.presentationPath = PresentationPath::HdrComposite;
    config.quality.compositeSamples = 1;
    config.quality.antialiasingTAA = true;
    config.quality.translucentEnabled = false;
    config.quality.textOverlayEnabled = false;
    config.compactInstancePipelines = false;
    config.opaqueAlphaMaskPipelines = false;
    config.digitalPanels = false;
    config.maxCullingDrawsPerFrame = 0;
    config.temporalDepthHistoryMode = options.layout;
    config.temporalWindPilot = options.scene == Scene::Wind;
    config.temporalInstancesEnabled = options.scene == Scene::Instances;
    config.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(context, swapchain, loop, config);

    auto cube = std::make_shared<vk::Mesh>(vk::Mesh::makeCube(context));
    pbr::Material floorMaterial{};
    floorMaterial.baseColorFactor = math::vec4(0.25f, 0.30f, 0.35f, 1.0f);
    floorMaterial.roughness = 0.8f;
    const auto floorHandle = engine.materials()->createMaterial(floorMaterial);
    pbr::Material movingMaterial{};
    movingMaterial.baseColorFactor = math::vec4(0.85f, 0.20f, 0.08f, 1.0f);
    movingMaterial.roughness = 0.4f;
    const auto movingHandle = engine.materials()->createMaterial(movingMaterial);
    const auto floorId = engine.allocateTemporalObjectId();
    auto movingId = engine.allocateTemporalObjectId();
    if (options.scene == Scene::Wind) movingId.revision = 1; // Fixed mesh/material/LOD.
    std::array<TemporalObjectId, 3> instanceIds{};
    if (options.scene == Scene::Instances) {
        for (auto& id : instanceIds) {
            id = engine.allocateTemporalObjectId();
            id.revision = 1; // Fixed mesh/material/LOD and attributes until frame 100.
        }
    }

    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(0.4f, -1.0f, -0.4f);
    lights.slots[0].color = math::vec3(1.0f, 0.96f, 0.88f);
    lights.slots[0].radiance = 4.0f;
    engine.setLights(lights);

    PostProcessFrameIntent post{};
    post.temporalSampling = TemporalSampling::Jittered;
    const auto floor = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, -0.55f, 0.0f)),
                                  math::vec3(6.0f, 0.1f, 6.0f));
    std::uint32_t submitted = 0;
    std::uint32_t reprojectionEligible = 0;
    std::uint32_t viewPredecessors = 0;
    std::uint32_t windPredecessors = 0;
    std::uint32_t deformationRejections = 0;
    const auto start = std::chrono::steady_clock::now();
    const double timeLimit = options.seconds > 0.0 ? options.seconds : 30.0;
    try {
        while (!context.shouldClose() && (options.frames == 0 || submitted < options.frames) &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < timeLimit) {
            context.pollEvents();
            const bool afterCut = submitted >= 60;
            const Camera camera{.eye = math::vec3(afterCut ? 1.0f : 0.0f, 2.0f, 5.0f),
                                .target = math::vec3(0.0f, 0.1f, 0.0f),
                                .fovYRad = math::radians(45.0f)};
            DeformationFrameIntent intent{};
            intent.temporalViewEpoch = afterCut ? 2 : 1;
            const float t = static_cast<float>(submitted) / 60.0f;
            auto moving = glm::translate(math::mat4(1.0f),
                math::vec3(1.15f * std::sin(t * 1.7f), 0.0f, 0.45f * std::cos(t)));
            moving = glm::rotate(moving, 0.5f * t, math::vec3(0.0f, 1.0f, 0.0f));
            std::uint32_t movingFlags = 0;
            if (options.scene == Scene::Wind) {
                // The top of this upright canonical cube sways while its lower
                // vertices stay anchored; parameters change only with submissions.
                moving = glm::scale(glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.35f, 0.0f)),
                                    math::vec3(0.4f, 0.8f, 0.4f));
                const auto phaseFrame = submitted < 30 ? submitted : (submitted < 50 ? 30 : submitted - 20);
                intent.phaseSeconds = static_cast<float>(phaseFrame) / 60.0f;
                intent.windVelocity = submitted < 40 ? math::vec3(1.0f, 0.0f, 0.3f)
                    : (submitted < 80 ? math::vec3(-0.3f, 0.0f, 1.0f) : math::vec3(0.7f, 0.0f, -0.7f));
                intent.gustStrength = submitted < 40 ? 1.0f : (submitted < 80 ? 0.0f : 0.6f);
                movingFlags = pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust;
                // Keep object revision unchanged: the renderer detects these
                // deformation transitions and cold-seeds the accepted pair.
                if (submitted >= 90 && submitted < 110)
                    movingFlags = submitted < 100 ? pbr::kFeatureFlagWindSway : 0U;
            }
            std::array<vk::InstanceData, 3> instances{};
            std::array<TemporalObjectId, 3> orderedIds{};
            std::size_t instanceCount = 0;
            const auto group = glm::translate(math::mat4(1.0f), math::vec3(0.25f, 0.0f, 0.0f));
            if (options.scene == Scene::Instances) {
                // Ordering changes independently of identity. Accepted removal
                // forgets A; its later return must seed rather than reuse stale pose.
                const std::array<std::size_t, 3> order = submitted < 30
                    ? std::array<std::size_t, 3>{0, 1, 2}
                    : std::array<std::size_t, 3>{1, 0, 2};
                for (const auto logical : order) {
                    if ((logical == 2 && submitted < 45) ||
                        (logical == 0 && submitted >= 70 && submitted < 85)) continue;
                    auto& instance = instances[instanceCount];
                    const float x = static_cast<float>(logical) - 1.0f;
                    instance.model = glm::scale(glm::translate(math::mat4(1.0f),
                        math::vec3(x + 0.2f * std::sin(t + static_cast<float>(logical)),
                                   0.0f, 0.3f * std::cos(t + static_cast<float>(logical)))),
                        math::vec3(0.35f));
                    auto id = instanceIds[logical];
                    if (logical == 1 && submitted >= 100) {
                        id.revision = 2;
                        instance.baseColorTint = math::vec4(0.3f, 1.0f, 0.5f, 1.0f);
                    }
                    orderedIds[instanceCount++] = id;
                }
            }
            const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
                if (!draw.tryDrawMesh(cube, floorHandle, floor, math::vec4(1.0f),
                        pbr::RenderMode::Full, 0, false, false, math::vec4(0.0f), floorId))
                    throw std::runtime_error("mesh draw admission failed");
                if (options.scene == Scene::Instances) {
                    if (!draw.tryDrawTemporalInstances(cube, movingHandle,
                            std::span<const vk::InstanceData>(instances.data(), instanceCount),
                            std::span<const TemporalObjectId>(orderedIds.data(), instanceCount), group))
                        throw std::runtime_error("temporal instance draw admission failed");
                } else if (!draw.tryDrawMesh(cube, movingHandle, moving, math::vec4(1.0f),
                               pbr::RenderMode::Full, movingFlags, false, false, math::vec4(0.0f), movingId)) {
                    throw std::runtime_error("mesh draw admission failed");
                }
            }, post, intent);
            if (vk::frameOutcomeRequiresHostRecovery(outcome))
                throw std::runtime_error("presentation requires host recovery");
            if (vk::frameOutcomeSubmitted(outcome)) {
                const auto admission = engine.lastTemporalHistoryAdmission();
                if (options.scene == Scene::Instances) {
                    const bool cold = submitted == 0 || submitted == 45 ||
                                      submitted == 85 || submitted == 100;
                    if (!admission.allowsResolve() || admission.allowsReprojection() == cold)
                        throw std::runtime_error("instance predecessor admission disagrees with churn sequence");
                }
                ++submitted;
                if (admission.allowsReprojection()) ++reprojectionEligible;
                if (admission.rejectedBy(TemporalHistoryRejection::ProceduralDeformation))
                    ++deformationRejections;
                const bool viewPredecessor = engine.lastTemporalViewPredecessorValid();
                if (viewPredecessor) ++viewPredecessors;
                if (options.scene == Scene::Wind &&
                    (movingFlags & pbr::kFeatureFlagWindSway) != 0U &&
                    admission.allowsReprojection() && viewPredecessor)
                    ++windPredecessors;
            }
        }
    } catch (...) {
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    std::printf("temporal depth: submitted=%u motion-eligible=%u view-predecessors=%u wind-predecessors=%u deformation-rejections=%u\n",
                submitted, reprojectionEligible, viewPredecessors, windPredecessors, deformationRejections);
    if (submitted == 0 || (options.frames != 0 && submitted < options.frames))
        throw std::runtime_error("run ended before the requested submissions completed");
    if (submitted > 1 && (reprojectionEligible == 0 || viewPredecessors == 0))
        throw std::runtime_error("run never established CPU temporal predecessor eligibility");
    if (deformationRejections != 0)
        throw std::runtime_error("fixture contains unsupported temporal deformation");
    if (options.scene == Scene::Wind && submitted > 1 && windPredecessors == 0)
        throw std::runtime_error("run never established joint wind and view predecessor eligibility");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "[mgfx temporal depth] %s\n", error.what());
    return 1;
}
