#include "render/DojoRoomShell.h"

#include <cmath>
#include <cstdint>
#include <utility>

#include <glm/geometric.hpp>

#include "assets/style/SurfaceRecipe.h"

namespace mdojo {
namespace {

float lengthOrZero(const mgfx::math::vec3& value) noexcept {
    const float length2 = glm::dot(value, value);
    return length2 > 0.0f && std::isfinite(length2) ? std::sqrt(length2) : 0.0f;
}

}  // namespace

mgfx::scene::Scene buildDojoRoomShellScene(const DojoRoomEnvelope& env,
                                           const RoomShellParams& params) {
    using namespace mgfx;

    scene::Scene scene;
    scene::MeshData mesh;
    mesh.name = "procedural-dojo-wall-shell";
    mesh.sourceHasNormals = true;
    mesh.sourceHasUv0 = true;
    mesh.sourceHasTangents = true;
    mesh.sourceHasColors = true;

    // Emit one wall as four unique vertices. Keeping vertices split at wall
    // corners is deliberate: each plane owns a clean metric UV chart and tangent
    // frame instead of averaging incompatible frames across architectural seams.
    auto addWall = [&](const math::vec3& centre,
                       const math::vec3& halfU,
                       const math::vec3& halfV,
                       const math::vec3& normal) {
        const float halfULength = lengthOrZero(halfU);
        const float halfVLength = lengthOrZero(halfV);
        if (halfULength <= 0.0f || halfVLength <= 0.0f) return;

        const math::vec3 tangent = halfU / halfULength;
        const math::vec3 bitangent = halfV / halfVLength;
        const float handedness =
            glm::dot(glm::cross(normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
        const math::vec4 tangent4(tangent, handedness);
        const float uSpan = 2.0f * halfULength;
        const float vSpan = 2.0f * halfVLength;

        const std::uint32_t base = static_cast<std::uint32_t>(mesh.vertices.size());
        auto vertex = [&](const math::vec3& position, const math::vec2& uv) {
            scene::Vertex out{};
            out.position = position;
            out.normal = normal;
            out.uv = uv;
            out.color = params.wallColor;
            out.tangent = tangent4;
            mesh.vertices.push_back(out);
        };

        vertex(centre - halfU - halfV, math::vec2(0.0f, 0.0f));
        vertex(centre + halfU - halfV, math::vec2(uSpan, 0.0f));
        vertex(centre + halfU + halfV, math::vec2(uSpan, vSpan));
        vertex(centre - halfU + halfV, math::vec2(0.0f, vSpan));

        // Choose winding from the requested inward normal rather than relying
        // on double-sided rasterization. This makes the CPU scene self-consistent
        // and keeps draw routing identical to imported opaque architecture.
        const bool forwardWinding = glm::dot(glm::cross(halfU, halfV), normal) > 0.0f;
        if (forwardWinding) {
            mesh.indices.insert(mesh.indices.end(), {
                base + 0, base + 1, base + 2,
                base + 0, base + 2, base + 3,
            });
        } else {
            mesh.indices.insert(mesh.indices.end(), {
                base + 0, base + 2, base + 1,
                base + 0, base + 3, base + 2,
            });
        }
    };

    const float yMid = 0.5f * (env.floorY + env.ceilingY);
    const float yHalf = 0.5f * (env.ceilingY - env.floorY);
    const float zBack = env.forwardZ - env.halfZ;

    addWall(math::vec3(-env.halfX, yMid, env.forwardZ),
            math::vec3(0.0f, 0.0f, env.halfZ),
            math::vec3(0.0f, yHalf, 0.0f),
            math::vec3(1.0f, 0.0f, 0.0f));
    addWall(math::vec3(env.halfX, yMid, env.forwardZ),
            math::vec3(0.0f, 0.0f, env.halfZ),
            math::vec3(0.0f, yHalf, 0.0f),
            math::vec3(-1.0f, 0.0f, 0.0f));
    addWall(math::vec3(0.0f, yMid, zBack),
            math::vec3(env.halfX, 0.0f, 0.0f),
            math::vec3(0.0f, yHalf, 0.0f),
            math::vec3(0.0f, 0.0f, 1.0f));

    scene.materials.emplace_back();
    auto& material = scene.materials.back();
    material.name = "procedural-wall-fallback";
    material.baseColorFactor = math::vec4(1.0f);
    material.sourceFormat = "PROCEDURAL";
    // Safe factor-only fallback when external authoring data is missing or
    // rejected. Successful SceneStyle preparation replaces the same response
    // and adds the shared cooked texture recipe.
    style::applySurfaceResponse(material, style::brushedTitaniumRecipe());

    scene.meshes.push_back(std::move(mesh));
    scene::SceneObject object;
    object.name = "procedural-room/walls";
    object.mesh = 0;
    object.material = 0;
    object.metadata.emplace("mdojo:surface", "wall.panel");
    scene.objects.push_back(std::move(object));
    return scene;
}

}  // namespace mdojo
