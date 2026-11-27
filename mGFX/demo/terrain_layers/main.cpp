// A small, cold-authored consumer for the optional layered-terrain recipe.
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "mgfx/Engine.h"
#include "mgfx/vk/Image.h"

namespace {
using namespace mgfx;

struct MaterialOwner {
    MaterialLibrary* library = nullptr;
    MaterialHandle handle = kInvalidMaterial;
    ~MaterialOwner() {
        if (library && handle != kInvalidMaterial) library->releaseMaterial(handle);
    }
    MaterialOwner() = default;
    MaterialOwner(const MaterialOwner&) = delete;
    MaterialOwner& operator=(const MaterialOwner&) = delete;
};

using Pixel = std::array<std::uint8_t, 4>;

std::shared_ptr<const vk::Image> solidImage(vk::Context& context, const Pixel& pixel) {
    vk::Image::CreateInfo info{};
    // All authored colors are linear, including albedo. Normal RGB encodes
    // 0.5 * mean(unit tangent normal) + 0.5; MRAO is AO/roughness/metallic.
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    auto image = std::make_shared<vk::Image>(context, info);
    image->uploadStaged(pixel.data(), pixel.size());
    return image;
}

std::shared_ptr<vk::Mesh> makePatches(vk::Context& context) {
    // Sand, rock, vegetation, soil; little-endian packed UNORM8 weights.
    // The final patch intentionally tests the zero-weight soil fallback.
    constexpr std::array<std::uint32_t, 6> weights{
        0x000000ffu, 0x0000ff00u, 0x00ff0000u,
        0xff000000u, 0x40404040u, 0u,
    };
    std::vector<vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve(weights.size() * 4);
    indices.reserve(weights.size() * 6);
    constexpr float half = 0.9f;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        const float x = (static_cast<float>(i % 3) - 1.0f) * 2.05f;
        const float z = (static_cast<float>(i / 3) - 0.5f) * 2.05f;
        const auto first = static_cast<std::uint32_t>(vertices.size());
        constexpr std::array<std::array<float, 2>, 4> corners{{
            {{-1.0f, -1.0f}}, {{-1.0f, 1.0f}},
            {{1.0f, 1.0f}}, {{1.0f, -1.0f}},
        }};
        for (const auto& corner : corners) {
            vk::Vertex v{};
            v.position = math::vec3(x + half * corner[0], 0.0f, z + half * corner[1]);
            v.normal = math::vec3(0.0f, 1.0f, 0.0f);
            v.uv = math::vec2((corner[0] + 1.0f) * 0.5f, (corner[1] + 1.0f) * 0.5f);
            v.tangent = math::vec4(1.0f, 0.0f, 0.0f, -1.0f);
            v.joints.y = weights[i];
            // weights stays zero: this is a canonical non-skinned terrain mesh.
            vertices.push_back(v);
        }
        // Same projected winding as vk::Mesh::makePlane.
        indices.insert(indices.end(), {first, first + 1, first + 2,
                                       first, first + 2, first + 3});
    }
    return std::make_shared<vk::Mesh>(context, vertices, indices);
}
} // namespace

int main(int argc, char** argv) try {
    using namespace mgfx;
    std::filesystem::path artifactManifest;
    enum class ArtifactScope { OrdinaryOpaque, Mesh, MeshSkyPost };
    ArtifactScope artifactScope = ArtifactScope::OrdinaryOpaque;
    auto solidStrategy = OpaqueSolidPreparationStrategy::DeclaredGeneration;
    bool compareSolids = false;
    bool hidden = false;
    std::uint32_t frameLimit = 0;
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::puts("Layered terrain: --ordinary-opaque-artifacts output.manifest\n"
                  "  Export the ordinary solid/mask family requirements.\n"
                  "Layered terrain: --mesh-shader-artifacts output.manifest\n"
                  "  Export all currently committed main/reflection MeshPass requirements.\n"
                  "Layered terrain: --mesh-sky-post-artifacts output.manifest\n"
                  "  Also include current scene sky and final-post pipelines.\n"
                  "Exports use a hidden window, then exit; other renderer artifacts are required.\n"
                  "  --solid-preparation eager|requests|demand\n"
                  "    Compare eager construction, adapted requests (A), or compiled demand (B).\n"
                  "    Cold modes add the double-sided lane after two submitted frames.\n"
                  "  --hidden  --frames positive-count\n"
                  "Comparison defaults to six submitted frames, with a ten-second runtime bound.");
        return 0;
    }
    for (int i = 1; i < argc; ++i) {
        const std::string_view option(argv[i]);
        const auto value = [&]() -> std::string_view {
            if (++i == argc || !argv[i][0]) throw std::invalid_argument("missing option value");
            return argv[i];
        };
        if (option == "--hidden") hidden = true;
        else if (option == "--solid-preparation") {
            if (compareSolids) throw std::invalid_argument("duplicate solid preparation choice");
            const auto mode = value();
            if (mode == "requests") solidStrategy = OpaqueSolidPreparationStrategy::ExperimentalRequests;
            else if (mode == "demand") solidStrategy = OpaqueSolidPreparationStrategy::CompiledDemand;
            else if (mode != "eager") throw std::invalid_argument("expected eager, requests or demand");
            compareSolids = true;
        } else if (option == "--frames") {
            if (frameLimit != 0U) throw std::invalid_argument("duplicate frame limit");
            const auto text = value();
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), frameLimit);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || frameLimit == 0U)
                throw std::invalid_argument("expected a positive frame count");
        } else if (option == "--ordinary-opaque-artifacts" || option == "--mesh-shader-artifacts" ||
                   option == "--mesh-sky-post-artifacts") {
            if (!artifactManifest.empty()) throw std::invalid_argument("duplicate artifact export");
            artifactManifest = value();
            if (option == "--mesh-shader-artifacts") artifactScope = ArtifactScope::Mesh;
            else if (option == "--mesh-sky-post-artifacts") artifactScope = ArtifactScope::MeshSkyPost;
        } else throw std::invalid_argument("unknown option; see --help");
    }
    if (compareSolids && frameLimit == 0U) frameLimit = 6;
    vk::Context::CreateInfo contextInfo{};
    contextInfo.width = 1280;
    contextInfo.height = 720;
    contextInfo.title = "mGFX - layered terrain";
    contextInfo.windowVisible = artifactManifest.empty() && !hidden;
#ifdef MGFX_DEMO_SHADER_BIN_DIR
    contextInfo.shaderBinaryDirectory = MGFX_DEMO_SHADER_BIN_DIR;
#endif
    vk::Context context(contextInfo);
    vk::Swapchain swapchain(context);
    vk::FrameLoop loop(context, swapchain);
    Engine::Config config{};
    config.quality = RenderQuality::standard();
    config.quality.bloomEnabled = false;
    config.quality.shadowsEnabled = false;
    config.quality.shadowAtlasEnabled = false;
    config.quality.textOverlayEnabled = false;
    config.maxCullingDrawsPerFrame = 0;
    config.meshRecipes.enabled = true;
    config.meshRecipes.terrainLayers = true;
    // This consumer draws canonical opaque terrain only. Keep the ordinary
    // alpha-mask family empty without changing shadow/reflection mask policy.
    config.meshRecipes.selectOpaqueAlphaMaskRecipes = true;
    config.meshRecipes.maxNewOpaqueAlphaMaskPipelines = 0;
    // One full-layout, single-sided solid lane owns CorePbr + ExtendedPbr.
    config.meshRecipes.selectOpaqueSolidRecipes = true;
    config.meshRecipes.opaqueSolidRecipeLanes = 0x1U;
    config.meshRecipes.maxNewOpaqueSolidPipelines = 2;
    if (compareSolids) {
        // Both comparison scenes switch to a double-sided material after two
        // submitted frames. Eager builds the final declaration at startup;
        // A/B start with the single-sided lane and explicitly add the other.
        config.quality.translucentEnabled = false;
        config.meshRecipes.opaqueSolidRecipeLanes = 0x3U;
        config.meshRecipes.maxNewOpaqueSolidPipelines = 4;
        config.meshRecipes.opaqueSolidPreparation = solidStrategy;
        if (solidStrategy != OpaqueSolidPreparationStrategy::DeclaredGeneration)
            config.meshRecipes.initialOpaqueSolidRecipeLanes = 0x1U;
    }
    config.validateShaderContract = true;
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(context, swapchain, loop, config);
    if (!artifactManifest.empty()) {
        std::ofstream out(artifactManifest, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("Could not open shader artifact manifest");
        const auto write = [&out](const auto& artifacts) {
            out << "# Native pipeline slots: " << artifacts.pipelineCount << '\n';
            for (const auto& path : artifacts.paths) out << path << '\n';
        };
        if (artifactScope == ArtifactScope::MeshSkyPost) {
            out << "# Current main/reflection mesh, scene sky and final post only; other renderer artifacts are required.\n";
            write(engine.meshSkyPostShaderArtifacts());
        } else if (artifactScope == ArtifactScope::Mesh) {
            out << "# Currently committed main/reflection MeshPass owners; other renderer artifacts are required.\n";
            write(engine.meshShaderArtifacts());
        } else {
            out << "# Ordinary main opaque solid/mask family only; other renderer artifacts are required.\n";
            write(engine.ordinaryOpaqueShaderArtifacts());
        }
        out.close();
        if (!out) throw std::runtime_error("Could not write shader artifact manifest");
        engine.waitIdle();
        return 0;
    }

    // Soil is the base family; the other three families use the nine typed
    // terrain roles. These 1x1 images are authored and uploaded only once.
    constexpr std::array<std::array<Pixel, 3>, 4> pixels{{
        {{{{78, 43, 22, 255}}, {{128, 128, 255, 255}}, {{255, 210, 0, 255}}}},
        {{{{220, 151, 64, 255}}, {{153, 128, 252, 255}}, {{255, 190, 0, 255}}}},
        {{{{75, 103, 155, 255}}, {{108, 147, 252, 255}}, {{255, 160, 0, 255}}}},
        {{{{45, 176, 67, 255}}, {{128, 157, 252, 255}}, {{255, 225, 0, 255}}}},
    }};
    std::array<std::array<std::shared_ptr<const vk::Image>, 3>, 4> images;
    for (std::size_t family = 0; family < images.size(); ++family)
        for (std::size_t channel = 0; channel < images[family].size(); ++channel)
            images[family][channel] = solidImage(context, pixels[family][channel]);

    pbr::Material material{};
    material.roughness = 1.0f; // MRAO supplies the authored roughness.
    MaterialOwner owner;
    owner.library = engine.materials();
    owner.handle = owner.library->createUniqueMaterial(material);
    std::array<MaterialImageBinding, 12> bindings{};
    constexpr std::array<std::uint32_t, 3> baseBindings{
        pbr::kAlbedoBinding, pbr::kNormalBinding, pbr::kMraoBinding};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        auto& binding = bindings[channel];
        binding.binding = baseBindings[channel];
        binding.image = images[0][channel]->descriptorInfo();
        binding.owner = images[0][channel];
        if (channel == 1) binding.normalEncoding = NormalMapEncoding::Rgba8Mean;
    }
    for (std::size_t family = 0; family < 3; ++family) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const auto roleIndex = family * 3 + channel;
            auto& binding = bindings[3 + roleIndex];
            binding.binding = pbr::kEmissiveBinding + static_cast<std::uint32_t>(roleIndex);
            binding.image = images[family + 1][channel]->descriptorInfo();
            binding.owner = images[family + 1][channel];
            binding.terrainLayer = static_cast<TerrainLayerRole>(roleIndex + 1);
            if (channel == 1) binding.normalEncoding = NormalMapEncoding::Rgba8Mean;
        }
    }
    owner.library->updateMaterialImageBindings(owner.handle, bindings);
    if (!owner.library->hasTerrainLayers(owner.handle))
        throw std::runtime_error("layered terrain material was not admitted");
    MaterialOwner doubleSidedOwner;
    if (compareSolids) {
        auto doubleSidedMaterial = material;
        doubleSidedMaterial.doubleSided = true;
        doubleSidedOwner.library = owner.library;
        doubleSidedOwner.handle = owner.library->createUniqueMaterial(doubleSidedMaterial);
        owner.library->updateMaterialImageBindings(doubleSidedOwner.handle, bindings);
        if (!owner.library->hasTerrainLayers(doubleSidedOwner.handle))
            throw std::runtime_error("double-sided terrain material was not admitted");
    }
    auto mesh = makePatches(context);

    pbr::LightSourceRegistry lights{};
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = math::vec3(-0.4f, -1.0f, -0.3f);
    lights.slots[0].color = math::vec3(1.0f, 0.96f, 0.88f);
    lights.slots[0].radiance = 3.0f;
    engine.setLights(lights);
    const Camera camera{.eye = math::vec3(0.0f, 6.5f, 7.0f),
                        .target = math::vec3(0.0f),
                        .fovYRad = math::radians(45.0f)};
    auto activeMaterial = owner.handle;
    bool switched = false;
    std::uint32_t submitted = 0;
    const auto start = std::chrono::steady_clock::now();
    try {
        while (!context.shouldClose() && (frameLimit == 0U || submitted < frameLimit) &&
               (frameLimit == 0U || std::chrono::steady_clock::now() - start < std::chrono::seconds(10))) {
            context.pollEvents();
            if (compareSolids && !switched && submitted >= 2U) {
                if (solidStrategy != OpaqueSolidPreparationStrategy::DeclaredGeneration) {
                    const auto prepared = engine.prepareOpaqueSolidRecipes(0x2U, 2U);
                    if (prepared.status != MeshRecipeStatus::Ready)
                        throw std::runtime_error("cold solid preparation: " + prepared.diagnostic);
                    std::printf("[terrain] cold solid strategy=%s new=%u ready=0x%x\n",
                        solidStrategy == OpaqueSolidPreparationStrategy::ExperimentalRequests ? "requests" : "demand",
                        prepared.newPipelines, prepared.readyLanes);
                }
                activeMaterial = doubleSidedOwner.handle;
                switched = true;
            }
            const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
                if (!draw.tryDrawMesh(mesh, activeMaterial, math::mat4(1.0f), math::vec4(1.0f),
                                      pbr::RenderMode::Full, pbr::kFeatureFlagLayeredTerrain))
                    throw std::runtime_error("terrain draw admission failed");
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
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "[mgfx terrain_layers demo] %s\n", error.what());
    return 1;
}
