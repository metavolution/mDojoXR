#include "Recipe.h"
#include "TexturedGeometry.h"
#include "mgfx/Engine.h"
#include "mgfx/nature/ProceduralMaterialBake.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Instance.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr std::uint32_t kMaterialExtent=512;
struct TemporalObservation {
    std::uint64_t submission=0;
    std::uint32_t rejectionMask=0;
    bool viewPredecessor=false;
};
bool writeTemporalIdentity(const std::string& path,bool enabled,std::uint64_t revision,
                           std::uint64_t epoch,std::uint64_t submission,
                           const std::array<mgfx::TemporalObjectId,4>& identities,
                           const std::array<TemporalObservation,16>& observations) {
    std::ofstream out(path+".temporal.txt");
    out << "scope=recorded admission; not evidence of display or sampled temporal history\n"
        << "temporal_instances=" << (enabled ? 1 : 0) << "\nsubmission=" << submission << '\n';
    if (enabled) {
        out << "object_ids=";
        for (std::size_t i=0;i<identities.size();++i) out << (i ? "," : "") << identities[i].value;
        out << "\nobject_revision=" << revision << "\nview_epoch=" << epoch << '\n';
        const auto it=std::find_if(observations.begin(),observations.end(),
            [submission](const auto& v) { return v.submission && v.submission==submission; });
        if (it==observations.end()) out << "admission=unavailable\n";
        else out << "admission=recorded\ndraw_admission=accepted\nrejection_mask=" << it->rejectionMask
                 << "\nview_predecessor=" << it->viewPredecessor << '\n';
    }
    out.close(); return bool(out);
}
struct MaterialValues {
    mgfx::nature::SurfaceMaterialRecipe recipe;
    float roughness=0.85f; // Multiplicative PBR factor over baked roughness.
};
struct MaterialEdit {
    std::optional<std::uint32_t> seed;
    std::optional<float> tile,grain,hue,roughness,wetness;
    [[nodiscard]] bool any() const { return seed || tile || grain || hue || roughness || wetness; }
    void apply(MaterialValues& v) const {
        if (seed) v.recipe.seed=*seed;
        if (tile) v.recipe.tileMeters=*tile;
        if (grain) v.recipe.grainMeters=*grain;
        if (hue) v.recipe.hue=*hue;
        if (roughness) v.roughness=*roughness;
        if (wetness) v.recipe.wetness=*wetness;
    }
};
std::string materialError(const MaterialValues& v) {
    auto error=mgfx::nature::validateMaterialRecipe(v.recipe);
    if (!error.empty()) return error;
    if (!std::isfinite(v.roughness) || v.roughness<0.f || v.roughness>1.f)
        return "roughness factor must be finite and in [0,1]";
    return {};
}
struct MaterialOwner {
    mgfx::MaterialLibrary* library=nullptr;
    mgfx::MaterialHandle handle=mgfx::kInvalidMaterial;
    std::shared_ptr<const mgfx::nature::SurfaceMaterialImages> images;
    MaterialValues values;
    std::uint64_t revision=0;
    ~MaterialOwner() { if (library && handle!=mgfx::kInvalidMaterial) library->releaseMaterial(handle); }
};
std::unique_ptr<MaterialOwner> prepareMaterial(mgfx::Engine& engine,
                                               const MaterialValues& values, std::uint64_t revision,
                                               std::shared_ptr<const mgfx::nature::SurfaceMaterialImages> images) {
    auto next=std::make_unique<MaterialOwner>();
    next->library=engine.materials(); next->values=values; next->revision=revision;
    next->images=std::move(images);
    mgfx::pbr::Material pbr{}; pbr.baseColorFactor=mgfx::math::vec4(1.f);
    pbr.metallic=0.f; pbr.roughness=values.roughness;
    next->handle=next->library->createUniqueMaterial(pbr);
    next->library->updateMaterialImageBindings(next->handle,mgfx::nature::materialBindings(*next->images));
    return next;
}
bool sameMaterial(const MaterialValues& a, const MaterialValues& b) {
    return a.recipe==b.recipe && a.roughness==b.roughness;
}
bool writeMaterialIdentity(const std::string& path,const MaterialValues& v,
                           std::uint64_t revision,std::uint64_t submission) {
    std::ofstream out(path+".material.txt");
    out.precision(9);
    out << "scope=selected material held through capture; submission is not display confirmation\n"
        << "revision=" << revision << "\nsubmission=" << submission
        << "\ngenerator_version=" << v.recipe.generatorVersion << "\nfamily=rock\nseed=" << v.recipe.seed
        << "\nextent=" << kMaterialExtent << "\ntile_meters=" << v.recipe.tileMeters
        << "\ngrain_meters=" << v.recipe.grainMeters << "\nhue=" << v.recipe.hue
        << "\nroughness_factor=" << v.roughness << "\nwetness=" << v.recipe.wetness << '\n';
    out.close(); return bool(out);
}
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

bool writeMeshIdentity(const std::string& path, const mgfx::MeshRecipeReport& report,
                       std::uint64_t submission) {
    std::ofstream out(path + ".mesh.txt");
    out << "mesh_family_generation=" << report.literalGeneration << '\n'
        << "submission=" << submission << '\n';
    // This example records one canonical, single-sided opaque mesh.
    const auto it = std::find_if(report.main.shaders.begin(), report.main.shaders.end(), [](const auto& e) {
        return e.surface == mgfx::MeshRecipeSurface::Opaque && !e.doubleSided &&
            !e.compact && !e.waterVertex && !e.reflectionClip && e.loadedIdentityVerified;
    });
    if (report.main.status != mgfx::MeshRecipeStatus::Ready || it == report.main.shaders.end()) {
        out << "selected_mesh_shader_identity=unavailable\n";
    } else {
        constexpr char hex[] = "0123456789abcdef";
        const auto module = [&](const char* label, const std::string& file,
                                const mgfx::ShaderModuleContentIdentity& id) {
            out << label << "_path=" << file << '\n' << label << "_bytes=" << id.byteCount << '\n'
                << label << "_sha256=";
            for (const auto byte : id.sha256) out << hex[byte >> 4U] << hex[byte & 15U];
            out << '\n';
        };
        module("vertex", it->vertexPath, it->shaders.vertex);
        module("fragment", it->fragmentPath, it->shaders.fragment);
    }
    out.close();
    return bool(out);
}
}

int main(int argc, char** argv) try {
    nature_example::Recipe recipe;
    MaterialEdit initialMaterial, timedMaterial;
    double seconds = 0, captureAt = 5, reloadAt = -1, materialEditAt = -1;
    std::string capture, shaderDirectory;
    bool literalAuthoring = false, temporalInstances = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            std::cout << "nature_native [--seed N] [--variant 0..2] [--seconds N] "
                         "[--capture FILE.ppm --capture-at N] [--shader-dir DIR] "
                         "[--literal-authoring --reload-at N] [--temporal-instances]\n"
                         "[--material-seed N] [--material-tile M] [--material-grain M] "
                         "[--material-hue 0..1] [--material-roughness 0..1] [--material-wetness 0..1]\n"
                         "[--material-edit-at N] [--edit-seed N] [--edit-tile M] [--edit-grain M] "
                         "[--edit-hue 0..1] [--edit-roughness 0..1] [--edit-wetness 0..1]\n"
                         "Arrows orbit; [/] grain, comma/period hue, -/= roughness, N seed; "
                         "9 decreases/0 increases wetness; "
                         "space captures, R reloads qualified literals, Escape exits.\n";
            return 0;
        }
        if (arg == "--literal-authoring") { literalAuthoring = true; continue; }
        if (arg == "--temporal-instances") { temporalInstances = true; continue; }
        if (++i >= argc) throw std::runtime_error("missing option value");
        const std::string_view value(argv[i]);
        if (arg == "--seed" && number(value, recipe.seed)) continue;
        if (arg == "--variant" && number(value, recipe.variant) && recipe.variant >= 0 && recipe.variant <= 2) continue;
        if (arg == "--seconds" && number(value, seconds) && std::isfinite(seconds) && seconds > 0) continue;
        if (arg == "--capture-at" && number(value, captureAt) && std::isfinite(captureAt) && captureAt >= 0) continue;
        if (arg == "--reload-at" && number(value, reloadAt) && std::isfinite(reloadAt) && reloadAt >= 0) continue;
        if (arg == "--material-edit-at" && number(value, materialEditAt) && std::isfinite(materialEditAt) && materialEditAt >= 0) continue;
        const auto parseEdit=[&](MaterialEdit& edit,std::string_view prefix) {
            std::uint32_t integer=0; float real=0.f;
            if (arg==std::string(prefix)+"seed" && number(value,integer)) { edit.seed=integer; return true; }
            if (arg==std::string(prefix)+"tile" && number(value,real)) { edit.tile=real; return true; }
            if (arg==std::string(prefix)+"grain" && number(value,real)) { edit.grain=real; return true; }
            if (arg==std::string(prefix)+"hue" && number(value,real)) { edit.hue=real; return true; }
            if (arg==std::string(prefix)+"roughness" && number(value,real)) { edit.roughness=real; return true; }
            if (arg==std::string(prefix)+"wetness" && number(value,real)) { edit.wetness=real; return true; }
            return false;
        };
        if (parseEdit(initialMaterial,"--material-") || parseEdit(timedMaterial,"--edit-")) continue;
        if (arg == "--shader-dir" && !value.empty()) { shaderDirectory = value; continue; }
        if (arg == "--capture" && !value.empty()) { capture = value; continue; }
        throw std::runtime_error("invalid option or value: " + std::string(arg));
    }
    if (!capture.empty() && seconds > 0 && captureAt >= seconds)
        throw std::runtime_error("capture time must precede shutdown");
    if (reloadAt >= 0 && (!literalAuthoring || (seconds > 0 && reloadAt >= seconds)))
        throw std::runtime_error("timed reload requires literal authoring and must precede shutdown");
    if ((materialEditAt>=0)!=timedMaterial.any() || (seconds>0 && materialEditAt>=seconds))
        throw std::runtime_error("timed material edit requires a time, values, and a time before shutdown");

    using namespace mgfx;
    const auto source = nature_example::unwrapRockSeam(nature_example::build(recipe));
    std::vector<vk::Vertex> vertices;
    vertices.reserve(source.vertices.size());
    for (const auto& v : source.vertices) {
        vk::Vertex d{};
        d.position = {v.p.x, v.p.y, v.p.z};
        d.normal = {v.n.x, v.n.y, v.n.z};
        d.uv = {v.uv.x, v.uv.y};
        d.color = {v.c.x, v.c.y, v.c.z, v.alpha};
        const auto t = nature_example::rockTangent(v);
        d.tangent = {t.x, t.y, t.z, 1};
        vertices.push_back(d);
    }
    auto indices = source.indices;
    // mGFX raster winding is opposite the source's outward-normal convention.
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);

    vk::Context::CreateInfo contextInfo{};
    contextInfo.title = "mGFX nature geometry";
#ifdef MGFX_NATURE_SHADER_DIR
    contextInfo.shaderBinaryDirectory = MGFX_NATURE_SHADER_DIR;
#endif
    if (!shaderDirectory.empty()) contextInfo.shaderBinaryDirectory = shaderDirectory;
    vk::Context ctx(contextInfo);
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    Engine::Config config{};
    config.validateShaderContract = true;
    if (temporalInstances) {
        config.quality.antialiasingTAA=true;
        config.temporalInstancesEnabled=true;
    }
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    if (literalAuthoring) {
        config.meshRecipes.enabled = true;
        config.meshRecipes.literalAuthoring = true;
    }
    Engine engine(ctx, swap, loop, config);
    // Allocate once per logical object. Never recycle an ID for a different
    // object; the revision covers changes to its representation instead.
    std::array<TemporalObjectId,4> objectIdentities{};
    if (temporalInstances) for (auto& identity:objectIdentities) identity=engine.allocateTemporalObjectId();
    auto mesh=std::make_shared<vk::Mesh>(ctx, vertices, indices);
    MaterialValues initial;
    initial.recipe.family=nature::MaterialFamily::Rock; initial.recipe.seed=recipe.seed;
    initialMaterial.apply(initial);
    if (const auto error=materialError(initial); !error.empty()) throw std::invalid_argument(error);
    auto initialImages=nature::bakeMaterial(ctx,initial.recipe,kMaterialExtent);
    auto activeMaterial=prepareMaterial(engine,initial,1,std::move(initialImages));
    // The application owns desired values separately from the selected material.
    // Revision zero means no generation is wanted; an older flight may remain.
    MaterialValues desiredMaterial=initial;
    std::optional<nature::MaterialBaker> materialBaker;
    std::uint64_t desiredBakeRevision=0;
    double nextBakeAttemptTime=0.0;
    std::uint64_t temporalRevision=1;
    const auto advanceTemporalRevision=[&] {
        if (temporalRevision==std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("temporal representation revision exhausted");
        ++temporalRevision;
    };
    std::cout << "rock material selected revision=1 generator=" << initial.recipe.generatorVersion
              << " seed=" << initial.recipe.seed << " tile=" << initial.recipe.tileMeters
              << " grain=" << initial.recipe.grainMeters << " hue=" << initial.recipe.hue
              << " roughness-factor=" << initial.roughness << " wetness=" << initial.recipe.wetness << '\n';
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

    const auto start = std::chrono::steady_clock::now();
    auto previous = start;
    float yaw = 0.6f, elevation = 0.35f;
    bool spaceWasDown = false, reloadWasDown = false, requested = false, captureFailed = false;
    bool capturePending = false, timedReloadAttempted = false, timedReloadFailed = false;
    bool timedMaterialAttempted=false,timedMaterialFailed=false;
    std::optional<MaterialValues> timedMaterialPending;
    // The orbit is continuous. A future camera/scene cut must increment this.
    constexpr std::uint64_t temporalViewEpoch=1;
    std::array<TemporalObservation,16> temporalObservations{};
    std::size_t nextTemporalObservation=0;
    constexpr int materialKeys[]={GLFW_KEY_LEFT_BRACKET,GLFW_KEY_RIGHT_BRACKET,GLFW_KEY_COMMA,
        GLFW_KEY_PERIOD,GLFW_KEY_MINUS,GLFW_KEY_EQUAL,GLFW_KEY_N,GLFW_KEY_9,GLFW_KEY_0};
    std::array<bool,std::size(materialKeys)> materialKeysDown{};
    auto* window = ctx.window().glfw();
    // A candidate becomes visible only after its images and private bindings
    // are complete. The previous material remains valid for frozen frames.
    const auto publishMaterial=[&](const MaterialValues& values,
                                   std::shared_ptr<const nature::SurfaceMaterialImages> images) {
        if (activeMaterial->revision==std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("material revision exhausted");
        if (temporalInstances && temporalRevision==std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("temporal representation revision exhausted");
        auto next=prepareMaterial(engine,values,activeMaterial->revision+1,std::move(images));
        if (temporalInstances) advanceTemporalRevision();
        auto old=std::move(activeMaterial);
        activeMaterial=std::move(next);
        if (materialBaker && old->images!=activeMaterial->images)
            materialBaker->recycle(std::move(old->images));
        std::cout << "rock material selected revision=" << activeMaterial->revision
                  << " generator=" << values.recipe.generatorVersion << " seed=" << values.recipe.seed
                  << " tile=" << values.recipe.tileMeters << " grain=" << values.recipe.grainMeters
                  << " hue=" << values.recipe.hue << " roughness-factor=" << values.roughness
                  << " wetness=" << values.recipe.wetness << '\n';
        if (timedMaterialPending && sameMaterial(*timedMaterialPending,values))
            timedMaterialPending.reset();
    };
    const auto harvestMaterial=[&](std::optional<nature::MaterialBaker::Generation> generation) {
        if (!generation) return;
        if (generation->revision==desiredBakeRevision && generation->recipe==desiredMaterial.recipe &&
            !sameMaterial(desiredMaterial,activeMaterial->values)) {
            publishMaterial(desiredMaterial,std::move(generation->images));
            desiredBakeRevision=0;
        } else {
            materialBaker->recycle(std::move(generation->images));
        }
    };
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - start).count();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - previous).count());
        previous = now;
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) break;
        const bool reloadKey = glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS;
        const bool timedReload = reloadAt >= 0 && !timedReloadAttempted && elapsed >= reloadAt;
        if (literalAuthoring && !capturePending && (timedReload || (reloadKey && !reloadWasDown))) {
            const auto began = std::chrono::steady_clock::now();
            const auto result = engine.reloadMeshShaderLiterals();
            if (temporalInstances && result.status==MeshRecipeStatus::Ready) advanceTemporalRevision();
            now = std::chrono::steady_clock::now();
            elapsed = std::chrono::duration<double>(now - start).count();
            const char* status = result.status == MeshRecipeStatus::Ready ? "ready" :
                result.status == MeshRecipeStatus::Pending ? "pending" : "refused";
            std::cout << "mesh literal reload " << status << " generation=" << result.generation
                      << " retire-after=" << result.retireAfterSubmission
                      << " duration-ms=" << std::chrono::duration<double, std::milli>(now - began).count()
                      << " diagnostic=" << result.diagnostic << '\n';
            if (timedReload) { timedReloadAttempted = true; timedReloadFailed = result.status != MeshRecipeStatus::Ready; }
        }
        reloadWasDown = reloadKey;
        const bool timedEdit=materialEditAt>=0 && !timedMaterialAttempted && elapsed>=materialEditAt;
        MaterialValues edited=desiredMaterial;
        bool materialChange=false;
        if (timedEdit && !capturePending) { timedMaterial.apply(edited); materialChange=true; }
        for (std::size_t i=0;i<std::size(materialKeys);++i) {
            const bool down=glfwGetKey(window,materialKeys[i])==GLFW_PRESS;
            const bool pressed=down && !materialKeysDown[i] && !capturePending;
            materialKeysDown[i]=down;
            if (!pressed) continue;
            materialChange=true;
            switch (i) {
            case 0: edited.recipe.grainMeters*=.8f; break;
            case 1: edited.recipe.grainMeters*=1.25f; break;
            case 2: edited.recipe.hue=std::max(0.f,edited.recipe.hue-.05f); break;
            case 3: edited.recipe.hue=std::min(1.f,edited.recipe.hue+.05f); break;
            case 4: edited.roughness=std::max(0.f,edited.roughness-.05f); break;
            case 5: edited.roughness=std::min(1.f,edited.roughness+.05f); break;
            case 6: ++edited.recipe.seed; break;
            case 7: edited.recipe.wetness=std::max(0.f,edited.recipe.wetness-.05f); break;
            case 8: edited.recipe.wetness=std::min(1.f,edited.recipe.wetness+.05f); break;
            }
        }
        if (materialChange) {
            bool accepted=false;
            const auto revisionBeforeEdit=activeMaterial->revision;
            auto requestedRevision=desiredBakeRevision;
            try {
                if (const auto error=materialError(edited); !error.empty()) throw std::invalid_argument(error);
                if (edited.recipe!=activeMaterial->values.recipe && edited.recipe!=desiredMaterial.recipe) {
                    if (!materialBaker) materialBaker.emplace(ctx,nature::MaterialBaker::Config{.extent=kMaterialExtent});
                    // A previous generation of this recipe may have been discarded.
                    requestedRevision=materialBaker->request(edited.recipe);
                }
                accepted=true;
            } catch (const vk::VulkanError& error) {
                if (error.result()==VK_ERROR_DEVICE_LOST || error.result()==VK_ERROR_SURFACE_LOST_KHR) throw;
                std::cerr << "rock material refused: " << error.what() << '\n';
            } catch (const std::exception& error) {
                std::cerr << "rock material refused: " << error.what() << '\n';
            }
            if (accepted && !sameMaterial(edited,desiredMaterial)) {
                if (edited.recipe==activeMaterial->values.recipe) {
                    if (!sameMaterial(edited,activeMaterial->values))
                        publishMaterial(edited,activeMaterial->images);
                    requestedRevision=0;
                }
                if (timedMaterialPending) {
                    std::cerr << "timed material edit superseded before publication\n";
                    timedMaterialPending.reset();
                    timedMaterialFailed=true;
                }
                desiredMaterial=edited;
                desiredBakeRevision=requestedRevision;
            }
            if (timedEdit) {
                timedMaterialAttempted=true;
                if (!accepted) timedMaterialFailed=true;
                else if (!sameMaterial(desiredMaterial,activeMaterial->values)) timedMaterialPending=desiredMaterial;
                else if (activeMaterial->revision==revisionBeforeEdit)
                    std::cout << "timed material edit already selected\n";
            }
        }
        if (materialBaker && !capturePending) {
            // Fence and publication errors are outside the retryable submit path.
            harvestMaterial(materialBaker->poll(nature::MaterialBaker::SubmissionPolicy::Defer));
            if (desiredBakeRevision && elapsed>=nextBakeAttemptTime &&
                materialBaker->status().inFlightRevision==0) {
                std::optional<nature::MaterialBaker::Generation> generation;
                try {
                    generation=materialBaker->poll(nature::MaterialBaker::SubmissionPolicy::Allow);
                } catch (const vk::VulkanError& error) {
                    if (error.result()!=VK_ERROR_OUT_OF_HOST_MEMORY &&
                        error.result()!=VK_ERROR_OUT_OF_DEVICE_MEMORY) throw;
                    nextBakeAttemptTime=std::chrono::duration<double>(
                        std::chrono::steady_clock::now()-start).count()+1.0;
                    std::cerr << "rock material bake deferred for 1 s: " << error.what() << '\n';
                }
                harvestMaterial(std::move(generation));
            }
        }
        yaw += dt * (float(glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS) - float(glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS));
        elevation = std::clamp(elevation + dt * (float(glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS) - float(glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS)), -1.1f, 1.1f);
        const bool space = glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS;
        const bool automatic = !capture.empty() && !requested && elapsed >= captureAt &&
            sameMaterial(desiredMaterial,activeMaterial->values);
        if (!capturePending && ((space && !spaceWasDown) || automatic)) {
            const auto path = capture.empty() ? std::string("nature-capture.ppm") : capture;
            const auto meshReport = engine.meshRecipeReport();
            const auto materialValues=activeMaterial->values;
            const auto materialRevision=activeMaterial->revision;
            const auto selectedTemporalRevision=temporalRevision;
            const auto selectedIdentities=objectIdentities;
            const auto admission = loop.requestCaptureOutcome([&, path, elapsed, meshReport, materialValues, materialRevision, selectedTemporalRevision, selectedIdentities](const vk::CaptureOutcome& outcome) {
                capturePending = false;
                try {
                    if (outcome.status != vk::CaptureStatus::Completed || !writePpm(path, outcome.image)) {
                        std::cerr << "capture failed: " << path << '\n'; captureFailed = true; return;
                    }
                    if (!writeMeshIdentity(path, meshReport, outcome.submissionSerial)) {
                        std::cerr << "mesh identity capture failed: " << path << '\n'; captureFailed = true; return;
                    }
                    if (!writeMaterialIdentity(path,materialValues,materialRevision,outcome.submissionSerial)) {
                        std::cerr << "material identity capture failed: " << path << '\n'; captureFailed = true; return;
                    }
                    if (!writeTemporalIdentity(path,temporalInstances,selectedTemporalRevision,temporalViewEpoch,
                                               outcome.submissionSerial,selectedIdentities,temporalObservations)) {
                        std::cerr << "temporal identity capture failed: " << path << '\n'; captureFailed = true; return;
                    }
                    std::cout << "capture requested at " << elapsed << " s; submission " << outcome.submissionSerial << " -> " << path << '\n';
                } catch (...) {
                    // FrameLoop contains callback exceptions; retain the failure
                    // in this application's exit outcome before it does so.
                    captureFailed = true;
                    throw;
                }
            });
            if (admission == vk::CaptureAdmission::Accepted) {
                capturePending = true;
                if (automatic) requested = true;
            }
        }
        spaceWasDown = space;
        const float cameraDistance=temporalInstances ? 4.8f : 4.f;
        Camera camera{.eye = math::vec3(cameraDistance * std::cos(elevation) * std::sin(yaw), 0.5f + cameraDistance * std::sin(elevation), cameraDistance * std::cos(elevation) * std::cos(yaw)),
                      .target = math::vec3(0, 0.5f, 0), .fovYRad = math::radians(45.0f)};
        DeformationFrameIntent frameIntent{};
        if (temporalInstances) frameIntent.temporalViewEpoch=temporalViewEpoch;
        const auto outcome=engine.runFrame(camera, [&](Drawable& draw) {
            if (!temporalInstances) { draw.draw(*mesh,activeMaterial->handle,math::mat4(1.f)); return; }
            std::array<vk::InstanceData,4> instances{};
            auto identities=objectIdentities;
            for (std::size_t i=0;i<instances.size();++i) {
                const double phase=elapsed*.65+double(i)*1.3;
                const float x=(i%2 ? .62f : -.62f)+.14f*float(std::sin(phase));
                const float z=(i/2 ? .60f : -.60f)+.12f*float(std::cos(phase*.8));
                auto model=glm::translate(math::mat4(1.f),math::vec3(x,0.f,z));
                model=glm::rotate(model,.25f*float(std::sin(phase)),math::vec3(0.f,1.f,0.f));
                instances[i].model=glm::scale(model,math::vec3(.45f));
                identities[i].revision=temporalRevision;
            }
            if (!draw.tryDrawTemporalInstances(mesh,activeMaterial->handle,instances,identities))
                throw std::runtime_error("temporal instance draw admission failed");
        },{},frameIntent);
        if (temporalInstances && vk::frameOutcomeSubmitted(outcome)) {
            temporalObservations[nextTemporalObservation++%temporalObservations.size()]={
                engine.lastRenderSubmissionObservation().submissionSerial,
                engine.lastTemporalHistoryAdmission().rejectionMask,
                engine.lastTemporalViewPredecessorValid()};
        }
        if (seconds > 0 && elapsed >= seconds) break;
    }
    if (loop.finishCaptures() != VK_SUCCESS) throw std::runtime_error("capture retirement failed");
    engine.waitIdle();
    if (timedMaterialPending) std::cerr << "timed material edit was not published before exit\n";
    if ((!capture.empty() && !requested) || captureFailed ||
        (reloadAt >= 0 && (!timedReloadAttempted || timedReloadFailed)) ||
        (materialEditAt>=0 && (!timedMaterialAttempted || timedMaterialFailed || timedMaterialPending))) return 1;
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "nature example: %s\n", e.what());
    return 1;
}
