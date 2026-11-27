#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>
#include "render/DojoCrystalMountFit.h"
#include "render/DojoDecorationGeometry.h"

namespace {
using namespace mdojo;
using namespace mgfx;
int checks = 0;
void require(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
style::SourceAnchorDefinition mounts() {
    style::SourceAnchorDefinition out;
    for (std::uint32_t i = 0; i < 5; ++i) {
        style::SourceAnchorRule rule;
        rule.stableId = 1000 + i; rule.semantic = "crystal.mount";
        rule.select.preparedObjectIndices = {0};
        rule.localPosition = {4, 1.6f, float(i) * 2};
        rule.localUp = {-1, 0, 0}; rule.localForward = {0, 1, 0};
        out.rules.push_back(rule);
    }
    return out;
}
DojoCrystalFitPolicy roomy() {
    DojoCrystalFitPolicy p;
    p.mount.clearanceHalfWidth = p.mount.clearanceHalfHeight = 1;
    p.mount.clearanceDepth = 2; p.maxEmbedding = 1; p.minVisibleProtrusion = 0.01f;
    return p;
}
void fitsExactly(const DojoCrystalMountFitResult& fit, const DojoSceneProfile& profile,
                 const style::CrystalClusterDecorationRequest* request, const DojoCrystalFitPolicy& policy,
                 const math::mat4& placement = math::mat4(1)) {
    const auto layout = compileDojoDecorationLayout({}, profile, fit.anchors, placement, request, false);
    require(layout.generatorConfigSha256 == fit.generatorConfigSha256, "exported set reproduces the tested production layout digest");
    const auto mesh = buildDojoCrystalShardMesh(layout.crystalRadialSides);
    for (const auto& shard : layout.crystalPlacements) {
        const auto anchor = std::find_if(fit.anchors.anchors.begin(), fit.anchors.anchors.end(),
            [&](const auto& a) { return a.stableId == shard.anchorId; });
        require(anchor != fit.anchors.anchors.end(), "every generated shard belongs to a retained mount");
        const auto position = math::vec3(placement * math::vec4(anchor->position, 1));
        const auto forward = glm::normalize(math::vec3(placement * math::vec4(anchor->forward, 0)));
        const auto upRaw = math::vec3(placement * math::vec4(anchor->up, 0));
        const auto up = glm::normalize(upRaw - forward * glm::dot(upRaw, forward));
        const auto right = glm::normalize(glm::cross(forward, up));
        for (const auto index : mesh.indices) {
            const auto delta = math::vec3(shard.transform * math::vec4(mesh.vertices[index].position, 1)) - position;
            require(std::abs(glm::dot(delta, right)) <= policy.mount.clearanceHalfWidth + 1e-5f, "actual shard vertex fits proxy width");
            require(std::abs(glm::dot(delta, forward)) <= policy.mount.clearanceHalfHeight + 1e-5f, "actual shard vertex fits proxy height");
            const auto height = glm::dot(delta, up);
            require(height >= -policy.maxEmbedding - 1e-5f && height <= policy.mount.clearanceGap + policy.mount.clearanceDepth + 1e-5f,
                    "actual shard vertex fits embedding/depth envelope");
        }
    }
}
} // namespace

int main() {
    try {
        scene::Scene source; source.materials.emplace_back(); source.meshes.emplace_back();
        scene::SceneObject object; object.mesh = object.material = 0; source.objects.push_back(object);
        const auto definition = mounts();
        DojoSceneProfile profile; profile.maxCrystalDecorationAnchors = 3;
        profile.crystalShardsPerAnchor = 5; profile.crystalRadialSides = 5;
        auto policy = roomy();
        const auto fit = fitDojoCrystalMounts(source, definition, math::mat4(1), {}, profile, nullptr, policy);
        require(fit.applied && fit.definition.rules.size() == 3 && fit.anchors.anchors.size() == 3, "profile clips extra mounts before final export");
        require(fit.rounds == 2 && fit.vertexTests > 0, "filtered set is regenerated before acceptance");
        fitsExactly(fit, profile, nullptr, policy);
        for (const auto& check : fit.checks)
            if (check.round == fit.rounds) require(check.status == DojoCrystalFitStatus::Fits && check.shards == 5, "final checks cover actual production shards");
        const auto repeat = fitDojoCrystalMounts(source, fit.definition, math::mat4(1), {}, profile, nullptr, policy);
        require(repeat.applied && repeat.rounds == 1 && repeat.anchors.selectionSha256 == fit.anchors.selectionSha256 &&
                repeat.generatorConfigSha256 == fit.generatorConfigSha256, "settled output is a repeatable fixed point");

        style::CrystalClusterDecorationRequest request;
        request.seed = 77; request.minCount = request.maxCount = 5; request.minScale = request.maxScale = 1.5f;
        const auto seeded = fitDojoCrystalMounts(source, definition, math::mat4(1), {}, profile, &request, policy);
        require(seeded.applied && seeded.rounds == 2 && seeded.definition.rules.size() == 3, "explicit source-digest seed is rechecked after filtering");
        require(seeded.checks[0].localMax != seeded.checks[5].localMax, "anchor-set digest changes actually reseed production shape");
        fitsExactly(seeded, profile, &request, policy);

        for (const auto failure : {DojoCrystalFitStatus::TooWide, DojoCrystalFitStatus::TooTall, DojoCrystalFitStatus::TooDeep,
                                   DojoCrystalFitStatus::ExcessiveEmbedding, DojoCrystalFitStatus::Buried}) {
            auto narrow = roomy();
            if (failure == DojoCrystalFitStatus::TooWide) narrow.mount.clearanceHalfWidth = 0.001f;
            if (failure == DojoCrystalFitStatus::TooTall) narrow.mount.clearanceHalfHeight = 0.001f;
            if (failure == DojoCrystalFitStatus::TooDeep) { narrow.mount.clearanceGap = 0.001f; narrow.mount.clearanceDepth = 0.02f; narrow.minVisibleProtrusion = 0.001f; }
            if (failure == DojoCrystalFitStatus::ExcessiveEmbedding) narrow.maxEmbedding = 0.00001f;
            if (failure == DojoCrystalFitStatus::Buried) narrow.minVisibleProtrusion = 1.9f;
            const auto rejected = fitDojoCrystalMounts(source, definition, math::mat4(1), {}, profile, nullptr, narrow);
            require(rejected.applied && rejected.definition.rules.empty() && rejected.anchors.anchors.empty(), "non-fitting clusters produce a complete empty result");
            require(std::any_of(rejected.checks.begin(), rejected.checks.end(), [&](const auto& c) { return c.status == failure; }), dojoCrystalFitStatusName(failure));
        }

        const auto placement = glm::rotate(glm::translate(math::mat4(1), math::vec3(0, 2, 1)), 0.7f, math::vec3(0, 1, 0));
        source.objects[0].transform = glm::scale(math::mat4(1), math::vec3(-1, 1.2f, 0.8f));
        const auto transformed = fitDojoCrystalMounts(source, definition, placement, {}, profile, nullptr, policy);
        require(transformed.applied && transformed.definition.rules.size() == 3, "reflected nonuniform source and rotated room placement work");
        fitsExactly(transformed, profile, nullptr, policy, placement);

        auto invalid = roomy(); invalid.maxVertexTests = 1;
        const auto exhausted = fitDojoCrystalMounts(source, definition, math::mat4(1), {}, profile, nullptr, invalid);
        require(!exhausted.applied && exhausted.definition.rules.empty() && exhausted.checks.empty() && exhausted.generatorConfigSha256.empty(), "work exhaustion publishes no partial fit");
        invalid = roomy(); invalid.maxEmbedding = std::numeric_limits<float>::quiet_NaN();
        require(!fitDojoCrystalMounts(source, definition, math::mat4(1), {}, profile, nullptr, invalid).applied, "nonfinite fit policy rejected");
        require(!fitDojoCrystalMounts(source, definition, glm::scale(math::mat4(1), math::vec3(1, 2, 1)), {}, profile, nullptr, policy).applied, "nonuniform room placement rejected");
        auto bad = definition; bad.rules[1].stableId = bad.rules[0].stableId;
        require(!fitDojoCrystalMounts(source, bad, math::mat4(1), {}, profile, nullptr, policy).applied, "duplicate mount identities rejected");
        bad = definition; bad.rules[0].semantic = "other";
        require(!fitDojoCrystalMounts(source, bad, math::mat4(1), {}, profile, nullptr, policy).applied, "unknown mount semantics rejected");
        const auto empty = fitDojoCrystalMounts(source, {}, math::mat4(1), {}, profile, nullptr, policy);
        require(empty.applied && empty.definition.rules.empty() && empty.vertexTests == 0, "empty candidate set stays empty");
        const auto mesh = buildDojoCrystalShardMesh(5);
        require(mesh.indices.size() == 30 && mesh.vertices.size() == 30 && mesh.sourceHasNormals, "shared production mesh retains its faceted topology");
        std::printf("crystal_mount_fit_contract: %d checks passed\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "crystal_mount_fit_contract failed after %d checks: %s\n", checks, error.what());
        return 1;
    }
}
