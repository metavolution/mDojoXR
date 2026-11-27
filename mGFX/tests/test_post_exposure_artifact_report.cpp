// Exercise the production aggregation body with the real report type and tiny owners.
#include "mgfx/ShaderArtifactReport.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgfx {
struct FakeOwner {
    bool ready = true;
    CommittedShaderArtifacts artifacts;
    mutable unsigned queries = 0;
    struct Config { bool enabled = true; } settings{};
    [[nodiscard]] bool prepared() const { return ready; }
    [[nodiscard]] bool hasCommittedShaderArtifacts() const { return ready; }
    [[nodiscard]] const Config& config() const { return settings; }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const {
        ++queries;
        return artifacts;
    }
};
struct PostProcessPipeline {
    bool m_initialized = true;
    FakeOwner* m_postProcessPass = nullptr;
    FakeOwner* m_taaPass = nullptr;
    FakeOwner* m_bloomPass = nullptr;
    FakeOwner* m_autoExposurePass = nullptr;
    struct { bool autoExposureEnabled = true; } m_runtimeSettings;
    [[nodiscard]] bool autoExposureEnabled() const { return m_runtimeSettings.autoExposureEnabled; }
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
};
#include "post_exposure_artifact_report.inc"
}

namespace {
using namespace mgfx;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
const ShaderArtifactOwner& owner(const ShaderArtifactReport& report, std::string_view name) {
    const auto i = std::find_if(report.owners.begin(), report.owners.end(),
                                [&](const auto& item) { return item.name == name; });
    check(i != report.owners.end(), "missing owner");
    check(std::count_if(report.owners.begin(), report.owners.end(),
                        [&](const auto& item) { return item.name == name; }) == 1,
          "duplicate owner");
    return *i;
}
void incomplete(const ShaderArtifactReport& report) {
    check(!report.complete(), "unreported owner must make current report incomplete");
    bool threw = false;
    try { (void)report.requirements(); } catch (const std::logic_error&) { threw = true; }
    check(threw, "requirements must reject incomplete report");
}
}

int main() try {
    using namespace mgfx;
    const std::vector<std::string> exposurePaths = {
        "shaders/exposure_average.comp.spv", "shaders/exposure_histogram.comp.spv"};
    const std::vector<std::string> bloomPaths = {"shaders/bloom.frag.spv", "shaders/post.vert.spv"};
    const std::vector<std::string> taaPaths = {"shaders/taa.comp.spv"};
    FakeOwner finalPass{true, {2, {"shaders/exposure_average.comp.spv", "shaders/post.frag.spv", "shaders/post.vert.spv"}}};
    FakeOwner exposure{true, {2, exposurePaths}};
    FakeOwner bloom{false, {2, bloomPaths}};
    FakeOwner taa{false, {1, taaPaths}};
    PostProcessPipeline pipeline;
    pipeline.m_postProcessPass = &finalPass;

    auto report = pipeline.shaderArtifactReport();
    check(owner(report, "post/auto-exposure").state == ShaderArtifactState::Absent, "missing exposure is absent");
    check(owner(report, "post/bloom").state == ShaderArtifactState::Absent, "missing bloom is absent");
    check(owner(report, "post/taa").state == ShaderArtifactState::Absent, "missing TAA is absent");
    check(owner(report, "post/hdr-targets").state == ShaderArtifactState::ShaderFree, "HDR owner is shader-free");
    check(report.complete(), "the current owners without optional passes are covered");
    check(report.requirements().pipelineCount == 2, "final owner remains in absent report");

    pipeline.m_autoExposurePass = &exposure;
    exposure.ready = false;
    report = pipeline.shaderArtifactReport();
    check(owner(report, "post/auto-exposure").state == ShaderArtifactState::Unreported, "unprepared exposure is unreported");
    check(exposure.queries == 0, "unprepared exposure artifacts must not be queried");
    incomplete(report);

    exposure.ready = true;
    // Runtime disabling must not remove dependencies of an owned prepared pass.
    pipeline.m_runtimeSettings.autoExposureEnabled = false;
    report = pipeline.shaderArtifactReport();
    const auto& owned = owner(report, "post/auto-exposure");
    check(owned.state == ShaderArtifactState::Committed, "prepared exposure is committed");
    check(owned.artifacts.pipelineCount == 2 && owned.artifacts.paths == exposurePaths,
          "exposure owner contributes its exact two requirements");
    check(report.complete(), "only the current owners in this fixture are covered");
    const auto requirements = report.requirements();
    check(requirements.pipelineCount == 4, "owner pipeline counts must be summed");
    check(requirements.paths == std::vector<std::string>({"shaders/exposure_average.comp.spv",
          "shaders/exposure_histogram.comp.spv", "shaders/post.frag.spv", "shaders/post.vert.spv"}),
          "owner paths must be unioned, sorted, and deduplicated");

    pipeline.m_bloomPass = &bloom;
    report = pipeline.shaderArtifactReport();
    check(owner(report, "post/bloom").state == ShaderArtifactState::Unreported, "unprepared bloom is unreported");
    check(bloom.queries == 0, "unprepared bloom artifacts must not be queried");
    incomplete(report);

    bloom.ready = true;
    bloom.settings.enabled = false; // Committed pipelines remain owned after a runtime toggle.
    report = pipeline.shaderArtifactReport();
    const auto& bloomOwner = owner(report, "post/bloom");
    check(bloomOwner.state == ShaderArtifactState::Committed, "prepared bloom is committed");
    check(bloomOwner.artifacts.pipelineCount == 2 && bloomOwner.artifacts.paths == bloomPaths,
          "bloom owner contributes its exact two requirements");
    check(report.complete(), "committed bloom leaves current report complete");
    const auto bloomRequirements = report.requirements();
    check(bloomRequirements.pipelineCount == 6, "bloom pipeline slots must be summed");
    check(bloomRequirements.paths == std::vector<std::string>({"shaders/bloom.frag.spv",
          "shaders/exposure_average.comp.spv", "shaders/exposure_histogram.comp.spv",
          "shaders/post.frag.spv", "shaders/post.vert.spv"}),
          "shared bloom vertex path must be deduplicated");

    pipeline.m_taaPass = &taa;
    report = pipeline.shaderArtifactReport();
    check(owner(report, "post/taa").state == ShaderArtifactState::Unreported, "unprepared TAA is unreported");
    check(taa.queries == 0, "unprepared TAA artifacts must not be queried");
    incomplete(report);
    taa.ready = true;
    report = pipeline.shaderArtifactReport();
    const auto& taaOwner = owner(report, "post/taa");
    check(taaOwner.state == ShaderArtifactState::Committed, "prepared TAA is committed");
    check(taaOwner.artifacts.pipelineCount == 1 && taaOwner.artifacts.paths == taaPaths,
          "TAA owner contributes its exact requirement");
    check(report.complete(), "all three committed optional owners are covered");
    const auto allRequirements = report.requirements();
    check(allRequirements.pipelineCount == 7, "all optional pipeline slots must be summed");
    check(allRequirements.paths == std::vector<std::string>({"shaders/bloom.frag.spv",
          "shaders/exposure_average.comp.spv", "shaders/exposure_histogram.comp.spv",
          "shaders/post.frag.spv", "shaders/post.vert.spv", "shaders/taa.comp.spv"}),
          "all owner paths must be unioned and deduplicated");

    pipeline.m_initialized = false;
    report = pipeline.shaderArtifactReport();
    check(owner(report, "post/uninitialized").state == ShaderArtifactState::Unreported, "uninitialized remains unreported");
    incomplete(report);
    pipeline.m_initialized = true;
    // Any present owner lacking a committed report still blocks the union.
    bloom.ready = false;
    report = pipeline.shaderArtifactReport();
    check(owner(report, "post/bloom").state == ShaderArtifactState::Unreported,
          "pending owner remains unreported");
    check(owner(report, "post/taa").state == ShaderArtifactState::Committed &&
          owner(report, "post/auto-exposure").state == ShaderArtifactState::Committed,
          "pending owner does not erase committed owners");
    incomplete(report);
    std::cout << "post exposure report aggregation passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
