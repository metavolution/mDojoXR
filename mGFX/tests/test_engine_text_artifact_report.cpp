// Actual Engine aggregation body and real report types; native owners are sinks.
#include "mgfx/MeshRecipeReport.h"
#include "mgfx/ShaderArtifactReport.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mgfx {
struct MeshOwner {
    MeshShaderArtifacts artifacts;
    [[nodiscard]] MeshShaderArtifacts shaderArtifacts() const { return artifacts; }
};
struct PipelineOwner {
    bool ready = false;
    CommittedShaderArtifacts artifacts;
    mutable unsigned queries = 0;
    [[nodiscard]] bool hasCommittedShaderArtifacts() const { return ready; }
    [[nodiscard]] bool shaderArtifactsReady() const { return ready; }
    [[nodiscard]] bool hasFont() const { return false; }
    [[nodiscard]] bool hasGlyphs(unsigned) const { return false; }
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const {
        ++queries;
        return artifacts;
    }
};
struct ReportOwner {
    ShaderArtifactReport report;
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const { return report; }
};
struct Engine {
    MeshOwner* m_meshPass = nullptr;
    MeshOwner* m_planarReflectionPass = nullptr;
    PipelineOwner* m_shadowPass = nullptr;
    ReportOwner* m_scenePass = nullptr;
    ReportOwner* m_postPipeline = nullptr;
    PipelineOwner* m_textPass = nullptr;
    [[nodiscard]] ShaderArtifactReport shaderArtifactReport() const;
};
#include "engine_text_artifact_report.inc"
} // namespace mgfx

namespace {
using namespace mgfx;
void check(bool condition, const char* diagnostic) {
    if (!condition) throw std::runtime_error(diagnostic);
}
const ShaderArtifactOwner& owner(const ShaderArtifactReport& report, std::string_view name) {
    const auto match = [&](const auto& value) { return value.name == name; };
    check(std::count_if(report.owners.begin(), report.owners.end(), match) == 1,
          "report must retain one entry per named owner");
    return *std::find_if(report.owners.begin(), report.owners.end(), match);
}
void incomplete(const ShaderArtifactReport& report) {
    check(!report.complete(), "pending owner must keep report incomplete");
    bool refused = false;
    try { (void)report.requirements(); }
    catch (const std::logic_error&) { refused = true; }
    check(refused, "unreported owner must block requirements union");
}
} // namespace

int main() try {
    using namespace mgfx;
    const std::vector<std::string> textPaths{"shaders/text.frag.spv", "shaders/text.vert.spv"};
    Engine engine;
    auto report = engine.shaderArtifactReport();
    check(owner(report, "text").state == ShaderArtifactState::Absent, "missing text is absent");
    check(owner(report, "ibl").state == ShaderArtifactState::ShaderFree,
          "shader-free IBL owner remains covered");

    // Deliberately overlap one module: slots sum while requirements deduplicate.
    MeshOwner mesh{{2, {"shaders/mesh.frag.spv", "shaders/text.vert.spv"}}};
    ReportOwner post;
    post.report.add("post/final", {2, {"shaders/post.frag.spv", "shaders/post.vert.spv"}});
    engine.m_meshPass = &mesh;
    engine.m_postPipeline = &post;
    PipelineOwner text{false, {1, textPaths}};
    engine.m_textPass = &text;

    report = engine.shaderArtifactReport();
    check(owner(report, "text").state == ShaderArtifactState::Unreported,
          "uncommitted text is unreported");
    check(text.queries == 0, "uncommitted text requirements must not be queried");
    incomplete(report);

    // No font and no glyphs: a constructed pipeline is still a dependency.
    text.ready = true;
    report = engine.shaderArtifactReport();
    const auto& textOwner = owner(report, "text");
    check(textOwner.state == ShaderArtifactState::Committed, "resident text is committed without glyph demand");
    check(textOwner.artifacts.paths == textPaths && textOwner.artifacts.pipelineCount == 1,
          "text contributes its exact paths and one pipeline slot");
    check(text.queries == 1 && report.complete(), "committed text queried exactly once");
    const auto requirements = report.requirements();
    check(requirements.pipelineCount == 5, "native pipeline slot counts must sum");
    check(requirements.paths == std::vector<std::string>({"shaders/mesh.frag.spv",
          "shaders/post.frag.spv", "shaders/post.vert.spv", "shaders/text.frag.spv", "shaders/text.vert.spv"}),
          "text union must preserve other paths and deduplicate shared modules");
    auto copiedReport = report;
    copiedReport.owners.clear();
    check(engine.shaderArtifactReport().requirements().paths == requirements.paths,
          "returned report copies must not mutate owners");

    PipelineOwner shadow;
    engine.m_shadowPass = &shadow;
    report = engine.shaderArtifactReport();
    check(owner(report, "shadow").state == ShaderArtifactState::Unreported &&
          owner(report, "text").state == ShaderArtifactState::Committed,
          "committed text must not hide unrelated unreported owners");
    incomplete(report);
    engine.m_shadowPass = nullptr;
    post.report.addUnreported("post/pending-owner");
    incomplete(engine.shaderArtifactReport());
    post.report.owners.pop_back();

    // Cleanup is executed by the actual-owner fixture; here model its public state.
    text.ready = false;
    text.artifacts = {};
    const auto priorQueries = text.queries;
    report = engine.shaderArtifactReport();
    check(owner(report, "text").state == ShaderArtifactState::Unreported && text.queries == priorQueries,
          "cleaned text remains unreported while owner is present");
    incomplete(report);
    engine.m_textPass = nullptr;
    report = engine.shaderArtifactReport();
    check(owner(report, "text").state == ShaderArtifactState::Absent && report.complete(),
          "removing text owner restores absence without erasing other requirements");
    check(report.requirements().pipelineCount == 4, "absence excludes only text slot");
    std::cout << "Engine text shader aggregation passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
