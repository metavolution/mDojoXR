#include "mgfx/procedural2B/worlds/ArchiveStarfieldWall.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>

#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::worlds {
namespace {
struct Layer {
    std::string_view id;
    float amplitudeX;
    float amplitudeY;
    double periodSeconds;
    float displacementBound;
    float wallZ;
    float brightness;
};

// Motion is deterministic and strictly bounded in both axes. Each layer has
// one mesh and one draw; the permanent dark wall supplies full coverage.
constexpr std::array<Layer, kArchiveStarfieldLayerCount> kLayers{{
    {"archive-wall-stars-far",  0.10f, 0.03f, 40.0, 0.105f, -9.78f, 0.55f},
    {"archive-wall-stars-mid",  0.23f, 0.07f, 22.0, 0.241f, -9.73f, 0.72f},
    {"archive-wall-stars-near", 0.40f, 0.10f, 15.0, 0.413f, -9.68f, 0.95f},
}};
constexpr std::uint32_t kColumns = 14;
constexpr std::uint32_t kRows = 9;
constexpr std::uint32_t kStars = kColumns * kRows;
constexpr float kMaxRadius = 0.050f;

std::size_t share(std::size_t value, std::uint32_t percent) {
    return (value / 100u) * percent + ((value % 100u) * percent) / 100u;
}

SceneCompiler compilerFor(const WorldPlan& plan, const DomainDescriptor& domain) {
    if (domain.allowancePercent != 4u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid archive starfield allowance");
    auto budget = plan.policy.budget;
    auto admission = plan.policy.compiler;
    const auto percent = domain.allowancePercent;
    budget.maxTriangles = static_cast<std::uint32_t>(share(budget.maxTriangles, percent));
    budget.maxDrawBatches = static_cast<std::uint32_t>(share(budget.maxDrawBatches, percent));
    budget.maxTextureBytes = share(budget.maxTextureBytes, percent);
    admission.maxUniqueTriangles = share(admission.maxUniqueTriangles, percent);
    admission.maxVertices = share(admission.maxVertices, percent);
    admission.maxGeometryBytes = share(admission.maxGeometryBytes, percent);
    admission.maxInstances = share(admission.maxInstances, percent);
    admission.maxObjects = share(admission.maxObjects, percent);
    admission.maxMaterials = share(admission.maxMaterials, percent);
    return SceneCompiler("archive-starfield-v2/" + domain.id, plan.intent.seed, budget, admission);
}
} // namespace

std::optional<std::size_t> archiveStarfieldLayer(std::string_view domainId) noexcept {
    for (std::size_t i = 0; i < kLayers.size(); ++i)
        if (kLayers[i].id == domainId) return i;
    return std::nullopt;
}

float archiveStarfieldMaxDisplacement(std::size_t layer) noexcept {
    return layer < kLayers.size() ? kLayers[layer].displacementBound : 0.0f;
}

math::vec3 evaluateArchiveStarfieldOffset(std::size_t layer, double seconds) noexcept {
    if (layer >= kLayers.size() || !std::isfinite(seconds) || seconds < 0.0) return math::vec3(0.0f);
    const auto& spec = kLayers[layer];
    // Reduce time before multiplication so even long sessions stay finite.
    const double phase = (std::fmod(seconds, spec.periodSeconds) / spec.periodSeconds) *
                         (2.0 * std::numbers::pi_v<double>);
    return {spec.amplitudeX * static_cast<float>(std::sin(phase)),
            spec.amplitudeY * static_cast<float>(std::sin(2.0 * phase)), 0.0f};
}

CompiledWorld synthesizeArchiveStarfieldLayer(const WorldPlan& plan, const DomainDescriptor& domain) {
    const auto layer = archiveStarfieldLayer(domain.id);
    if (plan.intent.preset != WorldPreset::ArchiveCyanGrid || domain.kind != DomainKind::Sky || !layer)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid archive starfield domain");
    auto compiler = compilerFor(plan, domain);
    // Charge the predictable construction footprint before temporary vectors.
    compiler.checkMeshCapacity(kStars * 4u, kStars * 6u);
    const auto& spec = kLayers[*layer];
    SemanticMaterialSpec material{};
    material.name = std::string(spec.id);
    material.role = SemanticMaterialRole::LivingLuminaire;
    material.baseColorFactor = {spec.brightness, spec.brightness, spec.brightness, 1.0f};
    material.emissiveFactor = {spec.brightness * 0.70f, spec.brightness * 0.85f, spec.brightness};
    const auto materialIndex = compiler.addSemanticMaterial(material);

    scene::MeshData mesh;
    mesh.name = std::string(spec.id);
    mesh.sourceHasNormals = mesh.sourceHasUv0 = mesh.sourceHasTangents = mesh.sourceHasColors = true;
    mesh.vertices.reserve(kStars * 4u);
    mesh.indices.reserve(kStars * 6u);
    auto rng = SeedTree(plan.intent.seed).indexed(kArchiveStarfieldWallVersion, *layer).stream();
    // The axis margins cover the maximum translation, diamond radius and a
    // small numeric guard, so the entire swept star stays inside the wall.
    const float xMin = -6.8f + spec.amplitudeX + kMaxRadius + 0.01f;
    const float xMax =  6.8f - spec.amplitudeX - kMaxRadius - 0.01f;
    const float yMin = plan.layout.floorY + 0.02f + spec.amplitudeY + kMaxRadius + 0.01f;
    const float yMax = plan.layout.floorY + 5.48f - spec.amplitudeY - kMaxRadius - 0.01f;
    const float z = plan.layout.centerZ + spec.wallZ;
    for (std::uint32_t row = 0; row < kRows; ++row) {
        for (std::uint32_t col = 0; col < kColumns; ++col) {
            const float u = (static_cast<float>(col) + rng.range(0.15f, 0.85f)) / static_cast<float>(kColumns);
            const float v = (static_cast<float>(row) + rng.range(0.15f, 0.85f)) / static_cast<float>(kRows);
            const float x = xMin + (xMax - xMin) * u;
            const float y = yMin + (yMax - yMin) * v;
            const float radius = rng.range(0.014f, kMaxRadius);
            const float intensity = rng.range(0.65f, 1.0f);
            const math::vec4 color(intensity, intensity, intensity, 1.0f);
            const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
            // Left, bottom, right, top: counter-clockwise from the room (+Z).
            mesh.vertices.push_back({{x-radius,y,z}, {0,0,1}, {0,0.5f}, color, {1,0,0,1}});
            mesh.vertices.push_back({{x,y-radius,z}, {0,0,1}, {0.5f,0}, color, {1,0,0,1}});
            mesh.vertices.push_back({{x+radius,y,z}, {0,0,1}, {1,0.5f}, color, {1,0,0,1}});
            mesh.vertices.push_back({{x,y+radius,z}, {0,0,1}, {0.5f,1}, color, {1,0,0,1}});
            mesh.indices.insert(mesh.indices.end(), {base,base+1u,base+2u, base,base+2u,base+3u});
        }
    }
    const auto meshIndex = compiler.addMesh(std::move(mesh), false, false);
    compiler.addObject(std::string(spec.id), meshIndex, materialIndex, math::mat4(1.0f), false);
    return compiler.finalize(nullptr);
}
} // namespace mgfx::procedural2B::worlds
