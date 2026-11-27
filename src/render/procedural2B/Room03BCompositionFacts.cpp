#include "render/procedural2B/Room03BCompositionDetails.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include "mgfx/procedural2B/core/ModuleRegistry.h"
#include "render/procedural2B/Room03BComposition.h"

namespace mdojo::procedural2B::detail {

using namespace mgfx::procedural2B;

namespace {

void accumulateDomainGeometryMetrics(const CompiledWorld& domain, Room03BDomainFacts& facts) noexcept {
    for (const auto& mesh : domain.scene.meshes) {
        facts.uniqueTriangles += mesh.indices.size() / 3u;
    }
    for (const auto& obj : domain.scene.objects) {
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= domain.scene.meshes.size()) continue;
        const std::size_t meshTris =
            domain.scene.meshes[static_cast<std::size_t>(obj.mesh)].indices.size() / 3u;
        const std::size_t instCount = std::max<std::size_t>(1u, obj.instanceTransforms.size());
        facts.expandedTriangles += meshTris * instCount;
        facts.instances += instCount;
    }
}

struct DomainView {
    std::string_view id;
    const CompiledWorld* world;
    bool assessKeepout;
};

} // namespace

void sealRoom03BCompositionFacts(
    Room03BCompiledComposition& out,
    const ResolvedProc2BBudget& totalBudget,
    double compileMs) {
    const std::string_view variantStr = room03BWorldVariantName(out.parsed.worldKind);
    const std::string_view tierStr = performanceTierName(out.tier);

    Sha256Hasher recipeHasher;
    recipeHasher.updateString("mdojoxr.room03b.recipe.v2|");
    recipeHasher.updateString(out.parsed.canonicalUri);
    recipeHasher.updateString("|");
    recipeHasher.updateString(tierStr);
    const std::string recipeSha = recipeHasher.finalizeHex();
    const std::string modulesSha = sha256Hex(kconfigModuleSummary());

    Sha256Hasher budgetHasher;
    budgetHasher.updateString("mdojoxr.room03b.budget.v2|");
    budgetHasher.updateString(tierStr);
    budgetHasher.updatePod(totalBudget.clampedDensity);
    budgetHasher.updatePod(totalBudget.maxTriangles);
    budgetHasher.updatePod(totalBudget.maxTextureBytes);
    budgetHasher.updatePod(totalBudget.maxExtendedPbrMaterials);
    budgetHasher.updatePod(static_cast<std::uint8_t>(totalBudget.selectiveUnlitArchitecture ? 1u : 0u));
    budgetHasher.updatePod(kRoom03BReplayItemLimit);
    const std::string budgetSha = budgetHasher.finalizeHex();

    Sha256Hasher outputHasher;
    outputHasher.updateString("mdojoxr.room03b.output.v2|");
    outputHasher.updateString(recipeSha);
    outputHasher.updateString("|");
    outputHasher.updateString(modulesSha);
    outputHasher.updateString("|");
    outputHasher.updateString(budgetSha);

    Room03BFacts& f = out.facts;
    f.uri = out.parsed.canonicalUri;
    f.worldVariant = std::string(variantStr);
    f.tierName = std::string(tierStr);
    f.recipeSha256 = recipeSha;
    f.modulesSha256 = modulesSha;
    f.budgetSha256 = budgetSha;
    f.winningSeed = out.parsed.seed;
    f.candidatesEvaluated = out.candidatesEvaluated;
    f.domains.clear();
    f.uniqueTriangles = f.expandedTriangles = f.instances = f.textureBytes = f.materials = 0;
    f.texturedUnlitMaterials = f.corePbrMaterials = f.extendedPbrMaterials = 0;
    f.livingChannels = 0;
    f.minKeepoutClearanceMeters = std::numeric_limits<float>::infinity();

    // Floor intentionally overlaps the central deck; only other domains assess keepout.
    const std::array<DomainView, 3> domains{{
        {"architecture", &out.architecture, true},
        {"garden", &out.garden, true},
        {"floor", &out.floor, false},
    }};
    f.domains.reserve(domains.size());
    for (const auto& view : domains) {
        const auto& world = *view.world;
        Room03BDomainFacts domain{};
        domain.id = view.id;
        domain.contentSha256 = world.receipt.contentSha256;
        accumulateDomainGeometryMetrics(world, domain);
        domain.textureBytes = world.receipt.totalTextureBytes;
        domain.materials = world.scene.materials.size();
        domain.texturedUnlitMaterials = world.receipt.texturedUnlitMaterials;
        domain.corePbrMaterials = world.receipt.corePbrMaterials;
        domain.extendedPbrMaterials = world.receipt.extendedPbrMaterials;
        domain.livingChannels = world.livingObjects.size();

        f.uniqueTriangles += domain.uniqueTriangles;
        f.expandedTriangles += domain.expandedTriangles;
        f.instances += domain.instances;
        f.textureBytes += domain.textureBytes;
        f.materials += domain.materials;
        f.texturedUnlitMaterials += domain.texturedUnlitMaterials;
        f.corePbrMaterials += domain.corePbrMaterials;
        f.extendedPbrMaterials += domain.extendedPbrMaterials;
        f.livingChannels += domain.livingChannels;
        if (view.assessKeepout) {
            f.minKeepoutClearanceMeters = std::min(
                f.minKeepoutClearanceMeters, world.receipt.minKeepoutClearanceMeters);
        }
        // Domain IDs are fixed identifiers without delimiters; SHA-256 values have
        // fixed width. Delimiters make the ordered identity boundary explicit.
        outputHasher.updateString("|");
        outputHasher.updateString(view.id);
        outputHasher.updateString("|");
        outputHasher.updateString(domain.contentSha256);
        f.domains.push_back(std::move(domain));
    }
    f.outputSha256 = outputHasher.finalizeHex();
    if (!std::isfinite(f.minKeepoutClearanceMeters)) f.minKeepoutClearanceMeters = 0.0f;
    f.replayItemLimit = kRoom03BReplayItemLimit;
    f.aestheticScore = out.aestheticScore.overallScore;
    f.compileMs = compileMs;
}

} // namespace mdojo::procedural2B::detail
