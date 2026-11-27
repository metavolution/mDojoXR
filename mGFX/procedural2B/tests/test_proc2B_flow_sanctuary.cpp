#include "../src/worlds/PreparedFlowMotif.h"
#include "mgfx/procedural2B/core/PlacementValidation.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"
#include "mgfx/scene/TexturePayload.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace mgfx::procedural2B;
namespace w = mgfx::procedural2B::worlds;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
const w::CompiledDomain& inserts(const w::CompiledComposition& composition) {
    const auto it = std::find_if(composition.domains.begin(), composition.domains.end(),
        [](const auto& domain) { return domain.id == "flow-inserts"; });
    require(it != composition.domains.end(), "missing insert domain");
    return *it;
}
const w::CompiledDomain& domain(const w::CompiledComposition& composition, const char* id) {
    const auto it = std::find_if(composition.domains.begin(), composition.domains.end(),
        [id](const auto& d) { return d.id == id; });
    require(it != composition.domains.end(), "missing surface domain");
    return *it;
}
void checkSurface(const w::CompiledDomain& d, const char* materialName, const char* objectName,
                  PerformanceTier tier, bool selectiveUnlit) {
    const auto& scene = d.world.scene;
    const auto material = std::find_if(scene.materials.begin(), scene.materials.end(),
        [materialName](const auto& m) { return m.name == materialName; });
    require(material != scene.materials.end(), "missing surface material");
    const auto checkTexture = [&](mgfx::scene::TextureIndex index, mgfx::scene::TextureSource::Role role) {
        require(index != mgfx::scene::kNoTexture && index < scene.textures.size(), "missing cooked texture");
        const auto& texture = scene.textures[index];
        require(texture.role == role && texture.wrapU == mgfx::scene::TextureSource::Wrap::Repeat &&
                texture.wrapV == mgfx::scene::TextureSource::Wrap::Repeat && texture.preparedPayload,
                "wrong surface texture role or wrap");
        const auto& payload = *texture.preparedPayload;
        const unsigned resolution = tier == PerformanceTier::Low ? 64u : 128u;
        require(payload.width() == resolution && payload.height() == resolution &&
                payload.mips().size() == mgfx::scene::fullTextureMipLevels(resolution, resolution) &&
                mgfx::scene::validateTexturePayload(payload).ok, "invalid or incomplete surface mip chain");
    };
    checkTexture(material->baseColor, mgfx::scene::TextureSource::Role::Color);
    if (std::string(materialName).find("timber") != std::string::npos) {
        const auto& source = scene.textures[material->baseColor];
        require(source.uri == "procedural2B://flow-sanctuary/timber-v2_basecolor",
                "timber texture identity must follow its evaluator revision");
        const auto& payload = *source.preparedPayload;
        const auto base = payload.mips().front();
        unsigned lo = 255u, hi = 0u;
        for (std::size_t i = base.offset; i < base.offset + base.size; i += 4u) {
            const unsigned red = payload.bytes()[i];
            lo = std::min(lo, red); hi = std::max(hi, red);
        }
        require(hi > lo && hi - lo <= 16u, "timber grain must remain subtle but visible");
    }
    if (material->normal != mgfx::scene::kNoTexture) {
        checkTexture(material->normal, mgfx::scene::TextureSource::Role::Normal);
        checkTexture(material->metallicRoughness, mgfx::scene::TextureSource::Role::ScalarData);
        require(material->occlusion == material->metallicRoughness, "ORM channels diverged");
    } else {
        require(selectiveUnlit && material->unlit && material->metallicRoughness == mgfx::scene::kNoTexture,
                "only selective unlit surfaces omit PBR maps");
    }
    const auto object = std::find_if(scene.objects.begin(), scene.objects.end(),
        [objectName](const auto& o) { return o.name == objectName; });
    require(object != scene.objects.end(), "missing surface object");
    const auto& mesh = scene.meshes.at(object->mesh);
    require(!mesh.vertices.empty() && mesh.vertices.size() % 4u == 0u, "invalid surface mesh");
    for (std::size_t base = 0; base < mesh.vertices.size(); base += 4u) {
        const auto& a = mesh.vertices[base];
        for (unsigned i : {1u, 3u}) {
            const auto& b = mesh.vertices[base + i];
            const auto dp = b.position - a.position;
            const auto duv = b.uv - a.uv;
            require(std::abs(glm::length(dp) - glm::length(duv)) < 1e-4f,
                    "surface UV scale is not one repeat per metre");
            const mgfx::math::vec3 t(a.tangent);
            const auto bitangent = glm::cross(a.normal, t) * a.tangent.w;
            require(glm::length(dp - (t * duv.x + bitangent * duv.y)) < 1e-4f,
                    "surface tangent basis disagrees with metric UVs");
        }
    }
    std::size_t bytes = 0;
    for (const auto& texture : scene.textures)
        if (texture.preparedPayload && texture.uri.find("procedural2B://flow-sanctuary/") == 0u)
            bytes += texture.preparedPayload->bytes().size();
    require(bytes <= 2u * 3u * (128u * 128u * 4u * 4u / 3u + 16u), "surface texture budget is unbounded");
}
}

int main() {
    try {
        static_assert(static_cast<unsigned>(w::WorldPreset::Zen) == 0u);
        static_assert(static_cast<unsigned>(w::WorldPreset::FlowRealizations) == 13u);
        static_assert(static_cast<unsigned>(w::WorldPreset::ArchiveLeafGrove) == 20u);
        static_assert(static_cast<unsigned>(w::WorldPreset::FlowSanctuary) == 21u);
        w::WorldIntent intent;
        intent.preset = w::WorldPreset::FlowSanctuary;
        intent.density = 0.0f;
        intent.botany = 0.0f;
        intent.starfield = false;
        const auto policy = resolveGenerationPolicy(PerformanceTier::High, intent.density, false);
        const auto plan = w::prepareWorldPlan(intent, policy);
        unsigned total = 0;
        for (const auto& d : plan.domains) total += d.allowancePercent;
        require(total <= 100u, "domain allowance exceeds whole-world budget");
        for (const auto* id : {"court", "architecture", "flow-inserts"}) {
            const auto it = std::find_if(plan.domains.begin(), plan.domains.end(),
                [id](const auto& d) { return d.id == id; });
            require(it != plan.domains.end() && it->required, "missing required domain");
        }
        const BoxDeckKeepoutField keepout;
        const auto first = w::compileComposition(plan, keepout);
        const auto second = w::compileComposition(plan, keepout);
        require(first.contentSha256 == second.contentSha256 &&
                first.plan.layout.semanticSha256 == second.plan.layout.semanticSha256,
                "composition is not deterministic");
        w::WorldIntent defaultIntent;
        defaultIntent.preset = w::WorldPreset::FlowSanctuary;
        for (const auto tier : {PerformanceTier::Low, PerformanceTier::Med, PerformanceTier::High}) {
            const auto tierPolicy = resolveGenerationPolicy(tier, defaultIntent.density, true);
            const auto composition = w::compileComposition(w::prepareWorldPlan(defaultIntent, tierPolicy), keepout);
            const bool selective = tierPolicy.budget.selectiveUnlitArchitecture;
            checkSurface(domain(composition, "court"), "flow_sanctuary_deck_timber", "court_walkable_floor", tier, selective);
            checkSurface(domain(composition, "architecture"), "flow_sanctuary_frame_timber", "structural_frame", tier, selective);
            checkSurface(domain(composition, "architecture"), "flow_sanctuary_plaster", "wall_surface_3", tier, selective);
        }
        auto textureRestricted = policy;
        textureRestricted.budget.maxTextureBytes = 1u;
        bool textureRejected = false;
        try { (void)w::compileComposition(w::prepareWorldPlan(intent, textureRestricted), keepout); }
        catch (const GenerationAdmissionError& e) { textureRejected = e.reason == AdmissionFailure::TextureBudget; }
        require(textureRejected, "insufficient texture allowance must reject the composition");
        const auto& d = inserts(first);
        require(d.placementCertified && d.placementWorkItems > 0u && d.clearanceLowerBound.has_value(),
                "insert geometry was not placement certified");
        const auto& scene = d.world.scene;
        require(scene.objects.size() == 2u && scene.objects[0].name == "flow_sanctuary_left" &&
                scene.objects[1].name == "flow_sanctuary_right", "expected both required inserts");
        require(scene.objects[0].mesh == scene.objects[1].mesh, "inserts do not share source mesh");
        const auto source = w::prepareFlowMotif(intent.seed);
        require(scene.metadata.at("proc2B.flow_motif_sha256") == source.semanticSha256 &&
                scene.metadata.at("proc2B.flow_motif_provenance") == source.provenance,
                "insert motif identity differs from the shared flow source");
        require(std::stoull(scene.metadata.at("proc2B.flow_source_work_units")) +
                    std::stoull(scene.metadata.at("proc2B.flow_lowering_work_limit")) +
                    std::stoull(scene.metadata.at("proc2B.flow_extrusion_work_reserve")) ==
                    w::kPreparedFlowMaxWorkUnits &&
                std::stoull(scene.metadata.at("proc2B.flow_working_envelope_bytes")) == 20ull * 1024u * 1024u,
                "flow source and lowering work envelope is inconsistent");
        const auto& mesh = scene.meshes.at(scene.objects[0].mesh);
        require(!mesh.indices.empty(), "insert references empty geometry");
        const auto [lo, hi] = std::minmax_element(mesh.vertices.begin(), mesh.vertices.end(),
            [](const auto& a, const auto& b) { return a.position.z < b.position.z; });
        require(std::abs(lo->position.z) < 1e-6f && std::abs(hi->position.z - 0.012f) < 1e-6f,
                "relief base and depth do not meet the wall plane");
        for (const auto& object : scene.objects) {
            const auto& t = object.transform;
            const mgfx::math::vec3 u(t[0]), v(t[1]), n(t[2]);
            require(std::abs(glm::length(u) - 1.0f) < 1e-5f &&
                    std::abs(glm::length(v) - 1.0f) < 1e-5f &&
                    std::abs(glm::length(n) - 1.0f) < 1e-5f &&
                    glm::length(glm::cross(u, v) - n) < 1e-5f,
                    "wall transform distorts metric strokes");
            require(std::abs(std::abs(t[3].x) - (plan.layout.hallHalfWidth - 0.09f)) < 1e-5f,
                    "relief base is not on the shell's inner face");
            const unsigned bayId = object.name == "flow_sanctuary_left" ? 2u : 3u;
            const auto bay = std::find_if(plan.layout.wallBays.begin(), plan.layout.wallBays.end(),
                [bayId](const auto& b) { return b.id == bayId; });
            require(bay != plan.layout.wallBays.end() &&
                    glm::length(mgfx::math::vec3(t[3]) - bay->attachment.origin) < 1e-5f &&
                    glm::length(u - bay->attachment.axisU) < 1e-5f &&
                    glm::length(v - bay->attachment.axisV) < 1e-5f &&
                    glm::length(n - bay->attachment.normal) < 1e-5f,
                    "relief does not match the prepared wall frame");
            const auto point = mgfx::math::vec3(t * mgfx::math::vec4(mesh.vertices[mesh.indices[0]].position, 1.0f));
            BoxDeckKeepoutField collision(point, {0.05f, 0.05f, 0.05f});
            mgfx::scene::Scene single = scene;
            single.objects = {object};
            PlacementValidationPolicy placement;
            placement.fieldLipschitz = 1.0f;
            placement.maxDisplacementByObject = {0.0f};
            placement.solidKindByObject = {PlacementSolidKind::ConservativeBounds};
            placement.protectedPoint = point;
            require(validatePlacement(single, collision, placement).status != PlacementStatus::Clear,
                    "keepout failed to reject referenced insert geometry");
        }
        auto restricted = policy;
        restricted.compiler.maxVertices = 20'000u;
        const auto restrictedPlan = w::prepareWorldPlan(intent, restricted);
        bool rejected = false;
        try { (void)w::compileComposition(restrictedPlan, keepout); }
        catch (const GenerationAdmissionError& e) { rejected = e.reason == AdmissionFailure::GeometryBudget; }
        require(rejected, "insufficient geometry cap must reject the composition");
        std::cout << "Flow sanctuary composition contract passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Flow sanctuary contract failed: " << e.what() << '\n';
        return 1;
    }
}
