// Runs the extracted Engine transaction against bounded host-side owners.
#include "mgfx/MeshRecipeReport.h"
#include "mgfx/SubmissionRetirementQueue.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mgfx {
namespace vk {
struct VulkanError : std::runtime_error {
    VkResult value;
    VulkanError(VkResult result, const char* message) : std::runtime_error(message), value(result) {}
    VkResult result() const noexcept { return value; }
};
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
    SubmissionCompletionPoll poll = SubmissionCompletionPoll::Pending;
    bool active = false;
    std::uint64_t submitted = 41, completed = 17;
    bool frameActive() const { return active; }
    std::uint64_t lastSubmittedSerial() const { return submitted; }
    std::uint64_t completedSubmissionSerial() const { return completed; }
    SubmissionCompletionPoll pollSubmissionCompletion(std::uint64_t) { return poll; }
};
}

static std::vector<std::string> events;
struct MeshPass {
    enum class RecipeReadiness { Ready, Pending, Refused };
    struct RecipeRequest {
        MeshRecipeSurface surface = MeshRecipeSurface::Opaque;
        bool doubleSided = false, compact = false, waterVertex = false, reflectionClip = false;
    };
    struct RecipeEvidence {
        std::string vertexPath, fragmentPath;
        GraphicsShaderContentIdentity shaders{};
        RecipeRequest request{};
        bool loadedIdentityVerified = false, replacementRequired = false;
        bool terrainLayers = false;
    };
    struct RecipePreparation {
        RecipeReadiness readiness = RecipeReadiness::Ready;
        bool contentChanged = false;
        std::uint32_t newPipelines = 0;
        std::vector<RecipeEvidence> recipes;
        std::string diagnostic;
    };
    struct LiteralReloadPlan { RecipePreparation preparation; };
    std::string name;
    LiteralReloadPlan plan;
    bool failBuild = false;
    int version = 1;
    explicit MeshPass(std::string n) : name(std::move(n)) {}
    LiteralReloadPlan inspectLiteralReload() const {
        events.push_back("inspect " + name);
        return plan;
    }
    std::unique_ptr<MeshPass> buildLiteralReload(const LiteralReloadPlan&) const {
        events.push_back("build " + name);
        if (failBuild) throw std::runtime_error("injected build failure");
        auto candidate = std::make_unique<MeshPass>(name + " candidate");
        candidate->version = 2;
        return candidate;
    }
    void swapLiteralReloadPipelines(MeshPass& candidate) noexcept {
        events.push_back("swap " + name);
        std::swap(version, candidate.version);
    }
};
struct PlanarReflectionPass {
    MeshPass mesh{"reflection"};
    MeshPass& meshPassForRecipePreparation() noexcept { return mesh; }
};
struct Engine {
    struct Config { MeshRecipeCapabilities meshRecipes; } m_cfg;
    struct RebuildState { bool blocked = true; void clear() noexcept { blocked = false; } } m_renderTargetRebuildState;
    struct TargetState { bool blocked = true; void clearBlockedRequest() noexcept { blocked = false; } } m_sceneTargets;
    vk::FrameLoop* m_loop;
    std::unique_ptr<MeshPass> m_meshPass = std::make_unique<MeshPass>("main");
    std::unique_ptr<PlanarReflectionPass> m_planarReflectionPass = std::make_unique<PlanarReflectionPass>();
    MeshRecipeReport m_meshRecipeReport;
    SubmissionRetirementQueue<std::shared_ptr<const void>> m_retiredMeshLiteralFamilies;
    explicit Engine(vk::FrameLoop& loop) : m_loop(&loop) {
        m_cfg.meshRecipes.enabled = true;
        m_cfg.meshRecipes.literalAuthoring = true;
        m_cfg.meshRecipes.planarReflection = true;
        m_cfg.meshRecipes.maxNewPipelines = 4;
        m_meshRecipeReport.main.status = MeshRecipeStatus::Ready;
        m_meshRecipeReport.reflectionFallback.status = MeshRecipeStatus::Ready;
        m_meshRecipeReport.reflectionClip.status = MeshRecipeStatus::Ready;
        m_meshRecipeReport.reflectionVertexClipSupported = true;
        m_meshRecipeReport.literalGeneration = 3;
        m_retiredMeshLiteralFamilies.configureCapacity(1);
    }
    MeshLiteralReloadResult reloadMeshShaderLiterals();
};
#include "mesh_literal_engine_method.inc"
}

using namespace mgfx;
static void check(bool condition, const char* text) {
    if (!condition) throw std::runtime_error(text);
}
static MeshPass::RecipeEvidence evidence(const std::string& owner) {
    MeshPass::RecipeEvidence item{};
    item.vertexPath = owner + ".vert.spv";
    item.fragmentPath = owner + ".frag.spv";
    item.shaders.vertex.byteCount = 4;
    item.shaders.fragment.byteCount = 4;
    item.shaders.vertex.sha256[0] = 1;
    item.shaders.fragment.sha256[0] = 2;
    return item;
}
static void changed(MeshPass& pass, std::uint32_t pipelines = 1) {
    pass.plan.preparation.contentChanged = true;
    pass.plan.preparation.newPipelines = pipelines;
    auto item = evidence(pass.name);
    item.replacementRequired = true;
    pass.plan.preparation.recipes.push_back(item);
}
static bool saw(const char* event) {
    return std::find(events.begin(), events.end(), event) != events.end();
}
static void inspectedBeforeBuild() {
    check(events.size() >= 2 && events[0] == "inspect main" && events[1] == "inspect reflection",
          "both owners must be inspected before native builds");
}
int main() {
    try {
        {
            vk::FrameLoop loop; Engine e(loop); events.clear();
            e.m_meshPass->plan.preparation.recipes.push_back(evidence("main"));
            e.m_planarReflectionPass->mesh.plan.preparation.recipes.push_back(evidence("reflection"));
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Ready && r.generation == 3 && events.size() == 2,
                  "unchanged shaders must not build or publish");
            check(!e.m_renderTargetRebuildState.blocked && !e.m_sceneTargets.blocked,
                  "successful no-op must permit target retries");
            inspectedBeforeBuild();
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear(); changed(*e.m_meshPass);
            e.m_planarReflectionPass->mesh.plan.preparation.readiness = MeshPass::RecipeReadiness::Refused;
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && events.size() == 2 && e.m_meshPass->version == 1,
                  "failed reflection inspection must not build");
            check(e.m_renderTargetRebuildState.blocked && e.m_sceneTargets.blocked,
                  "failed inspection must retain target retry blocks");
            inspectedBeforeBuild();
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear();
            changed(*e.m_meshPass, 3); changed(e.m_planarReflectionPass->mesh, 2);
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && events.size() == 2 && e.m_meshPass->version == 1,
                  "combined budget must refuse before native builds");
            inspectedBeforeBuild();
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear(); changed(*e.m_meshPass);
            e.m_retiredMeshLiteralFamilies.retire(1, 30, std::make_shared<int>(9));
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Pending && events.size() == 2 && e.m_meshPass->version == 1,
                  "full retirement queue must defer before native builds");
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear();
            changed(*e.m_meshPass); changed(e.m_planarReflectionPass->mesh);
            e.m_planarReflectionPass->mesh.failBuild = true;
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && saw("build main") && saw("build reflection") &&
                  !saw("swap main") && !saw("swap reflection") && e.m_meshPass->version == 1 &&
                  e.m_planarReflectionPass->mesh.version == 1 && e.m_retiredMeshLiteralFamilies.empty() &&
                  e.m_meshRecipeReport.literalGeneration == 3,
                  "failed second build must preserve both owners and generation");
            inspectedBeforeBuild();
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear();
            changed(*e.m_meshPass); changed(e.m_planarReflectionPass->mesh);
            auto& prep = e.m_planarReflectionPass->mesh.plan.preparation;
            e.m_meshPass->plan.preparation.recipes[0].terrainLayers = true;
            prep.recipes[0].terrainLayers = true;
            prep.recipes[0].vertexPath = e.m_meshPass->plan.preparation.recipes[0].vertexPath;
            auto unchanged = evidence("reflection_clip"); unchanged.request.reflectionClip = true;
            prep.recipes.push_back(unchanged);
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Ready && r.generation == 4 && r.retireAfterSubmission == 41 &&
                  e.m_meshPass->version == 2 && e.m_planarReflectionPass->mesh.version == 2 &&
                  e.m_meshRecipeReport.reflectionFallback.newPipelines == 1 &&
                  e.m_meshRecipeReport.reflectionClip.newPipelines == 0 &&
                  e.m_meshRecipeReport.main.shaders.at(0).terrainLayers &&
                  e.m_meshRecipeReport.reflectionFallback.shaders.at(0).terrainLayers &&
                  !e.m_meshRecipeReport.reflectionClip.shaders.at(0).terrainLayers &&
                  e.m_meshRecipeReport.reflectionClip.shaders.at(0).loadedIdentityVerified &&
                  e.m_retiredMeshLiteralFamilies.size() == 1,
                  "accepted transaction must publish both families and actual serial");
            check(!e.m_renderTargetRebuildState.blocked && !e.m_sceneTargets.blocked,
                  "successful publication must permit target retries");
            inspectedBeforeBuild();
            check(events == std::vector<std::string>{"inspect main", "inspect reflection", "build main",
                  "build reflection", "swap main", "swap reflection"},
                  "both builds must finish before either family is published");
            check(e.m_retiredMeshLiteralFamilies.collectCompleted(40) == 0 &&
                  e.m_retiredMeshLiteralFamilies.collectCompleted(41) == 1,
                  "retired families must live until accepted serial completes");
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear();
            changed(*e.m_meshPass); changed(e.m_planarReflectionPass->mesh);
            auto& mainEvidence = e.m_meshPass->plan.preparation.recipes[0];
            auto& reflectionEvidence = e.m_planarReflectionPass->mesh.plan.preparation.recipes[0];
            reflectionEvidence.vertexPath = mainEvidence.vertexPath;
            reflectionEvidence.shaders.vertex.sha256[0] ^= 1;
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && events.size() == 2 &&
                  r.diagnostic.find("changed between family inspections") != std::string::npos &&
                  e.m_retiredMeshLiteralFamilies.empty(),
                  "different bytes for a shared path must refuse before native builds");
            inspectedBeforeBuild();
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear(); changed(*e.m_meshPass);
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Ready && e.m_meshPass->version == 2 &&
                  e.m_planarReflectionPass->mesh.version == 1 && saw("build main") &&
                  !saw("build reflection") && !saw("swap reflection"),
                  "sparse reload must leave an unchanged reflection family alone");
            inspectedBeforeBuild();
        }
        for (auto poll : {vk::FrameLoop::SubmissionCompletionPoll::Unavailable,
                          vk::FrameLoop::SubmissionCompletionPoll::InvalidSerial,
                          vk::FrameLoop::SubmissionCompletionPoll::DeviceLost}) {
            vk::FrameLoop loop; loop.poll = poll; Engine e(loop); events.clear(); changed(*e.m_meshPass);
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && events.empty(),
                  "unknown or terminal submission must not inspect or build");
        }
        {
            vk::FrameLoop loop; Engine e(loop); events.clear(); changed(*e.m_meshPass);
            e.m_meshRecipeReport.literalGeneration = std::numeric_limits<std::uint64_t>::max();
            auto r = e.reloadMeshShaderLiterals();
            check(r.status == MeshRecipeStatus::Refused && events.size() == 2 &&
                  e.m_retiredMeshLiteralFamilies.empty(), "generation exhaustion must not build");
        }
        std::cout << "mesh literal transaction: 11 cases passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
