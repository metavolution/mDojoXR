#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "app/Room03b2RecipeGrammar.h"
#include "app/Room05cRecipeGrammar.h"
#include "app/Room05bSelection.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "render/procedural2B/Room03BSceneCompaction.h"

namespace {
namespace recipe = mdojo::room03b2;
namespace recipe03b = mdojo::room03b;
int checks = 0;
int failures = 0;
void require(bool condition, const char* message) {
    ++checks;
    if (!condition) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

std::expected<mdojo::room05b::Recipe, mdojo::room05b::Error> allocationFailure(std::string_view) {
    throw std::bad_alloc{};
}

void checkFlowEvidenceAdmission() {
    using namespace mdojo;
    std::optional<room03b2::Tier> tier;
    require(!detail::parseProc2BExplicitTier<allocationFailure>("bad", tier) &&
            !detail::isValidProc2BRecipeToken<allocationFailure>("bad"),
            "noexcept descriptor admission must reject parser allocation failure");
    Room03B2Facts facts;
    facts.requestedUri = "procedural2B://room05b?version=1&seed=42&density=1";
    facts.uri = facts.requestedUri + "&tier=high";
    facts.tierName = "high";
    facts.intentSha256 = facts.semanticSha256 = facts.outputSha256 = facts.modulesSha256 = std::string(64, 'a');
    facts.replayItemLimit = 150;
    facts.replayItems = facts.staticBatches = 3;
    facts.nativeTextureByteLimit = 1;
    for (const char* id : {"court", "architecture", "flow-inserts"}) {
        Room03B2DomainFacts domain;
        domain.id = id;
        domain.contentSha256 = std::string(64, 'b');
        domain.uniqueTriangles = domain.expandedTriangles = domain.placementWorkItems = 1;
        domain.placementCertified = true;
        facts.domains.push_back(std::move(domain));
    }
    facts.uniqueTriangles = facts.expandedTriangles = 3;
    require(room03b2FactsValid(facts), "complete three-domain Flow Bridge facts are accepted");
    for (unsigned mutation = 0; mutation < 4; ++mutation) {
        auto bad = facts;
        if (mutation == 0) bad.requestedUri = "procedural2B://room05b?seed=nope";
        if (mutation == 1) bad.domains.push_back(bad.domains.back());
        if (mutation == 2) bad.domains[2].id = "garden";
        if (mutation == 3) std::swap(bad.domains[0], bad.domains[1]);
        bool accepted = false;
        try { accepted = room03b2FactsValid(bad); }
        catch (...) { require(false, "malformed Bridge facts must return false rather than throw"); }
        require(!accepted, "malformed request and noncanonical Bridge domains must reject");
    }
    SceneWorkloadIdentity identity;
    identity.room = "room05b";
    identity.adoption.emplace();
    identity.adoption->roomAdopted = true;
    identity.adoption->effectiveRoom = "room05b";
    identity.adoption->requestedProceduralUri = facts.requestedUri;
    identity.adoption->room03b2 = facts;
    const auto accepted = sceneWorkloadIdentityJson(identity);
    require(accepted["recipe"]["requestedUri"] == facts.requestedUri,
            "scene identity accepts exactly bound Bridge request");
    identity.adoption->requestedProceduralUri = facts.uri; // Same effective recipe, different request.
    bool rejected = false;
    try { (void)sceneWorkloadIdentityJson(identity); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "scene identity rejects an explicit-tier substitution for an omitted-tier request");
}

struct MockStaticBatch {
    std::uint32_t meshIndex = 0;
    std::uint32_t materialIndex = 0;
    std::uint32_t firstInstance = 0;
    std::uint32_t instanceCount = 0;
    mgfx::math::BoundingSphere bounds{};
    std::vector<mgfx::math::BoundingSphere> chunkBounds{};
    bool castShadows = true;
    bool windSway = false;
};

void checkRoom03BGrammarAndSceneCompaction() {
    // 1. All 6 variants and their aliases must parse and canonicalize deterministically.
    for (const auto& vd : recipe03b::kVariantDescriptors) {
        const auto byName = recipe03b::parse("room03b-" + std::string(vd.name));
        const auto byAlias = recipe03b::parse("room03B-" + std::string(vd.alias));
        const auto byQuery = recipe03b::parse("procedural2B://room03b?world=" + std::string(vd.alias));
        require(byName && byAlias && byQuery &&
                    byName->worldKind == vd.kind &&
                    recipe03b::canonicalUri(*byName) == recipe03b::canonicalUri(*byAlias) &&
                    recipe03b::canonicalUri(*byName) == recipe03b::canonicalUri(*byQuery),
                "Room03B variant names, aliases, and world= queries must canonicalize identically");
    }

    // 2. Implicit dark-only shorthand promotes default Zen world to BioCyberBlend,
    //    and portal=open defaults starfield=true unless explicitly overridden.
    const auto darkImplicit = recipe03b::parse("procedural2B://room03b?dark=0.75");
    require(darkImplicit && darkImplicit->worldKind == recipe03b::WorldKind::BioCyberBlend &&
                std::abs(darkImplicit->darkSideAlignment - 0.75f) < 1e-6f,
            "Room03B implicit dark query must promote default Zen world to BioCyberBlend");
    const auto darkExplicitZen = recipe03b::parse("procedural2B://room03b?world=zen&dark=0.75");
    require(darkExplicitZen && darkExplicitZen->worldKind == recipe03b::WorldKind::ZenBotanicalDojo,
            "Room03B explicit world=zen must not be promoted by dark=");

    const auto portalStarDefault = recipe03b::parse("procedural2B://room03b?portal=hangar");
    const auto portalStarOff = recipe03b::parse("procedural2B://room03b?portal=hangar&starfield=0");
    require(portalStarDefault && portalStarDefault->openFrontPortal && portalStarDefault->starfield &&
                portalStarOff && portalStarOff->openFrontPortal && !portalStarOff->starfield,
            "Room03B portal=hangar must default starfield=1 while respecting explicit starfield=0");

    auto pinned = *portalStarDefault;
    pinned.seedCandidates = 4u;
    recipe03b::pinRecipe(pinned, recipe03b::Tier::Med);
    require(pinned.seedCandidates == 1u && pinned.explicitTier == recipe03b::Tier::Med &&
                recipe03b::canonicalUri(pinned).find("tier=med") != std::string::npos,
            "Room03B pinRecipe must pin seedCandidates=1 and explicit tier");

    for (std::string_view bad : {
             "", "room03b-unknown", "procedural2B://room03b?",
             "procedural2B://room03b?tier=low", "procedural2B://room03b?candidates=0",
             "procedural2B://room03b?candidates=9", "procedural2B://room03b?dark=0.5&alignment=0.5"}) {
        require(!recipe03b::parse(bad), "Room03B must reject invalid or duplicate recipe tokens");
    }

    // 3. Static batch coalescing (`compactRoom03BStaticBatchVector`):
    //    Contiguous compatible slices merge; non-contiguous, windSway, or mismatched slices stay separate.
    std::vector<MockStaticBatch> batches{
        {.meshIndex = 2, .materialIndex = 3, .firstInstance = 0, .instanceCount = 4,
         .bounds = {{-2.0f, 0.0f, 0.0f}, 1.0f}, .castShadows = true, .windSway = false},
        {.meshIndex = 2, .materialIndex = 3, .firstInstance = 4, .instanceCount = 6,
         .bounds = {{2.0f, 0.0f, 0.0f}, 1.0f}, .castShadows = true, .windSway = false},
        // Non-contiguous firstInstance (12 != 10) -> must NOT merge:
        {.meshIndex = 2, .materialIndex = 3, .firstInstance = 12, .instanceCount = 3,
         .bounds = {{0.0f, 1.0f, 0.0f}, 1.0f}, .castShadows = true, .windSway = false},
        // Contiguous with previous (15 == 12 + 3), but windSway=true -> must NOT merge:
        {.meshIndex = 2, .materialIndex = 3, .firstInstance = 15, .instanceCount = 2,
         .bounds = {{0.0f, 2.0f, 0.0f}, 1.0f}, .castShadows = true, .windSway = true},
    };
    mdojo::procedural2B::compactRoom03BStaticBatchVector(batches);
    require(batches.size() == 3 &&
                batches[0].firstInstance == 0 && batches[0].instanceCount == 10 &&
                batches[0].bounds.radius >= 3.0f &&
                batches[1].firstInstance == 12 && batches[1].instanceCount == 3 &&
                batches[2].firstInstance == 15 && batches[2].instanceCount == 2 && batches[2].windSway,
            "compactRoom03BStaticBatchVector must coalesce only contiguous non-wind compatible batches with union bounds");

    // 4. Sub-scene compaction (`extractCompactedSubScene`):
    mgfx::scene::Scene src{};
    src.sourcePath = "procedural2B://room03b";
    src.textures.resize(3);
    src.textures[0].uri = "tex0";
    src.textures[1].uri = "tex1";
    src.textures[2].uri = "tex2";
    src.materials.resize(2);
    src.materials[0].baseColor = 2;
    src.materials[1].baseColor = 1;
    src.materials[1].emissive = 2;
    src.meshes.resize(3);
    src.objects.resize(3);
    src.objects[0].mesh = 2;
    src.objects[0].material = 0;
    src.objects[1].mesh = 1;
    src.objects[1].material = 1;
    src.objects[2].mesh = 2;
    src.objects[2].material = 1;

    const std::size_t selectedIndices[] = {1, 2, 99};
    const auto sub = mdojo::procedural2B::extractCompactedSubScene(src, selectedIndices, "#arch_static");
    require(sub.sourcePath == "procedural2B://room03b#arch_static" &&
                sub.objects.size() == 2 &&
                sub.meshes.size() == 2 &&
                sub.materials.size() == 1 &&
                sub.textures.size() == 2 &&
                sub.objects[0].mesh == 0 && sub.objects[0].material == 0 &&
                sub.objects[1].mesh == 1 && sub.objects[1].material == 0 &&
                sub.materials[0].baseColor == 0 && sub.materials[0].emissive == 1,
            "extractCompactedSubScene must compact selected objects and densely remap meshes, materials, and textures");
}
} // namespace

int main(int argc, char** argv) {
    // Also supplies a small independent C++ endpoint for Python wire-parity checks.
    if (argc == 3 && std::string_view(argv[1]) == "--canonical") {
        auto value = recipe::parse(argv[2]);
        if (!value) return 2;
        std::cout << recipe::canonicalUri(*value) << '\n';
        return 0;
    }
    if (argc != 1) return 2;
    checkFlowEvidenceAdmission();
    const std::string flow = "procedural2B://room05c?version=1&seed=42&density=1&tier=high";
    const auto flowRecipe = mdojo::room05c::parse(flow);
    require(flowRecipe && mdojo::room05c::canonicalUri(*flowRecipe) == flow,
            "Room05c canonical recipe must round trip");
    for (std::string_view bad : {"room05c", "procedural2B://room05c?version=2",
            "procedural2B://room05c?seed=1&seed=2", "procedural2B://room05c?world=zen",
            "procedural2B://room05c?tier=desktop", "procedural2B://room05c?density=nan"})
        require(!mdojo::room05c::parse(bad), "Room05c rejects foreign, malformed or unsupported recipes");
    const std::string bridge = "procedural2B://room05b?version=1&seed=42&density=1&tier=high";
    const auto bridgeRecipe = mdojo::room05b::parse(bridge);
    require(bridgeRecipe && mdojo::room05b::canonicalUri(*bridgeRecipe) == bridge,
            "Flow Bridge has its own round-tripping identity");
    require(!mdojo::room05c::parse(bridge) && !mdojo::room05b::parse(flow) &&
            !mdojo::isRoom05bUri("room05b"), "Flow room hosts and legacy bare names remain distinct");
    require(mdojo::findProc2BModernRoomByUri(bridge)->workloadId == "room05b" &&
            mdojo::resolveProc2BModernReplacementTier(bridge, true, mdojo::room03b2::Tier::Med) ==
                mdojo::room03b2::Tier::High, "Flow Bridge admission and replacement tier agree");
    for (std::string_view bad : {"room05b", "procedural2B://room05b?version=2",
            "procedural2B://room05b?seed=1&seed=2", "procedural2B://room05b?world=zen",
            "procedural2B://room05b?tier=desktop", "procedural2B://room05b?density=nan"})
        require(!mdojo::room05b::parse(bad), "Flow Bridge rejects malformed or foreign controls");
    const std::string old = "procedural2B://room03b2?version=1&world=zen&seed=42&density=1"
        "&warmth=0.5&curvature=0.5&symmetry=0.5&patina=0.5&emission=0.5&morphology=1"
        "&starfield=1&portal=0&animate=1&breathing=1&pulse=1&wind=0.25&intensity=1&speed=1";
    for (const auto& uri : {old, old + "&pulsepath=loop"}) {
        const auto parsed = recipe::parse(uri);
        require(parsed && parsed->pulsePath == recipe::PulsePath::Loop &&
                    recipe::canonicalUri(*parsed) == old,
                "old and explicit-loop recipes must retain their exact canonical identity");
    }
    const auto alternate = old + "&pulsepath=pingpong";
    auto parsed = recipe::parse(alternate);
    require(parsed && parsed->pulsePath == recipe::PulsePath::PingPong &&
                recipe::canonicalUri(*parsed) == alternate,
            "returning pulse must be independently selectable and canonical");
    for (std::string_view suffix : {"pulsepath=", "pulsepath=unknown", "pulsepath=1",
                                   "pulsepath=loop&pulsepath=pingpong"})
        require(!recipe::parse(old + '&' + std::string(suffix)),
                "malformed and duplicate path controls must reject");
    for (std::string_view controls : {"", "&animate=0", "&pulse=0", "&breathing=0", "&speed=0"}) {
        const auto value = recipe::parse("procedural2B://room03b2?pulsepath=pingpong" + std::string(controls));
        require(value && value->pulsePath == recipe::PulsePath::PingPong,
                "path selection must remain orthogonal to other animation controls");
        if (value) {
            const auto roundTrip = recipe::parse(recipe::canonicalUri(*value));
            require(roundTrip && recipe::canonicalUri(*roundTrip) == recipe::canonicalUri(*value),
                    "new recipes must round-trip without losing controls");
        }
    }
    require(!mdojo::room03b::parse("procedural2B://room03b?pulsepath=pingpong"),
            "Room03B grammar must not inherit successor-only controls");
    checkRoom03BGrammarAndSceneCompaction();
    std::cout << "Room03B2 recipe: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
