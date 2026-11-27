#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>
#include "assets/style/RoomSurfaceProbe.h"

namespace {
using namespace mgfx;
using namespace mdojo::style;
int checks = 0;
void require(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
void appendQuad(scene::MeshData& mesh, math::vec3 centre, math::vec3 u, math::vec3 v) {
    const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
    for (auto p : {centre - u - v, centre + u - v, centre + u + v, centre - u + v}) {
        scene::Vertex vertex{}; vertex.position = p; mesh.vertices.push_back(vertex);
    }
    for (auto index : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(start + index);
}
scene::Scene wall(float halfWidth = 2.0f) {
    scene::Scene s;
    s.materials.emplace_back();
    s.meshes.emplace_back();
    appendQuad(s.meshes[0], {4, 1.6f, 0}, {0, 1.5f, 0}, {0, 0, halfWidth});
    scene::SceneObject object; object.mesh = 0; object.material = 0;
    s.objects.push_back(object);
    return s;
}
void obstacle(scene::Scene& scene, math::vec3 centre, math::vec3 u, math::vec3 v) {
    scene.meshes.emplace_back();
    appendQuad(scene.meshes.back(), centre, u, v);
    scene::SceneObject object; object.mesh = static_cast<scene::MeshIndex>(scene.meshes.size() - 1); object.material = 0;
    scene.objects.push_back(object);
}
RoomSurfaceProbeConfig config() { RoomSurfaceProbeConfig c; c.rayCount = 1; return c; }
RoomMountValidationResult validate(const scene::Scene& scene, const RoomMountValidationPolicy& policy = {},
                                  RoomSurfaceProbeConfig c = config()) {
    const auto probe = probeRoomSurfaces(scene, c);
    require(probe.applied && probe.hits.size() == 1, "fixture provides one wall hit");
    const auto candidates = selectRoomAttachmentCandidates(scene, c, probe);
    require(candidates.applied && candidates.hitIndices.size() == 1, "fixture provides one raw candidate");
    return validateRoomAttachmentCandidates(scene, c, probe, candidates, policy);
}
void status(const RoomMountValidationResult& result, RoomMountStatus expected) {
    require(result.applied && result.checks.size() == 1, "validation publishes one complete check");
    require(result.checks[0].status == expected, roomMountStatusName(expected));
    require(result.admitted.applied, "complete filtered candidate set published");
    require(result.admitted.hitIndices.size() == (expected == RoomMountStatus::Admitted ? 1u : 0u), "only passing anchors admitted");
}
} // namespace

int main() {
    try {
        auto s = wall();
        const auto valid = validate(s);
        status(valid, RoomMountStatus::Admitted);
        require(valid.checks[0].supportSamples == 9, "broad wall supplies every support sample");
        const auto repeat = validate(s);
        require(repeat.triangleTests == valid.triangleTests && repeat.admitted.hitIndices == valid.admitted.hitIndices,
                "validation is repeatable");
        status(validate(wall(0.08f)), RoomMountStatus::SupportGap);

        // This tiny rail lies inside the proxy but between every support ray.
        s = wall(); obstacle(s, {3.5f, 1.69f, 0.09f}, {0, 0.015f, 0}, {0, 0, 0.015f});
        auto obstructed = validate(s);
        status(obstructed, RoomMountStatus::Obstructed);
        require(obstructed.checks[0].supportSamples == 9, "continuous triangle-box check catches an obstruction missed by all support rays");
        s.materials.emplace_back(); s.materials[1].alphaMode = scene::AlphaMode::Blend; s.objects[1].material = 1;
        status(validate(s), RoomMountStatus::Obstructed);
        s.materials[1].alphaMode = scene::AlphaMode::Mask;
        status(validate(s), RoomMountStatus::Obstructed);
        s.objects[1].metadata["mgfx:visible"] = "false";
        status(validate(s), RoomMountStatus::Admitted);

        // A face tangential to a proxy side is conservatively obstructing.
        s = wall(); obstacle(s, {3.5f, 1.6f, 0.45f}, {0.05f, 0, 0}, {0, 0.05f, 0});
        status(validate(s), RoomMountStatus::Obstructed);
        s = wall(); obstacle(s, {3.5f, 1.6f, 0.47f}, {0.05f, 0, 0}, {0, 0.05f, 0});
        status(validate(s), RoomMountStatus::Admitted);

        // The bounding boxes overlap, but the triangle lies beyond the box's
        // upper-right corner. Edge cross-product separating axes must retain it.
        s = wall();
        s.meshes.emplace_back();
        for (const auto p : {math::vec3(3.5f, 1.95f, 0.8f), math::vec3(3.5f, 2.4f, 0.35f), math::vec3(3.5f, 2.4f, 0.8f)}) {
            scene::Vertex v{}; v.position = p; s.meshes.back().vertices.push_back(v);
        }
        s.meshes.back().indices = {0, 1, 2};
        scene::SceneObject triangle; triangle.mesh = 1; triangle.material = 0; s.objects.push_back(triangle);
        status(validate(s), RoomMountStatus::Admitted);

        // A folded patch on the SAME source object is not adequate planar support.
        s = wall(); appendQuad(s.meshes[0], {3.99f, 1.42f, 0.18f}, {0, 0.04f, 0}, {0.04f, 0, 0.04f});
        status(validate(s), RoomMountStatus::SupportNormalMismatch);
        s = wall(); obstacle(s, {3.99f, 1.42f, 0.18f}, {0, 0.04f, 0}, {0, 0, 0.04f});
        status(validate(s), RoomMountStatus::SupportGap); // another object cannot authorize support

        s = wall();
        RoomMountValidationPolicy policy; policy.probeKeepoutRadius = 3.5f;
        status(validate(s, policy), RoomMountStatus::ProbeKeepout);
        policy.probeKeepoutRadius = 0;
        status(validate(s, policy), RoomMountStatus::Admitted);

        // Rotation around the probe changes no local support or proxy result.
        auto c = config();
        c.roomFromScene = glm::rotate(math::mat4(1), 0.7f, math::vec3(0, 1, 0));
        c.origin = math::vec3(c.roomFromScene * math::vec4(0, 1.6f, 0, 1));
        // Use a radial-direction-rich fixture for arbitrary scene placement.
        c.rayCount = 256;
        const auto probe = probeRoomSurfaces(s, c);
        RoomAttachmentPolicy selection; selection.maxAnchors = 4;
        const auto candidates = selectRoomAttachmentCandidates(s, c, probe, selection);
        require(probe.applied && candidates.applied && !candidates.hitIndices.empty(), "rotated fixture yields mounts");
        const auto rotated = validateRoomAttachmentCandidates(s, c, probe, candidates);
        require(rotated.applied && !rotated.admitted.hitIndices.empty(), "oriented proxy and support operate after room rotation");
        s = wall();
        s.objects[0].transform = glm::scale(math::mat4(1), math::vec3(-1, 1.1f, 0.8f));
        c = config(); c.rayCount = 256;
        const auto reflectedProbe = probeRoomSurfaces(s, c);
        const auto reflectedCandidates = selectRoomAttachmentCandidates(s, c, reflectedProbe, selection);
        const auto reflected = validateRoomAttachmentCandidates(s, c, reflectedProbe, reflectedCandidates);
        require(reflected.applied && !reflected.admitted.hitIndices.empty(), "reflected nonuniform source object retains valid support frames");
        s = wall(); c.roomFromScene = glm::scale(math::mat4(1), math::vec3(2)); c.origin = {0, 3.2f, 0};
        const auto scaledProbe = probeRoomSurfaces(s, c);
        const auto scaledCandidates = selectRoomAttachmentCandidates(s, c, scaledProbe, selection);
        const auto scaled = validateRoomAttachmentCandidates(s, c, scaledProbe, scaledCandidates);
        require(scaled.applied && !scaled.admitted.hitIndices.empty(), "uniform room scale preserves physical proxy dimensions");

        // Invalid frames/work policy publish neither partial checks nor anchors.
        s = wall();
        policy = {}; policy.maxTriangleTests = 1;
        const auto budget = validate(s, policy);
        require(!budget.applied && budget.checks.empty() && budget.admitted.hitIndices.empty() && !budget.admitted.applied,
                "work exhaustion clears partial results");
        policy = {}; policy.supportHalfExtent = -1;
        require(!validate(s, policy).applied, "negative footprint rejected");
        policy = {}; policy.clearanceDepth = std::numeric_limits<float>::infinity();
        require(!validate(s, policy).applied, "nonfinite clearance rejected");
        policy = {}; policy.maxSupportDeviation = policy.supportRayOffset;
        require(!validate(s, policy).applied, "support interval cannot reach the ray origin");
        policy = {}; policy.clearanceGap = 0.001f;
        require(!validate(s, policy).applied, "gap must cover allowed support deviation");
        c = config();
        const auto p = probeRoomSurfaces(s, c);
        auto raw = selectRoomAttachmentCandidates(s, c, p);
        raw.definition.rules[0].localPosition.y += 0.1f;
        require(!validateRoomAttachmentCandidates(s, c, p, raw).applied, "mismatched candidate frame rejected");
        raw = selectRoomAttachmentCandidates(s, c, p); raw.hitIndices[0] = p.hits.size();
        require(!validateRoomAttachmentCandidates(s, c, p, raw).applied, "invalid hit reference rejected");
        raw = selectRoomAttachmentCandidates(s, c, p); raw.definition.rules.clear();
        require(!validateRoomAttachmentCandidates(s, c, p, raw).applied, "parallel evidence arrays must agree");
        raw = selectRoomAttachmentCandidates(s, c, p);
        auto invalidHit = p; invalidHit.hits[0].material = 99;
        require(!validateRoomAttachmentCandidates(s, c, invalidHit, raw).applied, "hit material must match source object");
        invalidHit = p; invalidHit.hits[0].triangleIndex = 999;
        require(!validateRoomAttachmentCandidates(s, c, invalidHit, raw).applied, "hit triangle must exist in source mesh");
        invalidHit = p; invalidHit.hits[0].rayIndex = c.rayCount;
        require(!validateRoomAttachmentCandidates(s, c, invalidHit, raw).applied, "hit direction identity must be in range");
        raw = {}; raw.applied = true;
        const auto empty = validateRoomAttachmentCandidates(s, c, p, raw);
        require(empty.applied && empty.admitted.applied && empty.checks.empty() && empty.triangleTests == 0, "empty candidate set is a complete no-op");
        std::printf("room_mount_validation_contract: %d checks passed\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "room_mount_validation_contract failed after %d checks: %s\n", checks, error.what());
        return 1;
    }
}
