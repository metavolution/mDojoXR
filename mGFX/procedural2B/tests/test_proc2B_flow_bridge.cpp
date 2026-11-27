#include "../src/worlds/PreparedFlowMotif.h"
#include "mgfx/procedural2B/core/PlacementValidation.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace mgfx::procedural2B;
namespace w = mgfx::procedural2B::worlds;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
const w::CompiledDomain& domain(const w::CompiledComposition& c, const char* name) {
    const auto found = std::find_if(c.domains.begin(), c.domains.end(),
        [name](const auto& d) { return d.id == name; });
    require(found != c.domains.end(), "required domain missing");
    return *found;
}
}

int main() {
    try {
        static_assert(static_cast<unsigned>(w::WorldPreset::FlowSanctuary) == 21u);
        static_assert(static_cast<unsigned>(w::WorldPreset::FlowBridge) == 22u);
        w::WorldIntent intent;
        intent.preset = w::WorldPreset::FlowBridge;
        intent.density = 1.0f;
        intent.botany = 0.0f;
        intent.circuitry = 0.0f;
        intent.starfield = false;
        const auto policy = resolveGenerationPolicy(PerformanceTier::High, intent.density, false);
        const auto plan = w::prepareWorldPlan(intent, policy);
        require(plan.layout.hallHalfWidth == 8.0f && plan.layout.hallHalfDepth == 9.0f &&
                plan.layout.ceilingHeight == 5.0f, "wrong bridge proportions");
        for (const auto* id : {"court", "architecture", "flow-inserts"}) {
            const auto d = std::find_if(plan.domains.begin(), plan.domains.end(),
                [id](const auto& value) { return value.id == id; });
            require(d != plan.domains.end() && d->required, "required domain not admitted");
        }
        require(std::none_of(plan.domains.begin(), plan.domains.end(),
                [](const auto& d) { return d.kind == w::DomainKind::Garden; }),
                "bridge must not synthesize garden content");
        auto botanicalIntent = intent;
        botanicalIntent.botany = 1.0f;
        bool botanicalRejected = false;
        try { (void)w::prepareWorldPlan(botanicalIntent, policy); }
        catch (const GenerationAdmissionError&) { botanicalRejected = true; }
        require(botanicalRejected, "bridge must reject a botanical request");
        const BoxDeckKeepoutField keepout;
        const auto composition = w::compileComposition(plan, keepout);
        const auto& insert = domain(composition, "flow-inserts");
        require(insert.placementCertified && insert.placementWorkItems && insert.clearanceLowerBound,
                "flow placement not certified");
        const auto& scene = insert.world.scene;
        require(scene.objects.size() == 2u && scene.objects[0].name == "flow_bridge_left" &&
                scene.objects[1].name == "flow_bridge_right", "bridge insert identities changed");
        require(scene.objects[0].mesh == scene.objects[1].mesh, "motif mesh not shared");
        require(scene.metadata.at("proc2B.flow_motif_sha256") == w::prepareFlowMotif(intent.seed).semanticSha256,
                "bridge motif source identity changed");
        const unsigned ids[] = {2u, 5u};
        for (std::size_t i = 0; i < 2u; ++i) {
            const auto bay = std::find_if(plan.layout.wallBays.begin(), plan.layout.wallBays.end(),
                [id = ids[i]](const auto& b) { return b.id == id; });
            require(bay != plan.layout.wallBays.end(), "missing bridge frame");
            const auto& transform = scene.objects[i].transform;
            const mgfx::math::vec3 u(transform[0]), v(transform[1]), n(transform[2]);
            require(glm::length(mgfx::math::vec3(transform[3]) - bay->attachment.origin) < 1e-5f &&
                    glm::length(u - bay->attachment.axisU) < 1e-5f &&
                    glm::length(v - bay->attachment.axisV) < 1e-5f &&
                    glm::length(n - bay->attachment.normal) < 1e-5f &&
                    glm::length(glm::cross(u, v) - n) < 1e-5f,
                    "placement is not the rigid metric support frame");
        }
        require(std::abs(scene.objects[0].transform[3].z - scene.objects[1].transform[3].z) > 1.0f,
                "bridge placements must have distinct focal positions");
        const auto& court = domain(composition, "court");
        const auto& architecture = domain(composition, "architecture");
        require(court.placementCertified && architecture.placementCertified, "shell or court is uncertified");
        auto restricted = policy;
        restricted.compiler.maxVertices = 20'000u;
        bool rejected = false;
        try { (void)w::compileComposition(w::prepareWorldPlan(intent, restricted), keepout); }
        catch (const GenerationAdmissionError& e) { rejected = e.reason == AdmissionFailure::GeometryBudget; }
        require(rejected, "insufficient geometry budget did not reject");
        std::cout << "bridge semantic=" << composition.plan.layout.semanticSha256
                  << " content=" << composition.contentSha256
                  << " motif=" << scene.metadata.at("proc2B.flow_motif_sha256")
                  << " insert_objects=" << scene.objects.size()
                  << " insert_vertices=" << scene.meshes.at(scene.objects[0].mesh).vertices.size()
                  << " insert_indices=" << scene.meshes.at(scene.objects[0].mesh).indices.size() << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Flow bridge contract failed: " << e.what() << '\n';
        return 1;
    }
}
