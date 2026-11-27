// demo/mesh_lod/main.cpp — generated mesh LOD chains (Unity "LODGroup" analogue).
//
// One dense CPU-authored torus knot is simplified once (cold QEM, index-only,
// seams preserved) into a retained MeshLodGroup. 81 placements pick a level
// per frame from the actual eye family using screen-relative height; the
// transitions use each level's approximate geometric error and the active
// scene height to estimate a projected error budget in pixels.
// Accepted levels are committed only on queue acceptance (hysteresis base).
//
//   --seconds N        exit after N seconds (smoke runs)
//   --bias F           lodBias (>1 keeps detail longer; e.g. PCVR 1.5, Quest 0.75)
//   --pixel-error PX   projected error budget at the active scene height (default 1.0)
//   --tint-levels      color placements by selected level (debug view)
//   --no-lod           always draw level 0 (comparison)
//   --gpu-budget-ms N  opt into scene-scale advice from completed graph timings
//                      (choose headroom for presentation and other GPU work)

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/Engine.h"
#include "mgfx/MeshLodGroup.h"
#include "mgfx/SceneRenderScaleAdvisor.h"

using namespace mgfx;

namespace {
template <class T> bool parse(std::string_view s, T& out) {
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && end == s.data() + s.size();
}

// (p,q) torus knot tube. Ring/segment seams duplicate exact positions so the
// simplifier sees a closed surface with UV wedges, as imported meshes have.
void makeTorusKnot(std::vector<vk::Vertex>& vertices, std::vector<std::uint32_t>& indices,
                   std::uint32_t segments, std::uint32_t sides, float p = 2.0f, float q = 3.0f,
                   float tube = 0.28f) {
    const auto curve = [&](float t) {
        const float r = 2.0f + std::cos(q * t);
        return math::vec3(r * std::cos(p * t), -std::sin(q * t), r * std::sin(p * t)) * 0.5f;
    };
    const float twoPi = 6.28318530718f;
    for (std::uint32_t i = 0; i <= segments; ++i) {
        const float t = twoPi * float(i % segments) / float(segments);
        const math::vec3 c = curve(t);
        const math::vec3 tangent = glm::normalize(curve(t + 1e-3f) - curve(t - 1e-3f));
        const math::vec3 core = math::vec3(std::cos(p * t), 0.0f, std::sin(p * t)); // Radius 2 * 0.5.
        math::vec3 n0 = c - core; // Away from the torus core circle.
        n0 = glm::normalize(n0 - glm::dot(n0, tangent) * tangent);
        const math::vec3 b0 = glm::cross(tangent, n0);
        for (std::uint32_t j = 0; j <= sides; ++j) {
            const float a = twoPi * float(j % sides) / float(sides);
            const math::vec3 normal = std::cos(a) * n0 + std::sin(a) * b0;
            vk::Vertex v{};
            v.position = c + normal * tube;
            v.normal = normal;
            v.uv = math::vec2(float(i) / float(segments) * 8.0f, float(j) / float(sides));
            v.tangent = math::vec4(tangent, 1.0f);
            vertices.push_back(v);
        }
    }
    for (std::uint32_t i = 0; i < segments; ++i)
        for (std::uint32_t j = 0; j < sides; ++j) {
            const std::uint32_t a = i * (sides + 1) + j, b = a + 1;
            const std::uint32_t c = a + sides + 1, d = c + 1;
            indices.insert(indices.end(), {a, b, c, b, d, c});
        }
}
} // namespace

int main(int argc, char** argv) try {
    double seconds = 0.0, gpuBudgetMs = 0.0;
    float bias = 1.0f, pixelError = 1.0f;
    bool tintLevels = false, noLod = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--tint-levels") { tintLevels = true; continue; }
        if (arg == "--no-lod") { noLod = true; continue; }
        if (++i >= argc) throw std::runtime_error("missing option value");
        const std::string_view value(argv[i]);
        if (arg == "--seconds" && parse(value, seconds) && seconds > 0) continue;
        if (arg == "--gpu-budget-ms" && parse(value, gpuBudgetMs) &&
            std::isfinite(gpuBudgetMs) && gpuBudgetMs > 0.0) continue;
        if (arg == "--bias" && parse(value, bias) && bias > 0) continue;
        if (arg == "--pixel-error" && parse(value, pixelError) && pixelError > 0) continue;
        throw std::runtime_error("bad option; see source header");
    }

    vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX — generated mesh LOD";
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context ctx(contextInfo);
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.gpuPassTimingEnabled = gpuBudgetMs > 0.0;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 22.0f;
#endif
    Engine engine(ctx, swap, loop, cfg);
    if (gpuBudgetMs > 0.0 && (!engine.gpuPassTimingEnabled() ||
                             engine.presentationPathPlan().directForward())) {
        throw std::runtime_error("--gpu-budget-ms requires GPU timings and the HDR scene-scale path");
    }
    SceneRenderScaleAdvisor::Config scalePolicy{};
    if (gpuBudgetMs > 0.0) scalePolicy.targetMilliseconds = gpuBudgetMs;
    SceneRenderScaleAdvisor scaleAdvisor(scalePolicy);

    // Cold generation: CPU mesh -> simplified chain -> retained levels.
    std::vector<vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    makeTorusKnot(vertices, indices, 640, 32);
    const auto buildStart = std::chrono::steady_clock::now();
    MeshLodBuildOptions buildOptions;
    buildOptions.triangleRatios = {0.5f, 0.25f, 0.1f, 0.04f};
    buildOptions.maxRelativeError = 0.2f;
    const MeshLodGroup knot = MeshLodGroup::build(ctx, vertices, indices, buildOptions);
    const double buildMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - buildStart).count();
    std::printf("LOD chain built in %.1f ms (CPU simplify + upload):\n", buildMs);
    for (std::size_t i = 0; i < knot.levelCount(); ++i) {
        const auto& level = knot.levels()[i];
        if (level.relativeError)
            std::printf("  level %zu: %u triangles, relative error %.5f\n", i,
                        level.triangles, double(*level.relativeError));
        else
            std::printf("  level %zu: %u triangles, relative error unknown\n", i, level.triangles);
    }

    std::vector<float> transitions;
    std::uint32_t transitionHeight = 0;
    if (!scene::validMeshLodScreenPolicy({transitions, 0.1f, bias}))
        throw std::logic_error("invalid derived LOD policy");

    constexpr int kGrid = 9;
    constexpr float kSpacing = 6.0f;
    MeshLodAcceptance acceptance(kGrid * kGrid);
    pbr::Material metal{};
    metal.baseColorFactor = math::vec4(0.85f, 0.6f, 0.35f, 1.0f);
    metal.metallic = 0.9f;
    metal.roughness = 0.35f;
    const MaterialHandle knotMaterial = engine.materials()->createMaterial(metal);
    const auto plane = std::make_shared<const vk::Mesh>(vk::Mesh::makePlane(ctx, 120.0f, 1));
    pbr::Material groundMaterial{};
    groundMaterial.baseColorFactor = math::vec4(0.2f, 0.22f, 0.25f, 1.0f);
    groundMaterial.roughness = 0.9f;
    const MaterialHandle ground = engine.materials()->createMaterial(groundMaterial);

    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = glm::normalize(math::vec3(0.6f, -1.0f, 0.4f));
    lights.slots[0].color = math::vec3(1.0f, 0.95f, 0.9f);
    lights.slots[0].radiance = 3.0f;
    engine.setLights(lights);

    const std::array<math::vec4, MeshLodGroup::kMaxLevels> levelTint{
        math::vec4(1, 1, 1, 1), math::vec4(0.3f, 1, 0.3f, 1), math::vec4(0.3f, 0.5f, 1, 1),
        math::vec4(1, 1, 0.2f, 1), math::vec4(1, 0.3f, 0.3f, 1), math::vec4(1, 0.3f, 1, 1),
        math::vec4(0.3f, 1, 1, 1), math::vec4(0.5f, 0.5f, 0.5f, 1)};
    const auto start = std::chrono::steady_clock::now();
    double lastReport = -1.0;
    try {
        while (!ctx.shouldClose()) {
            ctx.pollEvents();
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (seconds > 0.0 && t >= seconds) break;
            if (gpuBudgetMs > 0.0) {
                const auto scale = scaleAdvisor.observe(
                    engine.lastRenderGpuTelemetry(), engine.sceneTargetGeneration(),
                    engine.effectiveSceneRenderScale(),
                    engine.sceneRenderScaleRequestPending() || engine.sceneTargetRequestBlocked(),
                    engine.frameLoop().lastSubmittedSerial());
                if (scale && !engine.requestSceneRenderScale(*scale))
                    throw std::runtime_error("adaptive scene-scale request was rejected");
            }
            const float z = 30.0f + 28.0f * float(std::sin(t * 0.25));
            const Camera camera{.eye = math::vec3(0.0f, 4.0f, z),
                                .target = math::vec3(0.0f, 1.0f, z - 10.0f),
                                .fovYRad = math::radians(60.0f)};
            std::array<std::uint32_t, MeshLodGroup::kMaxLevels> perLevel{};
            std::uint64_t submitted = 0, full = 0;
            engine.runFrame(camera, [&](Drawable& draw) {
                // Arm settlement before any proposal, including partial recording failures.
                if (!noLod && !acceptance.commitOnSubmit(engine.frameLoop()))
                    throw std::runtime_error("LOD commit capacity exhausted");
                if (!noLod) {
                    const auto& views = draw.frameViews();
                    std::uint32_t sceneHeight = 0;
                    if (views.count > 0 && views.count <= views.views.size()) {
                        for (std::uint32_t i = 0; i < views.count; ++i) {
                            const auto extent = views.views[i].sceneExtent;
                            if (!extent.valid()) { sceneHeight = 0; break; }
                            sceneHeight = std::max(sceneHeight, extent.height);
                        }
                    }
                    if (sceneHeight != transitionHeight) {
                        transitions = sceneHeight
                            ? knot.screenHeightTransitions(pixelError, float(sceneHeight))
                            : std::vector<float>{};
                        transitionHeight = sceneHeight;
                    }
                }
                const scene::MeshLodScreenPolicy policy{transitions, 0.1f, bias};
                if (!draw.tryDrawMesh(plane, ground, math::mat4(1.0f)))
                    throw std::runtime_error("ground admission failed");
                for (int gz = 0; gz < kGrid; ++gz)
                    for (int gx = 0; gx < kGrid; ++gx) {
                        const std::size_t slot = std::size_t(gz * kGrid + gx);
                        const math::mat4 model = glm::rotate(
                            glm::translate(math::mat4(1.0f), math::vec3((float(gx) - 4.0f) * kSpacing, 1.6f,
                                                                       -float(gz) * kSpacing)),
                            float(t) * 0.3f + float(slot), math::vec3(0, 1, 0));
                        std::optional<std::size_t> level;
                        if (noLod) {
                            level = draw.tryDrawMesh(knot.levels()[0].mesh, knotMaterial, model)
                                ? std::optional<std::size_t>(0) : std::nullopt;
                        } else if (tintLevels) {
                            // Tint needs the level before drawing.
                            const std::size_t candidate =
                                selectMeshLodLevel(knot, acceptance, slot, policy, model, draw.frameViews());
                            level = drawMeshLodLevel(draw, knot, acceptance, slot, candidate, knotMaterial, model,
                                                     levelTint[candidate]);
                        } else {
                            level = drawMeshLod(draw, knot, acceptance, slot, policy, knotMaterial, model);
                        }
                        if (!level) throw std::runtime_error("LOD admission failed");
                        ++perLevel[*level];
                        submitted += knot.levels()[*level].triangles;
                        full += knot.levels()[0].triangles;
                    }
                char label[320];
                std::snprintf(label, sizeof(label),
                              "Generated LOD: %llu / %llu knot triangles (%.1f%%)\n"
                              "levels L0 %u  L1 %u  L2 %u  L3 %u  L4 %u   bias %.2f\n"
                              "scene scale %.2f",
                              static_cast<unsigned long long>(submitted),
                              static_cast<unsigned long long>(full),
                              full ? 100.0 * double(submitted) / double(full) : 0.0,
                              perLevel[0], perLevel[1], perLevel[2], perLevel[3], perLevel[4],
                              double(bias), double(engine.effectiveSceneRenderScale()));
                draw.drawText(label, math::vec2(20.0f, 20.0f), 22.0f);
            });
            if (t - lastReport >= 1.0) {
                lastReport = t;
                std::printf("t=%5.1fs eye.z=%5.1f submitted %llu / %llu triangles; L0..L4 %u %u %u %u %u; scale %.2f\n",
                            t, double(z), static_cast<unsigned long long>(submitted),
                            static_cast<unsigned long long>(full), perLevel[0], perLevel[1],
                            perLevel[2], perLevel[3], perLevel[4],
                            double(engine.effectiveSceneRenderScale()));
                if (gpuBudgetMs > 0.0) {
                    const auto& feedback = scaleAdvisor.lastObservation();
                    std::printf("  scale advisor: %s; window %u/%u; cooldown %u; recovery %u/%u",
                                SceneRenderScaleAdvisor::statusName(feedback.status),
                                feedback.samplesInWindow, scalePolicy.samplesPerWindow,
                                feedback.cooldownRemaining, feedback.recoveryWindows,
                                scalePolicy.recoveryWindows);
                    if (feedback.completedWindowMilliseconds)
                        std::printf("; completed GPU graph window %.2f ms", *feedback.completedWindowMilliseconds);
                    if (feedback.recommendedScale)
                        std::printf("; suggested scale %.2f", double(*feedback.recommendedScale));
                    std::printf("\n");
                }
            }
        }
    } catch (...) {
        engine.waitIdle();
        throw;
    }
    engine.waitIdle();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx mesh_lod demo] fatal: %s\n", e.what());
    return 1;
}
