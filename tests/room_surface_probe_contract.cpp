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
void quad(scene::Scene& s, math::vec3 centre, math::vec3 u, math::vec3 v) {
    scene::MeshData mesh;
    for (auto p : {centre - u - v, centre + u - v, centre + u + v, centre - u + v}) {
        scene::Vertex vertex{}; vertex.position = p; mesh.vertices.push_back(vertex);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    scene::SceneObject object;
    object.mesh = static_cast<scene::MeshIndex>(s.meshes.size());
    object.material = 0;
    s.meshes.push_back(std::move(mesh));
    s.objects.push_back(std::move(object));
}
scene::Scene box() {
    scene::Scene s;
    s.materials.emplace_back();
    quad(s, { 4, 2.5f, 0}, {0, 2.5f, 0}, {0, 0, 5});
    quad(s, {-4, 2.5f, 0}, {0, 2.5f, 0}, {0, 0, 5});
    quad(s, {0, 2.5f,  5}, {4, 0, 0}, {0, 2.5f, 0});
    quad(s, {0, 2.5f, -5}, {4, 0, 0}, {0, 2.5f, 0});
    quad(s, {0, 0, 0}, {4, 0, 0}, {0, 0, 5});
    quad(s, {0, 5, 0}, {4, 0, 0}, {0, 0, 5});
    return s;
}
void checkFrames(const scene::Scene& s, const RoomSurfaceProbeConfig& config,
                 const RoomSurfaceProbeResult& probe) {
    RoomAttachmentPolicy policy;
    policy.minSpacing = 1.25f;
    policy.maxAnchors = 24;
    const auto candidates = selectRoomAttachmentCandidates(s, config, probe, policy);
    require(candidates.applied, "candidate selection succeeds");
    require(!candidates.definition.rules.empty(), "wall candidates found");
    const auto resolved = resolveSourceAnchors(s, candidates.definition);
    require(resolved.report.applied, "generated frames admitted by existing anchor resolver");
        auto smallerPolicy = policy;
        smallerPolicy.maxAnchors = 4;
        const auto smaller = selectRoomAttachmentCandidates(s, config, probe, smallerPolicy);
        require(smaller.applied && smaller.hitIndices.size() == 4, "small budget selects four mounts");
        for (std::size_t i = 0; i < smaller.hitIndices.size(); ++i)
            require(smaller.hitIndices[i] == candidates.hitIndices[i], "density budgets keep a stable spatially distributed prefix");
    for (std::size_t i = 0; i < candidates.hitIndices.size(); ++i) {
        const auto& hit = probe.hits[candidates.hitIndices[i]];
        const auto& anchor = resolved.set.anchors[i];
        const auto placed = math::vec3(config.roomFromScene * math::vec4(anchor.position, 1));
        const auto up = glm::normalize(math::vec3(config.roomFromScene * math::vec4(anchor.up, 0)));
        require(glm::length(placed - hit.position) < 1e-4f, "mesh-local position round trips");
        require(glm::dot(up, hit.inwardNormal) > 0.999f, "mount normal round trips");
        require(hit.kind == RoomSurfaceKind::Wall, "mounts only select walls");
        for (std::size_t j = 0; j < i; ++j)
            require(glm::distance(hit.position, probe.hits[candidates.hitIndices[j]].position) >= policy.minSpacing - 1e-5f,
                    "candidates respect room-space spacing");
    }
}
} // namespace

int main() {
    try {
        auto scene = box();
        RoomSurfaceProbeConfig config;
        config.rayCount = 2048;
        const auto probe = probeRoomSurfaces(scene, config);
        require(probe.applied && probe.hits.size() == config.rayCount && probe.missedRays == 0, "closed room hits every ray");
        require(probe.triangles == 12, "only indexed source triangles included");
        std::size_t floors = 0, ceilings = 0, walls = 0;
        for (std::size_t i = 0; i < probe.hits.size(); ++i) {
            const auto& hit = probe.hits[i];
            require(hit.rayIndex == i, "hits keep stable direction order");
            require(hit.material == 0 && hit.triangleIndex < 2, "hit retains source material and triangle");
            require(std::abs(hit.barycentric.x + hit.barycentric.y + hit.barycentric.z - 1) < 1e-5f, "barycentrics sum to one");
            require(glm::dot(hit.inwardNormal, config.origin - hit.position) > 0, "inward normal faces origin despite inconsistent winding");
            require(std::abs(glm::length(hit.position - config.origin) - hit.distance) < 1e-4f, "hit distance uses room units");
            floors += hit.kind == RoomSurfaceKind::Floor;
            ceilings += hit.kind == RoomSurfaceKind::Ceiling;
            walls += hit.kind == RoomSurfaceKind::Wall;
        }
        require(floors > 0 && ceilings > 0 && walls > 0 && floors + ceilings + walls == probe.hits.size(), "floor wall ceiling classification");
        const auto repeat = probeRoomSurfaces(scene, config);
        require(repeat.triangleTests == probe.triangleTests, "deterministic traversal work");
        for (std::size_t i = 0; i < probe.hits.size(); ++i)
            require(repeat.hits[i].position == probe.hits[i].position && repeat.hits[i].objectIndex == probe.hits[i].objectIndex,
                    "deterministic nearest hits");
        checkFrames(scene, config, probe);
        auto edgeConfig = config;
        edgeConfig.rayCount = 1;
        edgeConfig.origin.y = 2.5f;
        const auto sharedEdge = probeRoomSurfaces(scene, edgeConfig);
        require(sharedEdge.applied && sharedEdge.hits.size() == 1 && sharedEdge.hits[0].objectIndex == 0,
                "ray on a quad's shared triangle diagonal retains a nearest hit");

        // The second wall is geometrically present but cannot be discovered
        // through an opaque near wall from the same viewpoint.
        quad(scene, {1, 2.5f, 0}, {0, 100, 0}, {0, 0, 100});
        const auto occluded = probeRoomSurfaces(scene, config);
        require(occluded.applied, "occluded room probes successfully");
        bool nearFound = false;
        for (const auto& hit : occluded.hits) {
            require(hit.objectIndex != 0, "outer +X wall hidden by nearer wall");
            if (hit.objectIndex == 6) {
                nearFound = true;
                require(std::abs(hit.position.x - 1) < 1e-5f, "nearest triangle distance retained");
            }
        }
        require(nearFound, "near wall sampled");
        scene.objects.back().metadata["mgfx:visible"] = "false";
        const auto hidden = probeRoomSurfaces(scene, config);
        require(hidden.applied && hidden.hiddenObjects == 1 && hidden.hits.size() == probe.hits.size(), "hidden object does not occlude");
        for (std::size_t i = 0; i < probe.hits.size(); ++i)
            require(hidden.hits[i].position == probe.hits[i].position, "hidden object keeps baseline hit positions");

        // Coincident geometry deterministically chooses the earliest object.
        scene = box();
        scene.objects.push_back(scene.objects[0]);
        const auto tied = probeRoomSurfaces(scene, config);
        require(tied.applied, "coincident triangles admitted");
        for (const auto& hit : tied.hits) require(hit.objectIndex != 6, "nearest-hit ties use stable source identity");

        // Remove the ceiling; upward rays must remain misses, not fictitious surfaces.
        scene = box(); scene.objects.pop_back();
        const auto open = probeRoomSurfaces(scene, config);
        require(open.applied && open.missedRays > 0 && open.hits.size() + open.missedRays == config.rayCount, "openings recorded as misses");

        scene = box();
        const auto objectTransform = glm::translate(math::mat4(1), math::vec3(2, 0, -3)) *
            glm::rotate(math::mat4(1), 0.4f, math::vec3(0, 1, 0)) *
            glm::scale(math::mat4(1), math::vec3(-1.4f, 1.1f, 0.8f));
        for (auto& object : scene.objects) object.transform = objectTransform;
        config.roomFromScene = glm::rotate(glm::translate(math::mat4(1), math::vec3(-2, 0.3f, 1)), 0.2f, math::vec3(0, 1, 0));
        config.origin = math::vec3(config.roomFromScene * objectTransform * math::vec4(0, 1.6f, 0, 1));
        const auto transformed = probeRoomSurfaces(scene, config);
        require(transformed.applied && transformed.missedRays == 0, "translated nonuniform reflected object geometry probes in room space");
        checkFrames(scene, config, transformed);

        config.roomFromScene = glm::scale(math::mat4(1), math::vec3(1, 2, 1));
        require(!selectRoomAttachmentCandidates(scene, config, transformed).applied, "nonuniform room placement cannot silently distort exported frames");

        scene = box(); config = {};
        auto badConfig = config; badConfig.rayCount = 0;
        require(!probeRoomSurfaces(scene, badConfig).applied, "zero ray count rejected");
        badConfig = config; badConfig.rayCount = 16385;
        require(!probeRoomSurfaces(scene, badConfig).applied, "ray cap enforced");
        badConfig = config; badConfig.origin.x = std::numeric_limits<float>::quiet_NaN();
        require(!probeRoomSurfaces(scene, badConfig).applied, "nonfinite origin rejected");
        badConfig = config; badConfig.roomFromScene[0][0] = 0;
        require(!probeRoomSurfaces(scene, badConfig).applied, "singular placement rejected");
        badConfig = config; badConfig.roomFromScene[0][3] = 1;
        require(!probeRoomSurfaces(scene, badConfig).applied, "projective placement rejected");
        badConfig = config; badConfig.maxTriangles = 1;
        auto rejected = probeRoomSurfaces(scene, badConfig);
        require(!rejected.applied && rejected.hits.empty(), "triangle cap fails closed");
        badConfig = config; badConfig.maxTriangleTests = 1;
        rejected = probeRoomSurfaces(scene, badConfig);
        require(!rejected.applied && rejected.hits.empty(), "work cap clears partial hits");
        scene.meshes[0].indices[0] = 900;
        require(!probeRoomSurfaces(scene, config).applied, "invalid referenced index rejected");
        scene = box(); scene.meshes[0].indices.push_back(0);
        require(!probeRoomSurfaces(scene, config).applied, "incomplete triangle rejected");
        scene = box(); scene.meshes[0].vertices[0].position.x = std::numeric_limits<float>::infinity();
        require(!probeRoomSurfaces(scene, config).applied, "nonfinite referenced position rejected");
        scene = box(); scene.objects[0].hasSkinning = true;
        require(!probeRoomSurfaces(scene, config).applied, "unsupported deformation rejected instead of seeing through it");
        scene = box(); scene.objects[0].instanceTransforms.emplace_back(1);
        require(!probeRoomSurfaces(scene, config).applied, "unsupported instance group rejected");
        scene = box(); scene.objects[0].windSway = true;
        require(!probeRoomSurfaces(scene, config).applied, "wind geometry rejected");
        scene = box(); scene.meshes[0].indices.insert(scene.meshes[0].indices.end(), {0, 0, 0});
        const auto degenerate = probeRoomSurfaces(scene, config);
        require(degenerate.applied && degenerate.degenerateTriangles == 1 && degenerate.triangles == 12, "degenerate triangle ignored explicitly");
        scene = box(); scene.materials[0].alphaMode = scene::AlphaMode::Blend;
        const auto blended = probeRoomSurfaces(scene, config);
        require(blended.applied && blended.missedRays == 0, "blend still conservatively occludes geometry");
        require(selectRoomAttachmentCandidates(scene, config, blended).definition.rules.empty(), "blend receives no mounts");
        scene.materials[0].alphaMode = scene::AlphaMode::Mask;
        require(selectRoomAttachmentCandidates(scene, config, blended).definition.rules.empty(), "masked surfaces receive no mounts");
        scene.materials[0].alphaMode = scene::AlphaMode::Opaque; scene.materials[0].transmission = 0.2f;
        require(selectRoomAttachmentCandidates(scene, config, blended).definition.rules.empty(), "transmission receives no mounts");
        scene.materials[0].transmission = 0; scene.materials[0].unlit = true;
        require(selectRoomAttachmentCandidates(scene, config, blended).definition.rules.empty(), "unlit accents receive no mounts");
        RoomAttachmentPolicy policy; policy.minSpacing = 0;
        require(!selectRoomAttachmentCandidates(scene, config, blended, policy).applied, "invalid candidate spacing rejected");
        scene.materials[0].unlit = false;
        policy = {}; policy.select.materialName = "missing";
        require(selectRoomAttachmentCandidates(scene, config, blended, policy).definition.rules.empty(), "exact material restriction enforced");
        policy = {}; policy.maxDistance = 0.2f;
        require(selectRoomAttachmentCandidates(scene, config, blended, policy).definition.rules.empty(), "mount distance limit enforced");
        std::printf("room_surface_probe_contract: %d checks passed\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "room_surface_probe_contract failed after %d checks: %s\n", checks, e.what());
        return 1;
    }
}
