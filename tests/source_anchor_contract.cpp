#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include "assets/style/SourceAnchor.h"

namespace {
using namespace mdojo::style;
using namespace mgfx;
int checks = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

SourceAnchorRule rule(std::uint32_t id, std::int32_t node) {
    SourceAnchorRule out;
    out.stableId = id;
    out.semantic = "practice mount";
    out.select.sourceNode = node;
    return out;
}

scene::Scene source() {
    scene::Scene out;
    out.objects.resize(2);
    out.objects[0].sourceNodeIndex = 0;
    out.objects[1].sourceNodeIndex = 1;
    out.objects[0].transform[3] = {2, 3, 4, 1};
    return out;
}

void rejected(const SourceAnchorResolution& result, std::size_t rules) {
    require(!result.report.applied && result.report.rules == rules &&
            result.report.resolvedAnchors == 0 && !result.report.diagnostic.empty(),
            "invalid anchor input did not produce a complete rejection");
    require(result.set.anchors.empty() && result.set.selectionSha256.empty() &&
            result.report.selectionSha256.empty(),
            "rejected resolution retained partial anchors or selection identity");
}

void requireFiniteFrame(const SourceAnchor& anchor) {
    for (int axis = 0; axis != 3; ++axis) {
        require(std::isfinite(anchor.position[axis]) && std::isfinite(anchor.forward[axis]) &&
                std::isfinite(anchor.up[axis]), "published anchor contains a non-finite coordinate");
    }
    require(std::abs(glm::dot(anchor.forward, anchor.forward) - 1.0f) < 1.0e-5f &&
            std::abs(glm::dot(anchor.up, anchor.up) - 1.0f) < 1.0e-5f &&
            std::abs(glm::dot(anchor.forward, anchor.up)) < 1.0e-5f,
            "published orientation is not orthonormal");
}

void checkFiniteAndIdentity() {
    auto scene = source();
    SourceAnchorDefinition definition{{rule(1, 0)}};
    definition.rules[0].localPosition = {1, 2, 3};
    const auto first = resolveSourceAnchors(scene, definition);
    require(first.report.applied && first.set.anchors.size() == 1 &&
            first.report.resolvedAnchors == 1, "valid translated anchor was rejected");
    const auto& anchor = first.set.anchors[0];
    requireFiniteFrame(anchor);
    require(anchor.position == math::vec3(3, 5, 7) && anchor.sourceObjectIndex == 0 &&
            anchor.stableId == 1, "anchor selection or translated coordinates changed");
    const auto repeat = resolveSourceAnchors(scene, definition);
    require(first.set.selectionSha256.size() == 64 &&
            first.set.selectionSha256 == first.report.selectionSha256 &&
            repeat.set.selectionSha256 == first.set.selectionSha256,
            "identical resolution lost deterministic selection identity");
    scene.objects[0].transform[3].x += 1;
    require(resolveSourceAnchors(scene, definition).set.selectionSha256 != first.set.selectionSha256,
            "changed resolved position retained the old digest");

    definition.rules[0].localPosition = {0, 0, 0};
    for (float w : {0.5f, -0.5f, 1.0e-6f}) {
        scene.objects[0].transform[3] = {1, 2, 3, w};
        const auto finite = resolveSourceAnchors(scene, definition);
        require(finite.report.applied && finite.set.anchors.size() == 1,
                "finite homogeneous division was incorrectly rejected");
        requireFiniteFrame(finite.set.anchors[0]);
        require(finite.set.anchors[0].position == math::vec3(1, 2, 3) / w,
                "homogeneous position semantics changed");
    }
    scene.objects[0].transform[3] = {std::numeric_limits<float>::max() * 0.25f, 0, 0, 0.5f};
    const auto large = resolveSourceAnchors(scene, definition);
    require(large.report.applied && large.set.anchors.size() == 1,
            "large representable position was clamped or rejected");
    requireFiniteFrame(large.set.anchors[0]);
}

void checkDivisionOverflowRollback() {
    // The first rule succeeds; the second has finite p4 and nonzero w but
    // overflows on division. No partial set/digest may escape this transaction.
    const SourceAnchorDefinition definition{{rule(1, 0), rule(2, 1)}};
    for (int axis = 0; axis != 3; ++axis) {
        for (float w : {0.25f, -0.25f}) {
            auto scene = source();
            auto& transform = scene.objects[1].transform;
            transform[3][axis] = std::numeric_limits<float>::max() * 0.5f;
            transform[3].w = w;
            const auto before = transform;
            const auto result = resolveSourceAnchors(scene, definition);
            rejected(result, 2);
            require(scene.objects[1].transform == before &&
                    scene.objects[0].transform[3] == math::vec4(2, 3, 4, 1) &&
                    scene.objects.size() == 2 && definition.rules[1].stableId == 2,
                    "failed resolution mutated its source or definition");
        }
    }
}

void checkExistingRejections() {
    auto scene = source();
    SourceAnchorDefinition definition{{rule(1, 0), rule(2, 1)}};
    for (float w : {0.0f, 1.0e-13f, std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::quiet_NaN()}) {
        scene.objects[1].transform[3].w = w;
        rejected(resolveSourceAnchors(scene, definition), 2);
    }
    scene = source();
    definition.rules[1].stableId = 1;
    rejected(resolveSourceAnchors(scene, definition), 2);
    definition.rules[1] = rule(2, 1);
    definition.rules[1].localPosition.x = std::numeric_limits<float>::quiet_NaN();
    rejected(resolveSourceAnchors(scene, definition), 2);
    const auto empty = resolveSourceAnchors(scene, {});
    require(!empty.report.applied && empty.report.rules == 0 && empty.set.anchors.empty() &&
            empty.set.selectionSha256.empty(), "empty definition invented anchor evidence");
}
} // namespace

int main() {
    try {
        checkFiniteAndIdentity();
        checkDivisionOverflowRollback();
        checkExistingRejections();
        std::printf("source anchor contract ok (%d checks)\n", checks);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
