// Actual ScenePass report body with real report types and controlled owners.
#include "mgfx/ShaderArtifactReport.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace mgfx {
struct ControlledOwner {
    bool committed = false;
    CommittedShaderArtifacts artifacts;
    mutable unsigned queries = 0;
    [[nodiscard]] bool hasCommittedShaderArtifacts() const { return committed; }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const {
        ++queries;
        return artifacts;
    }
};
struct ScenePass {
    bool m_prepared = true;
    std::unique_ptr<ControlledOwner> m_skyPass, m_cullingPass, m_hzbPass;
    std::unique_ptr<ControlledOwner> m_lightCullingPass = std::make_unique<ControlledOwner>();
    std::unique_ptr<ControlledOwner> m_opaqueDepthIntervalPass;
    std::unique_ptr<ControlledOwner> m_skinningPass, m_proceduralWorldPass;
    std::unique_ptr<ControlledOwner> m_volumetricFogPass, m_sscsPass, m_vrsPass;
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
};
#include "scene_interval_artifact_report.inc"
} // namespace mgfx

namespace {
using namespace mgfx;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
const ShaderArtifactOwner& owner(const ShaderArtifactReport& report, std::string_view name) {
    const auto match = [&](const auto& entry) { return entry.name == name; };
    check(std::count_if(report.owners.begin(), report.owners.end(), match) == 1,
          "each named owner must appear exactly once");
    return *std::find_if(report.owners.begin(), report.owners.end(), match);
}
void incomplete(const ShaderArtifactReport& report) {
    check(!report.complete(), "unreported owner must keep report incomplete");
    bool refused = false;
    try { (void)report.requirements(); }
    catch (const std::logic_error&) { refused = true; }
    check(refused, "requirements must reject unrelated reporting gaps");
}
} // namespace

int main() try {
    using namespace mgfx;
    constexpr std::string_view name = "scene/opaque-depth-interval";
    const std::vector<std::string> paths{"shaders/opaque_depth_interval.comp.spv"};
    constexpr std::string_view fogName = "scene/volumetric-fog";
    const std::vector<std::string> fogPaths{"shaders/volumetric_fog_accum.comp.spv",
                                             "shaders/volumetric_fog_inject.comp.spv"};
    ScenePass scene;
    auto report = scene.shaderArtifactReport();
    check(owner(report, name).state == ShaderArtifactState::Absent, "missing interval is absent");
    check(owner(report, fogName).state == ShaderArtifactState::Absent, "missing fog is absent");
    check(owner(report, "scene/light-culling").state == ShaderArtifactState::ShaderFree,
          "inactive light culling remains shader-free");
    check(report.complete(), "only the current controlled owners are covered");

    scene.m_skyPass = std::make_unique<ControlledOwner>();
    scene.m_skyPass->artifacts = {1, {"shaders/sky.frag.spv", "shaders/sky.vert.spv"}};
    scene.m_opaqueDepthIntervalPass = std::make_unique<ControlledOwner>();
    auto& interval = *scene.m_opaqueDepthIntervalPass;
    interval.artifacts = {1, paths};
    report = scene.shaderArtifactReport();
    check(owner(report, name).state == ShaderArtifactState::Unreported,
          "present uncommitted interval is unreported");
    check(interval.queries == 0, "pending interval artifacts must not be queried");
    incomplete(report);

    // A fully constructed interval pipeline is required before any dispatch.
    interval.committed = true;
    report = scene.shaderArtifactReport();
    const auto& contribution = owner(report, name);
    check(contribution.state == ShaderArtifactState::Committed, "constructed interval is committed");
    check(contribution.artifacts.pipelineCount == 1 && contribution.artifacts.paths == paths,
          "interval contributes its exact compute module and one slot");
    check(interval.queries == 1 && report.complete(), "committed interval is queried once");
    const auto requirements = report.requirements();
    check(requirements.pipelineCount == 2, "interval slots sum with existing native owners");
    check(requirements.paths == std::vector<std::string>({"shaders/opaque_depth_interval.comp.spv",
          "shaders/sky.frag.spv", "shaders/sky.vert.spv"}),
          "interval requirements preserve the existing module union");
    auto copy = report;
    copy.owners.clear();
    check(scene.shaderArtifactReport().requirements().paths == requirements.paths,
          "mutating a report copy does not mutate native owner requirements");

    scene.m_volumetricFogPass = std::make_unique<ControlledOwner>();
    auto& fog = *scene.m_volumetricFogPass;
    fog.artifacts = {2, fogPaths};
    report = scene.shaderArtifactReport();
    check(owner(report, fogName).state == ShaderArtifactState::Unreported && fog.queries == 0,
          "present uncommitted fog is unreported and never queried");
    check(owner(report, name).state == ShaderArtifactState::Committed &&
          owner(report, "scene/volumetric-fog").state == ShaderArtifactState::Unreported,
          "interval reporting must not hide unrelated live owners");
    incomplete(report);
    fog.artifacts = {};
    report = scene.shaderArtifactReport();
    check(owner(report, fogName).state == ShaderArtifactState::Unreported && fog.queries == 0,
          "empty present fog is never shader-free or absent");
    incomplete(report);
    fog.artifacts = {2, fogPaths};

    // A repeated path from another owner appears only once in the union.
    scene.m_skyPass->artifacts.paths.push_back(fogPaths.front());
    fog.committed = true;
    report = scene.shaderArtifactReport();
    const auto& fogContribution = owner(report, fogName);
    check(fogContribution.state == ShaderArtifactState::Committed && fog.queries == 1,
          "committed fog is queried exactly once");
    check(fogContribution.artifacts.pipelineCount == 2 && fogContribution.artifacts.paths == fogPaths,
          "fog contributes its exact sorted compute modules and two slots");
    check(report.complete(), "committed fog and existing owners are fully reported");
    const auto fogRequirements = report.requirements();
    check(fogRequirements.pipelineCount == 4, "fog slots sum once with existing owners");
    check(fogRequirements.paths == std::vector<std::string>({"shaders/opaque_depth_interval.comp.spv",
          "shaders/sky.frag.spv", "shaders/sky.vert.spv", "shaders/volumetric_fog_accum.comp.spv",
          "shaders/volumetric_fog_inject.comp.spv"}),
          "fog requirements join the sorted unique existing module union");
    auto fogCopy = report;
    auto fogCopyEntry = std::find_if(fogCopy.owners.begin(), fogCopy.owners.end(),
                                     [&](const auto& entry) { return entry.name == fogName; });
    fogCopyEntry->artifacts.paths.clear();
    fogCopyEntry->artifacts.pipelineCount = 99;
    check(owner(report, fogName).artifacts.paths == fogPaths &&
          scene.shaderArtifactReport().requirements().paths == fogRequirements.paths &&
          scene.shaderArtifactReport().requirements().pipelineCount == 4,
          "mutating a fog report snapshot cannot change later reports");

    scene.m_prepared = false;
    report = scene.shaderArtifactReport();
    check(owner(report, fogName).state == ShaderArtifactState::Committed &&
          owner(report, fogName).artifacts.paths == fogPaths &&
          owner(report, fogName).artifacts.pipelineCount == 2 &&
          owner(report, "scene/unprepared").state == ShaderArtifactState::Unreported,
          "unprepared scene still reports committed fog");
    incomplete(report);
    scene.m_prepared = true;

    scene.m_skinningPass = std::make_unique<ControlledOwner>();
    report = scene.shaderArtifactReport();
    check(owner(report, fogName).state == ShaderArtifactState::Committed &&
          owner(report, fogName).artifacts.paths == fogPaths &&
          owner(report, fogName).artifacts.pipelineCount == 2 &&
          owner(report, "scene/skinning").state == ShaderArtifactState::Unreported,
          "unrelated reporting gap preserves committed fog");
    incomplete(report);
    scene.m_skinningPass.reset();

    scene.m_volumetricFogPass.reset();
    report = scene.shaderArtifactReport();
    check(owner(report, fogName).state == ShaderArtifactState::Absent && report.complete() &&
          report.requirements().pipelineCount == fogRequirements.pipelineCount - 2 &&
          report.requirements().paths == std::vector<std::string>({"shaders/opaque_depth_interval.comp.spv",
          "shaders/sky.frag.spv", "shaders/sky.vert.spv", "shaders/volumetric_fog_accum.comp.spv"}),
          "removing fog excludes exactly its slots and retains shared paths");
    scene.m_skyPass->artifacts.paths.pop_back();
    scene.m_prepared = false;
    report = scene.shaderArtifactReport();
    check(owner(report, "scene/unprepared").state == ShaderArtifactState::Unreported,
          "scene preparation readiness remains separate from interval commitment");
    incomplete(report);
    scene.m_prepared = true;

    // Defensive aggregation state, not a claim that cleanup is publicly callable.
    interval.committed = false;
    interval.artifacts = {};
    const auto priorQueries = interval.queries;
    report = scene.shaderArtifactReport();
    check(owner(report, name).state == ShaderArtifactState::Unreported && interval.queries == priorQueries,
          "empty present interval is never shader-free or absent");
    incomplete(report);
    scene.m_opaqueDepthIntervalPass.reset();
    report = scene.shaderArtifactReport();
    check(owner(report, name).state == ShaderArtifactState::Absent && report.complete(),
          "removing the owner restores absence without hiding other requirements");
    check(report.requirements().pipelineCount == 1, "absence excludes only the interval slot");
    std::cout << "ScenePass interval shader aggregation passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
