// mGFX/demo/proc2B_showcase/main.cpp
//
// Standalone `mGFX` Procedural 2B World Showcase (`mgfx_demo_proc2B_showcase`).
//
// Proves architectural independence: instantiates `mGFX::procedural2B` worlds
// (`ZenBotanicalDojoWorld`, and extended `BioCyberTempleWorld`,
// `RetroHangarTempleWorld`, `ForestLichtungWorld` as enabled) directly on
// `mgfx::Engine` without any `mDojoXR` dependency!
//
// Usage:
//   mgfx_demo_proc2B_showcase [--world=zen|jedi|sith|hangar|forest]
//                             [--tier=med|high]
//                             [--density=1.0]
//                             [--seed=42]
//                             [--max-frames=120]
//                             [--modern] [--animate=on|off]
//                             [--pattern=enso|sand|lotus|lattice|harmonograph|river|mineral|flow-realizations|gyroid-rosette]
//                             [--realization=triptych|texture|relief|tube] [--capture-out=new-directory]
//                             [--intensity=1] [--speed=1]
//                             [--breathing=on|off] [--pulse=on|off]
//                             [--pulsepath=loop|pingpong] (modern only; P toggles live)
//                             [--view=orbit|front|garden|ceiling|floor] (modern; V cycles)
//                             [--solo=all|court|architecture|garden|sky] (modern; Tab cycles)
//                             [--tour-out=new-directory] [--tour-settle=12] (modern)
//                             [--wind=0.25]
//                             [--warmth=0.5] [--curvature=0.5] [--symmetry=0.5]
//                             [--patina=0.5] [--emission=0.5] [--morphology=1]
//                             [--botany=1] [--circuit=0.25] [--starfield=on|off]
//                             [--floor-y=0] [--center-z=-2]

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <GLFW/glfw3.h>

#include "ShowcaseCli.h"
#include "ShowcaseFrameProgress.h"
#include "InspectionTourCapture.h"
#include "DomainInspectionControl.h"
#include "ModernRebuilder.h"

#include "mgfx/Engine.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/ModuleRegistry.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/ReplayPartition.h"
#include "mgfx/procedural2B/core/ReplayUploadBudget.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"
#include "mgfx/procedural2B/worlds/ZenBotanicalDojoWorld.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneImageResidency.h"
#include "mgfx/scene/SceneReplayItemCount.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Swapchain.h"

#if MGFX_HAS_PROC2B_WORLD_BIOCYBER && __has_include("mgfx/procedural2B/worlds/BioCyberTempleWorld.h")
#define PROC2B_SHOWCASE_HAS_BIOCYBER 1
#include "mgfx/procedural2B/worlds/BioCyberTempleWorld.h"
#endif
#if MGFX_HAS_PROC2B_WORLD_HANGAR && __has_include("mgfx/procedural2B/worlds/RetroHangarTempleWorld.h")
#define PROC2B_SHOWCASE_HAS_HANGAR 1
#include "mgfx/procedural2B/worlds/RetroHangarTempleWorld.h"
#endif
#if MGFX_HAS_PROC2B_WORLD_FOREST && __has_include("mgfx/procedural2B/worlds/ForestLichtungWorld.h")
#define PROC2B_SHOWCASE_HAS_FOREST 1
#include "mgfx/procedural2B/worlds/ForestLichtungWorld.h"
#endif

namespace {

using mgfx::proc2b_showcase::PulsePathControl;
using mgfx::proc2b_showcase::InspectionViewControl;
using mgfx::proc2b_showcase::DomainInspectionControl;
using mgfx::proc2b_showcase::ShowcaseCli;
using mgfx::proc2b_showcase::parseCli;
using mgfx::proc2b_showcase::ShowcaseFrameProgress;
using mgfx::proc2b_showcase::ShowcaseFrameAction;
using mgfx::proc2b_showcase::InspectionTourCapture;
using mgfx::proc2b_showcase::ModernRebuilder;


#if MGFX_HAS_PROC2B_WORLDS
mgfx::procedural2B::CompiledWorld synthesizeSelectedWorldWithSeed(
    const ShowcaseCli& cli,
    std::uint64_t seed,
    mgfx::core::TaskGraph& taskGraph) {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::worlds;

#if defined(PROC2B_SHOWCASE_HAS_BIOCYBER)
    if (cli.world == "jedi" || cli.world == "sith" || cli.world == "biocyber") {
        BioCyberTempleRecipe r{};
        r.masterSeed = seed;
        r.tier = cli.tier;
        r.featureDensity = cli.density;
        r.darkSideAlignment = (cli.world == "sith") ? 1.0f : ((cli.world == "biocyber") ? 0.45f : 0.0f);
        return compileBioCyberTempleWorld(r, nullptr, &taskGraph);
    }
#endif
#if defined(PROC2B_SHOWCASE_HAS_HANGAR)
    if (cli.world == "hangar") {
        RetroHangarTempleRecipe r{};
        r.masterSeed = seed;
        r.tier = cli.tier;
        r.featureDensity = cli.density;
        return compileRetroHangarTempleWorld(r, nullptr, &taskGraph);
    }
#endif
#if defined(PROC2B_SHOWCASE_HAS_FOREST)
    if (cli.world == "forest") {
        ForestLichtungRecipe r{};
        r.masterSeed = seed;
        r.tier = cli.tier;
        r.featureDensity = cli.density;
        return compileForestLichtungWorld(r, nullptr, &taskGraph);
    }
#endif

#if MGFX_HAS_PROC2B_WORLD_ZEN_DOJO
    ZenBotanicalDojoRecipe r{};
    r.worldId = "showcase_" + cli.world;
    r.masterSeed = seed;
    r.tier = cli.tier;
    r.featureDensity = cli.density;
    if (cli.world == "jedi") r.form = presets::jediShaolinSanctum();
    else if (cli.world == "sith") r.form = presets::sithObsidianTemple();
    else if (cli.world == "hangar") r.form = presets::retroSpaceshipHangar();
    else if (cli.world == "forest") r.form = presets::forestLichtung();
    else r.form = presets::zenBotanicalDojo();

    if (cli.world == "room03b" || cli.world == "room03B" || cli.openPortal) {
        r.deckHalfWidthX = 4.50f;
        r.deckHalfDepthZ = 5.00f;
        r.hallHalfWidthX = 7.50f;
        r.hallHalfDepthZ = 10.50f;
        r.enclosedSixBaySanctuary = true;
        r.useConformingCourtFloor = true;
        r.openSkylightOculus = true;
        r.openFrontPortal = cli.openPortal;
        r.includeSkylightStarfield = true;
    }
    return compileZenBotanicalDojoWorld(r, nullptr, &taskGraph);
#else
    throw std::invalid_argument("selected legacy showcase world is not compiled in");
#endif
}

mgfx::procedural2B::CompiledWorld synthesizeSelectedWorld(
    ShowcaseCli& cli,
    mgfx::core::TaskGraph& taskGraph) {
    using namespace mgfx::procedural2B;
    if (cli.candidates > 1u) {
        const auto budget = resolveQualityBudget(cli.tier, cli.density);
        std::vector<std::uint64_t> candidateSeeds;
        candidateSeeds.reserve(cli.candidates);
        for (std::uint32_t c = 0; c < cli.candidates; ++c) {
            candidateSeeds.push_back(
                cli.seed + static_cast<std::uint64_t>(c) * 0x9E3779B97F4A7C15ULL);
        }
        auto best = worlds::selectBestWorldSeed(
            std::span<const std::uint64_t>(candidateSeeds),
            budget,
            [&](std::uint64_t candSeed) {
                return synthesizeSelectedWorldWithSeed(cli, candSeed, taskGraph);
            },
            nullptr);
        cli.seed = best.bestSeed;
        return std::move(best.bestWorld);
    }
    return synthesizeSelectedWorldWithSeed(cli, cli.seed, taskGraph);
}

[[nodiscard]] mgfx::scene::Scene extractShowcaseSubset(
    const mgfx::scene::Scene& src,
    std::string_view suffix,
    const std::vector<std::size_t>& objectIndices) {
    mgfx::scene::Scene subset{};
    subset.sourcePath = src.sourcePath + std::string(suffix);
    if (objectIndices.empty()) {
        return subset;
    }
    subset.textures = src.textures;

    std::unordered_map<mgfx::scene::MeshIndex, mgfx::scene::MeshIndex> meshMap;
    std::unordered_map<mgfx::scene::MaterialIndex, mgfx::scene::MaterialIndex> matMap;

    for (std::size_t idx : objectIndices) {
        if (idx >= src.objects.size()) continue;
        const auto& obj = src.objects[idx];
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= src.meshes.size() ||
            obj.material < 0 || static_cast<std::size_t>(obj.material) >= src.materials.size()) {
            continue;
        }
        auto meshIt = meshMap.find(obj.mesh);
        if (meshIt == meshMap.end()) {
            const auto newMesh = static_cast<mgfx::scene::MeshIndex>(subset.meshes.size());
            subset.meshes.push_back(src.meshes[static_cast<std::size_t>(obj.mesh)]);
            meshIt = meshMap.emplace(obj.mesh, newMesh).first;
        }
        auto matIt = matMap.find(obj.material);
        if (matIt == matMap.end()) {
            const auto newMat = static_cast<mgfx::scene::MaterialIndex>(subset.materials.size());
            subset.materials.push_back(src.materials[static_cast<std::size_t>(obj.material)]);
            matIt = matMap.emplace(obj.material, newMat).first;
        }
        mgfx::scene::SceneObject remapped = obj;
        remapped.mesh = meshIt->second;
        remapped.material = matIt->second;
        subset.objects.push_back(std::move(remapped));
    }
    return subset;
}

struct ModernLivingSlice {
    mgfx::scene::SceneHandle handle;
    mgfx::procedural2B::LivingPhaseChannel channel;
};

// Cache references the handle, so each domain remains at a stable address.
struct ModernDomainOwner {
    std::string id;
    mgfx::scene::SceneHandle staticHandle;
    std::optional<mgfx::scene::StaticSceneDrawCache> staticCache;
    std::optional<mgfx::scene::SceneHandle> dynamicHandle;
    std::vector<ModernLivingSlice> living;
};

struct ModernGeneration {
    std::vector<std::unique_ptr<ModernDomainOwner>> domains;
    std::vector<mgfx::pbr::LightDescriptor> lights;
    std::optional<mgfx::pbr::Atmosphere> atmosphere;
    std::size_t replayItems = 0;
    std::size_t livingGroups = 0;
    // SceneHandle owns native images, not prepared CPU texture payloads.
    std::size_t retainedCpuTextureBytes = 0;
    std::size_t nativeTextureBytes = 0;
};

void addReplayCount(std::size_t& result, std::size_t value) {
    if (value > std::numeric_limits<std::size_t>::max() - result)
        throw std::overflow_error("showcase replay count overflow");
    result += value;
}

struct ModernResourceLimits {
    std::size_t candidateCpuBytes;
    std::size_t cacheCapacityBytes;
    std::size_t cpuPayloadPeakBytes;
    std::size_t candidateNativeBytes;
    std::size_t nativeTexturePeakBytes;

    // Reserve current CPU payloads, a complete candidate, and the cache's
    // capacity even when some bytes may be shared. Working scratch and global
    // renderer allocations are outside this retained-payload accounting.
    void admitCpu(std::size_t current, std::size_t candidate, std::size_t cache) const {
        if (candidate > candidateCpuBytes || cache > cacheCapacityBytes)
            throw std::runtime_error("showcase CPU texture allowance exceeded");
        std::size_t total = current;
        addReplayCount(total, candidate); addReplayCount(total, cache);
        if (total > cpuPayloadPeakBytes)
            throw std::runtime_error("showcase CPU texture peak allowance exceeded");
    }
    void admitNative(std::size_t current, std::size_t candidate) const {
        if (candidate > candidateNativeBytes)
            throw std::runtime_error("showcase native texture allowance exceeded");
        std::size_t total = current;
        addReplayCount(total, candidate);
        if (total > nativeTexturePeakBytes)
            throw std::runtime_error("showcase native texture peak allowance exceeded");
    }
};

mgfx::procedural2B::worlds::CompiledComposition compileModern(
    const mgfx::procedural2B::worlds::WorldIntent& intent,
    mgfx::procedural2B::PerformanceTier tier, mgfx::core::TaskGraph& pool,
    mgfx::procedural2B::surfaces::SurfaceBakeCache& cache) {
    using namespace mgfx::procedural2B;
    auto policy = resolveGenerationPolicy(tier, intent.density, tier == PerformanceTier::Med);
    EmptyKeepoutField keepout(intent.floorY);
    return worlds::compileComposition(worlds::prepareWorldPlan(intent, policy), keepout, &pool, &cache);
}


// Static presentation labels: no diagnostic parsing or per-frame formatting.
const char* rebuildFailureTitle(ModernRebuilder::FailureKind kind) noexcept {
    switch (kind) {
    case ModernRebuilder::FailureKind::Admission:
        return "mGFX - Procedural 2B - request rejected; previous scene retained";
    case ModernRebuilder::FailureKind::Launch:
        return "mGFX - Procedural 2B - rebuild could not start; previous scene retained";
    case ModernRebuilder::FailureKind::Compilation:
        return "mGFX - Procedural 2B - generation failed; previous scene retained";
    case ModernRebuilder::FailureKind::ResultMismatch:
        return "mGFX - Procedural 2B - mismatched result rejected; previous scene retained";
    }
    return "mGFX - Procedural 2B - rebuild failed; previous scene retained";
}

const char* rebuildWindowTitle(ModernRebuilder::WorkState state, const char* failure) noexcept {
    switch (state) {
    case ModernRebuilder::WorkState::Running:
        return "mGFX - Procedural 2B - generating; current scene retained";
    case ModernRebuilder::WorkState::Queued:
        return "mGFX - Procedural 2B - latest edit queued; current scene retained";
    case ModernRebuilder::WorkState::Draining:
        return "mGFX - Procedural 2B - draining obsolete work; current scene retained";
    case ModernRebuilder::WorkState::Idle:
        return failure ? failure : "mGFX - Procedural 2B - scene ready";
    }
    return "mGFX - Procedural 2B";
}

std::unique_ptr<ModernGeneration> adoptModern(
    mgfx::Engine& engine, const mgfx::procedural2B::worlds::CompiledComposition& composition) {
    using namespace mgfx;
    auto result = std::make_unique<ModernGeneration>();
    procedural2B::ReplayUploadBudget uploadBudget(composition.plan.policy);
    scene::SceneImageResidency imageResidency(uploadBudget.textureByteLimit());
    const auto countImages = [&](const scene::SceneHandle& handle) {
        result->nativeTextureBytes = imageResidency.admit(handle);
    };
    result->domains.reserve(composition.domains.size());
    for (const auto& domain : composition.domains) {
        const auto& source = domain.world.scene;
        auto partition = procedural2B::partitionReplay(domain.world, &composition.plan.policy);
        if (partition.livingGroups.size() > composition.plan.policy.maxLivingGroups - result->livingGroups)
            throw std::runtime_error("showcase living group allowance exceeded");
        // Refuse this domain's full logical upload cost before native work.
        uploadBudget.admitPartition(partition);
        // Project environment facts only after this domain passes CPU admission.
        result->lights.insert(result->lights.end(), source.lights.begin(), source.lights.end());
        if (source.atmosphereAuthored && !result->atmosphere) result->atmosphere = source.atmosphere;
        auto owner = std::make_unique<ModernDomainOwner>();
        owner->id = domain.id;
        // The group count is already known: reserve CPU storage before any
        // upload in this domain, rather than after its static/dynamic adoption.
        owner->living.reserve(partition.livingGroups.size());
        if (!partition.staticScene.objects.empty()) {
            owner->staticHandle = engine.adopt(partition.staticScene);
            countImages(owner->staticHandle);
            if (owner->staticHandle.failedTextureDecodes) throw std::runtime_error("showcase static texture decode failed");
            owner->staticCache.emplace(owner->staticHandle);
            addReplayCount(result->replayItems, scene::countSceneReplayItems(owner->staticHandle));
            procedural2B::admitGenerationReplay(composition.plan.policy, result->replayItems, result->livingGroups);
        }
        if (!partition.dynamicScene.objects.empty()) {
            owner->dynamicHandle.emplace(engine.adopt(partition.dynamicScene));
            countImages(*owner->dynamicHandle);
            if (owner->dynamicHandle->failedTextureDecodes) throw std::runtime_error("showcase dynamic texture decode failed");
            addReplayCount(result->replayItems, scene::countSceneReplayItems(*owner->dynamicHandle));
            procedural2B::admitGenerationReplay(composition.plan.policy, result->replayItems, result->livingGroups);
        }
        for (const auto& group : partition.livingGroups) {
            ModernLivingSlice slice{engine.adopt(group.scene), group.channel};
            countImages(slice.handle);
            if (slice.handle.failedTextureDecodes) throw std::runtime_error("showcase living texture decode failed");
            addReplayCount(result->replayItems, scene::countSceneReplayItems(slice.handle));
            addReplayCount(result->livingGroups, 1);
            procedural2B::admitGenerationReplay(composition.plan.policy, result->replayItems, result->livingGroups);
            owner->living.push_back(std::move(slice));
        }
        result->domains.push_back(std::move(owner));
    }
    procedural2B::admitGenerationReplay(composition.plan.policy, result->replayItems, result->livingGroups);
    if (!result->replayItems) throw std::runtime_error("showcase composition has no replayable geometry");
    return result;
}

void reportPatternStudy(const mgfx::procedural2B::worlds::CompiledComposition& composition) {
    using namespace mgfx::procedural2B::worlds;
    if (!isPatternStudy(composition.plan.intent.preset) || composition.domains.empty()) return;
    const auto& study = composition.domains.front().world;
    if (composition.plan.intent.preset == WorldPreset::FlowRealizations) {
        const char* mode = "unknown";
        switch (composition.plan.intent.realization) {
            case PatternRealization::Triptych: mode = "triptych"; break;
            case PatternRealization::Texture: mode = "texture"; break;
            case PatternRealization::Relief: mode = "relief"; break;
            case PatternRealization::Tube: mode = "tube"; break;
        }
        std::printf("[proc2B_showcase] study=flow-realizations realization=%s seed=%llu identity=%s content=%s\n",
            mode, static_cast<unsigned long long>(composition.plan.intent.seed),
            study.receipt.worldId.c_str(), composition.contentSha256.c_str());
        return;
    }
    const auto diagnostic = [&](const char* key) -> const char* {
        const auto it = study.scene.metadata.find(key);
        return it == study.scene.metadata.end() ? "unknown" : it->second.c_str();
    };
    std::printf("[proc2B_showcase] study=%s-v1 seed=%llu static surface resolution=%u samples=%s work=%s working-bytes=%s identity=%s\n",
        diagnostic("proc2B.pattern_study"),
        static_cast<unsigned long long>(composition.plan.intent.seed),
        study.realization ? study.realization->patternTileResolution : 0u,
        diagnostic("proc2B.pattern_samples"), diagnostic("proc2B.pattern_work"),
        diagnostic("proc2B.pattern_working_bytes"), study.receipt.worldId.c_str());
}

int runModernShowcase(const ShowcaseCli& cli) {
    using namespace mgfx;
    using namespace mgfx::procedural2B;
    worlds::WorldIntent pending;
    pending.seed = cli.seed; pending.density = cli.density; pending.openPortal = cli.openPortal;
    if (cli.pattern == "enso") pending.preset = worlds::WorldPreset::StillCircle;
    else if (cli.pattern == "sand") pending.preset = worlds::WorldPreset::ResonantSand;
    else if (cli.pattern == "lotus") pending.preset = worlds::WorldPreset::LotusResonance;
    else if (cli.pattern == "lattice") pending.preset = worlds::WorldPreset::QuietLattice;
    else if (cli.pattern == "harmonograph") pending.preset = worlds::WorldPreset::Harmonograph;
    else if (cli.pattern == "river") pending.preset = worlds::WorldPreset::RiverOfOneField;
    else if (cli.pattern == "mineral") pending.preset = worlds::WorldPreset::MineralMemory;
    else if (cli.pattern == "gyroid-rosette") pending.preset = worlds::WorldPreset::GyroidRosetteRelief;
    else if (cli.pattern == "flow-realizations") pending.preset = worlds::WorldPreset::FlowRealizations;
    else if (cli.patternStudy()) throw std::invalid_argument("unknown pattern study");
    else if (cli.world == "zen" || cli.world == "room03b2") pending.preset = worlds::WorldPreset::Zen;
    else if (cli.world == "sanctuary" || cli.world == "room04b1") pending.preset = worlds::WorldPreset::ContemplativeSanctuary;
    else if (cli.world == "mineral-river" || cli.world == "room04b2") pending.preset = worlds::WorldPreset::MineralRiverSanctuary;
    else if (cli.world == "biocyber") pending.preset = worlds::WorldPreset::BioCyber;
    else if (cli.world == "hangar") pending.preset = worlds::WorldPreset::Hangar;
    else if (cli.world == "forest") pending.preset = worlds::WorldPreset::Forest;
    else throw std::invalid_argument("modern world must be zen, sanctuary, room04b1, mineral-river, room04b2, biocyber, hangar or forest");
    if (cli.realization == "triptych") pending.realization = worlds::PatternRealization::Triptych;
    else if (cli.realization == "texture") pending.realization = worlds::PatternRealization::Texture;
    else if (cli.realization == "relief") pending.realization = worlds::PatternRealization::Relief;
    else if (cli.realization == "tube") pending.realization = worlds::PatternRealization::Tube;
    else throw std::invalid_argument("unknown flow realization");
    pending.botany = cli.botany.value_or(pending.preset == worlds::WorldPreset::Hangar ? 0.25f :
        pending.preset == worlds::WorldPreset::ContemplativeSanctuary ? 0.75f :
        pending.preset == worlds::WorldPreset::MineralRiverSanctuary ? 0.35f : 1.0f);
    pending.circuitry = cli.circuit.value_or(pending.preset == worlds::WorldPreset::Zen ? 0.25f :
        pending.preset == worlds::WorldPreset::ContemplativeSanctuary ? 0.15f :
        pending.preset == worlds::WorldPreset::Forest ||
        pending.preset == worlds::WorldPreset::MineralRiverSanctuary ? 0.0f : 0.8f);
    pending.warmth = cli.warmth;
    pending.organicCurvature = cli.organicCurvature;
    pending.symmetry = cli.symmetry;
    pending.patina = cli.patina;
    pending.emissiveActivity = cli.emissiveActivity;
    pending.morphologyComplexity = cli.morphologyComplexity;
    pending.floorY = cli.floorY.value_or(pending.floorY);
    pending.centerZ = cli.centerZ.value_or(pending.centerZ);
    pending.starfield = cli.starfield;
    core::TaskGraph pool(4u);
    const auto policy = resolveGenerationPolicy(cli.tier, pending.density, cli.tier == PerformanceTier::Med);
    const std::size_t cacheCapacity = std::min(policy.budget.maxTextureBytes / 2u, std::size_t{12u * 1024u * 1024u});
    const std::size_t nativeLimit = ReplayUploadBudget(policy).textureByteLimit();
    const ModernResourceLimits limits{policy.budget.maxTextureBytes, cacheCapacity,
        policy.budget.maxTextureBytes * 2u, nativeLimit, nativeLimit * 2u};
    surfaces::SurfaceBakeCache surfaceCache(cacheCapacity);
    limits.admitCpu(0, limits.candidateCpuBytes, cacheCapacity);
    limits.admitNative(0, nativeLimit);
    auto compiled = compileModern(pending, cli.tier, pool, surfaceCache);
    DomainInspectionControl domainInspection;
    {
        std::vector<std::string_view> names;
        names.reserve(compiled.domains.size());
        for (const auto& domain : compiled.domains) names.push_back(domain.id);
        if (!domainInspection.selectNamed(cli.soloDomain, names))
            throw std::invalid_argument("--solo names no domain in the generated scene: " + cli.soloDomain);
    }
    limits.admitCpu(0, compiled.cost.uniquePreparedTextureBytes, surfaceCache.retainedBytes());
    std::printf("[proc2B_showcase] modern content=%s semantic=%s domains=%zu uniqueTriangles=%zu instances=%zu\n",
        compiled.contentSha256.c_str(), compiled.plan.layout.semanticSha256.c_str(), compiled.domains.size(),
        compiled.cost.geometry.uniqueTriangles, compiled.cost.geometry.instances);
    for (const auto& domain : compiled.domains)
        std::printf("  domain=%s objects=%zu living=%zu sha256=%s\n", domain.id.c_str(),
            domain.world.scene.objects.size(), domain.world.livingObjects.size(), domain.world.receipt.contentSha256.c_str());
    reportPatternStudy(compiled);
    if (cli.headlessCompileOnly) return 0;

    vk::Context ctx(vk::Context::CreateInfo{.width=1600, .height=900, .title="mGFX — Procedural 2B Modern Showcase"});
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    Engine::Config cfg{};
    cfg.quality = cli.tier == PerformanceTier::Low ? RenderQuality::basic() :
        cli.tier == PerformanceTier::Med ? RenderQuality::mobile() : RenderQuality::high();
    if (cli.tier == PerformanceTier::Med) {
        cfg.enableDirectForward = true; cfg.texturedUnlitMaterials = true; cfg.inlineUnlitMaterials = true;
        cfg.maxCullingDrawsPerFrame = 0; cfg.postProcess.autoExposureEnabled = false;
        cfg.desktopOutputLayout = PresentationOutputLayout::SingleView;
        cfg.quality.presentationPath = PresentationPath::DirectForward;
        cfg.quality.directForwardSamples = 4;
    }
    cfg.maxMaterials = 256;
    Engine engine(ctx, swap, loop, cfg);
    auto generation = adoptModern(engine, compiled);
    engine.setEnvironment(generation->atmosphere.value_or(pbr::Atmosphere{}), generation->lights);
    // Captures own their callback state by value/shared ownership, so exceptional
    // host unwind cannot leave FrameLoop borrowing a dead tour object.
    std::shared_ptr<InspectionTourCapture> tour;
    if (!cli.tourOutput.empty() || !cli.captureOutput.empty()) {
        std::string studyMetadata;
        if (!cli.captureOutput.empty()) {
            // This is the admitted request, frozen for the entire capture; the
            // content digest identifies the generated output, not the build.
            const auto& request = compiled.plan.intent;
            std::ostringstream meta;
            meta.imbue(std::locale::classic());
            meta << std::setprecision(std::numeric_limits<float>::max_digits10)
                 << "\n# study\tflow-realizations\n# realization\t" << cli.realization
                 << "\n# semanticSha256\t" << compiled.plan.layout.semanticSha256
                 << "\n# buildIdentity\tunavailable\n# seed\t" << request.seed
                 << "\n# tier\t" << static_cast<unsigned>(cli.tier)
                 << "\n# density\t" << request.density << "\n# botany\t" << request.botany
                 << "\n# circuitry\t" << request.circuitry << "\n# floorY\t" << request.floorY
                 << "\n# centerZ\t" << request.centerZ << "\n# starfield\t" << request.starfield
                 << "\n# openPortal\t" << request.openPortal << "\n# warmth\t" << request.warmth
                 << "\n# organicCurvature\t" << request.organicCurvature << "\n# symmetry\t" << request.symmetry
                 << "\n# patina\t" << request.patina << "\n# emissiveActivity\t" << request.emissiveActivity
                 << "\n# morphologyComplexity\t" << request.morphologyComplexity;
            studyMetadata = meta.str();
        }
        const auto& output = cli.captureOutput.empty() ? cli.tourOutput : cli.captureOutput;
        tour = std::make_shared<InspectionTourCapture>(output, compiled.contentSha256,
            cli.captureOutput.empty() ? cli.tourSettleFrames : 12u, pending.floorY, pending.centerZ,
            mgfx::proc2b_showcase::InspectionTourSettings{cli.animate, cli.breathing, cli.pulse,
                cli.pulsePath == PulsePathControl::Path::PingPong, cli.intensity, cli.speed, cli.wind},
            std::move(studyMetadata));
        std::printf("[proc2B_showcase] %s -> %s (manual edits disabled)\n",
            cli.captureOutput.empty() ? "inspection tour" : "front study capture", output.c_str());
    }
    // Native handles own the accepted generation; do not retain a second full
    // CPU copy while later candidates are being generated.
    ModernRebuilder rebuilder(
        [&pool, &surfaceCache](const worlds::WorldIntent& intent, PerformanceTier tier) {
            return std::async(std::launch::async, [&pool, &surfaceCache, intent, tier] {
                return compileModern(intent, tier, pool, surfaceCache);
            });
        }, compiled.plan.intent, cli.tier);
    compiled = {};
    PulsePathControl pulsePath(cli.pulsePath);
    InspectionViewControl inspectionView(cli.patternStudy() && !cli.viewSpecified
        ? InspectionViewControl::View::Front : cli.view);
    // These CLI-authored coordinates stay fixed while seed/density are edited.
    const float cameraFloorY = pending.floorY, cameraCenterZ = pending.centerZ;
    std::printf("[proc2B_showcase] view=%s floorY=%.3f centerZ=%.3f; V cycles inspection views (no Apply needed)\n",
                inspectionView.label(), cameraFloorY, cameraCenterZ);
    std::printf("[proc2B_showcase] solo=%s; Tab cycles scene layers (lighting unchanged, no Apply needed)\n",
                cli.soloDomain.c_str());
    if (cli.patternStudy()) {
        std::printf("[proc2B_showcase] static %s pattern study%s%s: Q close, V view, Tab solo, 9/0 seed, R apply\n",
                    cli.pattern.c_str(), cli.pattern == "flow-realizations" ? " realization=" : "",
                    cli.pattern == "flow-realizations" ? cli.realization.c_str() : "");
    } else {
        std::printf("[proc2B_showcase] replay items=%zu living groups=%zu pulsepath=%s; Q close, Space animate, B breathing, T traveling pulse, P loop/pingpong, I/K intensity, L/J speed, W/S wind, D/F density, 9/0 seed, R apply\n",
                    generation->replayItems, generation->livingGroups, pulsePath.label());
    }
    bool animate = cli.animate;
    bool breathingEnabled = cli.breathing, travelingEnabled = cli.pulse;
    float intensity = cli.intensity, speed = cli.speed, wind = cli.wind;
    float appliedWind = -1.0f;
    constexpr std::array<int, 13> keys{GLFW_KEY_SPACE, GLFW_KEY_I, GLFW_KEY_K, GLFW_KEY_L,
        GLFW_KEY_J, GLFW_KEY_D, GLFW_KEY_F, GLFW_KEY_9, GLFW_KEY_0, GLFW_KEY_B, GLFW_KEY_T,
        GLFW_KEY_W, GLFW_KEY_S};
    std::array<bool, keys.size()> held{};
    bool applyHeld = false;
    const char* rebuildFailure = nullptr;
    const char* shownRebuildTitle = nullptr;
    std::optional<std::size_t> shownSoloDomain;
    const auto start = std::chrono::steady_clock::now();
    ShowcaseFrameProgress frameProgress(cli.maxFrames);
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        auto* window = ctx.window().glfw();
        if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            break; // Use the normal worker drain and GPU retirement below.
        }
        if (tour) {
            tour->advance();
            if (tour->failed()) throw std::runtime_error(tour->error());
            if (tour->complete()) break;
            if (std::chrono::steady_clock::now() - start >= std::chrono::seconds(120))
                throw std::runtime_error("inspection tour exceeded its 120-second deadline");
        }
        if (!tour) {
            for (std::size_t i = 0; i < keys.size(); ++i) {
                const bool down = glfwGetKey(window, keys[i]) == GLFW_PRESS;
                // This study contains no living or density-selected objects.
                // Seed is the only interactive input that changes its content.
                if (cli.patternStudy() && i != 7u && i != 8u) {
                    held[i] = down;
                    continue;
                }
                if (down && !held[i]) {
                    switch (i) {
                    case 0: animate = !animate; break;
                    case 1: intensity = std::min(2.0f, intensity + 0.1f); break;
                    case 2: intensity = std::max(0.0f, intensity - 0.1f); break;
                    case 3: speed = std::min(2.0f, speed + 0.1f); break;
                    case 4: speed = std::max(0.0f, speed - 0.1f); break;
                    case 5: pending.density = std::max(0.0f, pending.density - 0.1f); break;
                    case 6: pending.density = std::min(2.0f, pending.density + 0.1f); break;
                    case 7: --pending.seed; break;
                    case 8: ++pending.seed; break;
                    case 9: breathingEnabled = !breathingEnabled; break;
                    case 10: travelingEnabled = !travelingEnabled; break;
                    case 11: wind = std::min(1.0f, wind + 0.1f); break;
                    case 12: wind = std::max(0.0f, wind - 0.1f); break;
                    }
                    if (cli.patternStudy())
                        std::printf("[proc2B_showcase] pending seed=%llu (R to apply)\n",
                            static_cast<unsigned long long>(pending.seed));
                    else
                        std::printf("[proc2B_showcase] animate=%d breathing=%d traveling=%d intensity=%.2f speed=%.2f wind=%.2f pending density=%.2f seed=%llu (R to apply)\n",
                            animate, breathingEnabled, travelingEnabled, intensity, speed, wind, pending.density,
                            static_cast<unsigned long long>(pending.seed));
                }
                held[i] = down;
            }
            if (!cli.patternStudy() && pulsePath.updateToggle(glfwGetKey(window, GLFW_KEY_P) == GLFW_PRESS)) {
                std::printf("[proc2B_showcase] pulsepath=%s (resident presentation; no Apply needed)\n",
                            pulsePath.label());
            }
            if (inspectionView.updateNext(glfwGetKey(window, GLFW_KEY_V) == GLFW_PRESS)) {
                std::printf("[proc2B_showcase] view=%s (presentation only; no Apply needed)\n",
                            inspectionView.label());
            }
            if (domainInspection.updateNext(glfwGetKey(window, GLFW_KEY_TAB) == GLFW_PRESS,
                                            generation->domains.size())) {
                const auto selected = domainInspection.selected();
                std::printf("[proc2B_showcase] solo=%s (resident geometry only; lighting unchanged)\n",
                            selected ? generation->domains[*selected]->id.c_str() : "all");
            }
            const bool apply = glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS;
            if (apply && !applyHeld) {
                try {
                    // One classification: host budgets admit only new work,
                    // before the coordinator changes the desired queue state.
                    rebuilder.request(pending, cli.tier, [&] {
                        limits.admitCpu(generation->retainedCpuTextureBytes, limits.candidateCpuBytes, cacheCapacity);
                        limits.admitNative(generation->nativeTextureBytes, nativeLimit);
                    });
                    rebuildFailure = nullptr;
                } catch (const std::exception& e) {
                    rebuildFailure = "mGFX - Procedural 2B - request rejected; previous scene retained";
                    std::fprintf(stderr, "[proc2B_showcase] request failed; retained previous generation: %s\n", e.what());
                } catch (...) {
                    rebuildFailure = "mGFX - Procedural 2B - request rejected; previous scene retained";
                    std::fprintf(stderr, "[proc2B_showcase] request failed; retained previous generation\n");
                }
            }
            applyHeld = apply;
            auto nextCompiled = rebuilder.takeReady();
            // Consume CPU notices before native adoption: a later successful
            // publication must not be relabelled by an older CPU failure.
            if (auto failure = rebuilder.takeFailure()) rebuildFailure = rebuildFailureTitle(failure->kind);
            if (nextCompiled) {
                // Only the host thread may upload or touch the active Engine.
                // CPU/adoption failures preserve the previously published owner.
                std::unique_ptr<ModernGeneration> next;
                DomainInspectionControl nextInspection;
                try {
                    // takeReady returns a candidate only when no worker remains;
                    // cached bytes can be read safely on this host thread now.
                    limits.admitCpu(generation->retainedCpuTextureBytes,
                        nextCompiled->cost.uniquePreparedTextureBytes, surfaceCache.retainedBytes());
                    next = adoptModern(engine, *nextCompiled);
                    limits.admitNative(generation->nativeTextureBytes, next->nativeTextureBytes);
                    // All allocating name projection happens while publication
                    // can still reject the private candidate coherently.
                    std::vector<std::string_view> currentNames, nextNames;
                    currentNames.reserve(generation->domains.size());
                    nextNames.reserve(next->domains.size());
                    for (const auto& domain : generation->domains) currentNames.push_back(domain->id);
                    for (const auto& domain : next->domains) nextNames.push_back(domain->id);
                    nextInspection = domainInspection.forReplacement(currentNames, nextNames);
                } catch (const vk::VulkanError& e) {
                    if (e.result() == VK_ERROR_DEVICE_LOST || e.result() == VK_ERROR_SURFACE_LOST_KHR)
                        throw;
                    next.reset();
                    rebuildFailure = "mGFX - Procedural 2B - adoption failed; previous scene retained";
                    std::fprintf(stderr, "[proc2B_showcase] adoption failed; retained previous generation: %s\n", e.what());
                } catch (const std::exception& e) {
                    next.reset();
                    rebuildFailure = "mGFX - Procedural 2B - adoption failed; previous scene retained";
                    std::fprintf(stderr, "[proc2B_showcase] adoption failed; retained previous generation: %s\n", e.what());
                }
                if (next) {
                    // Device failures are fatal to this presentation, not content
                    // failures that can safely be reported as a successful rollback.
                    ctx.device().waitIdle();
                    try {
                        engine.setEnvironment(next->atmosphere.value_or(pbr::Atmosphere{}), next->lights);
                    } catch (const std::exception& e) {
                        // No environment value was committed, so the complete old
                        // scene/light/atmosphere tuple is still safe to present.
                        next.reset();
                        rebuildFailure = "mGFX - Procedural 2B - environment rejected; previous scene retained";
                        std::fprintf(stderr, "[proc2B_showcase] environment preparation failed; retained previous generation: %s\n",
                                     e.what());
                    }
                    if (next) {
                        // Environment publication succeeded; only nonthrowing owner
                        // transfer remains. Do not catch failures as rollback here.
                        static_assert(std::is_nothrow_copy_assignable_v<DomainInspectionControl>);
                        generation = std::move(next);
                        domainInspection = nextInspection;
                        rebuilder.published(nextCompiled->plan.intent, cli.tier);
                        rebuildFailure = nullptr;
                        const auto selected = domainInspection.selected();
                        std::printf("[proc2B_showcase] applied content=%s semantic=%s replay=%zu living=%zu solo=%s\n",
                            nextCompiled->contentSha256.c_str(), nextCompiled->plan.layout.semanticSha256.c_str(),
                            generation->replayItems, generation->livingGroups,
                            selected ? generation->domains[*selected]->id.c_str() : "all");
                        reportPatternStudy(*nextCompiled);
                    }
                }
            }
            const char* title = rebuildWindowTitle(rebuilder.workState(), rebuildFailure);
            const auto selected = domainInspection.selected();
            if (title != shownRebuildTitle || selected != shownSoloDomain) {
                // Formatting happens on title/selection edges, never per draw.
                if (selected) {
                    const std::string caption = std::string(title) + " | solo: " +
                        generation->domains[*selected]->id;
                    glfwSetWindowTitle(window, caption.c_str());
                } else glfwSetWindowTitle(window, title);
                shownRebuildTitle = title;
                shownSoloDomain = selected;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        const float targetWind = animate ? wind * math::kMaxAdmittedWindSpeed : 0.0f;
        if (targetWind != appliedWind) {
            pbr::Weather weather{};
            weather.windSpeed = targetWind;
            engine.setWeather(weather);
            appliedWind = targetWind;
        }
        const Camera camera = tour ? tour->camera() : inspectionView.camera(
            std::chrono::duration<double>(now - start).count(), cameraFloorY, cameraCenterZ);
        const surfaces::LivingPresentationControls livingControls{
            .animate = animate,
            .breathing = breathingEnabled,
            .pulse = travelingEnabled,
            .speed = speed,
            .intensity = intensity,
            .pulsePath = pulsePath.path(),
        };
        if (tour && tour->ready() && tour->beginCapture()) {
            const auto admission = loop.requestCaptureOutcome([tour](const vk::CaptureOutcome& result) noexcept {
                tour->readback(result);
            });
            if (admission != vk::CaptureAdmission::Accepted)
                throw std::runtime_error("inspection tour capture admission failed");
            std::printf("[proc2B_showcase] tour capture requested: %s\n", tour->label());
        }
        const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
            if (tour) tour->noteDrawTime(draw.precisePresentationTimeSeconds(), draw.presentationTimeSeconds());
            const auto domains = domainInspection.visibleDomains(std::span(generation->domains));
            // Preserve global phase order; grouping all work per domain would
            // change replay ordering. The view expires with this synchronous draw.
            for (const auto& domain : domains)
                if (domain->staticCache) draw.drawStaticScene(*domain->staticCache, math::mat4(1.0f));
            for (const auto& domain : domains)
                if (domain->dynamicHandle) scene::drawSceneHandle(draw, *domain->dynamicHandle);
            for (const auto& domain : domains) {
                for (const auto& slice : domain->living) {
                    const auto& c = slice.channel;
                    const auto animation = surfaces::evaluateLivingPresentation(c,
                        draw.precisePresentationTimeSeconds(), livingControls);
                    scene::drawSceneHandle(draw, slice.handle, math::mat4(1.0f), math::vec4(1.0f),
                        animation.emissiveScale, true, animation.arcLengthPulse);
                }
            }
        });
        if (tour) tour->observe(outcome);
        const auto action = frameProgress.observe(outcome);
        if (action == ShowcaseFrameAction::Failed)
            throw std::runtime_error(frameProgress.failureDiagnostic());
        if (action == ShowcaseFrameAction::Complete) break;
    }
    rebuilder.drain();
    if (tour) {
        const auto result = loop.finishCaptures();
        if (result != VK_SUCCESS) throw vk::VulkanError("inspection tour capture retirement failed", result);
        tour->advance();
        if (!tour->complete()) throw std::runtime_error(tour->error());
        if (cli.captureOutput.empty())
            std::printf("[proc2B_showcase] inspection tour complete: %s/tour.tsv\n", cli.tourOutput.c_str());
        else
            std::printf("[proc2B_showcase] front study capture complete: %s/capture.tsv\n", cli.captureOutput.c_str());
    } else {
        ctx.device().waitIdle();
    }
    return 0;
}
#endif

} // namespace

int main(int argc, char** argv) try {
    using namespace mgfx;
    ShowcaseCli cli = parseCli(argc, argv);

    if (cli.modern) {
#if MGFX_HAS_PROC2B_WORLDS
        return runModernShowcase(cli);
#else
        throw std::invalid_argument("modern showcase requires MGFX_PROC2B_WORLDS");
#endif
    }

#if !MGFX_HAS_PROC2B_WORLDS
    throw std::invalid_argument("legacy showcase requires MGFX_PROC2B_WORLDS");
#else
    core::TaskGraph cpuPool(4u);
    const auto t0 = std::chrono::steady_clock::now();
    const auto compiled = synthesizeSelectedWorld(cli, cpuPool);
    const double synthMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    const auto budget = procedural2B::resolveQualityBudget(cli.tier, cli.density);
    const auto score = procedural2B::worlds::scoreCompiledWorld(compiled, budget, nullptr);

    std::printf(
        "[proc2B_showcase] world=%s tier=%.*s density=%.2f seed=0x%llx (candidates=%u) synthesized in %.1f ms\n"
        "  meshes=%zu objects=%zu tris=%zu textures=%zu (%.2f MiB) "
        "materials=[unlit=%u corePbr=%u extPbr=%u] lights=%u living=%u\n"
        "  aesthetic_score=%.1f/100 [budget=%.1f exec=%.1f contrast=%.1f keepout=%.1f rhythm=%.1f]\n"
        "  sha256=%s modules=%s\n",
        cli.world.c_str(),
        static_cast<int>(procedural2B::performanceTierName(cli.tier).size()),
        procedural2B::performanceTierName(cli.tier).data(),
        compiled.receipt.featureDensity,
        static_cast<unsigned long long>(cli.seed),
        cli.candidates,
        synthMs,
        compiled.receipt.meshCount,
        compiled.receipt.objectCount,
        compiled.receipt.totalTriangles,
        compiled.receipt.textureCount,
        static_cast<double>(compiled.receipt.totalTextureBytes) / (1024.0 * 1024.0),
        compiled.receipt.texturedUnlitMaterials,
        compiled.receipt.corePbrMaterials,
        compiled.receipt.extendedPbrMaterials,
        compiled.receipt.punctualLightCount,
        compiled.receipt.livingObjectCount,
        score.overallScore * 100.0f,
        score.budgetScore * 100.0f,
        score.executionClassScore * 100.0f,
        score.luminanceContrastScore * 100.0f,
        score.keepoutClearanceScore * 100.0f,
        score.spatialRhythmScore * 100.0f,
        compiled.receipt.contentSha256.c_str(),
        procedural2B::kconfigModuleSummary().c_str());

    if (!compiled.receipt.sceneValidationPassed) {
        std::fprintf(stderr, "[proc2B_showcase] scene validation failed!\n");
        return 1;
    }
    if (cli.headlessCompileOnly) {
        return 0;
    }

    vk::Context ctx(vk::Context::CreateInfo{
        .width  = 1600,
        .height = 900,
        .title  = "mGFX — Procedural 2B Sanctuary Showcase",
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    Engine::Config cfg{};
    cfg.quality = (cli.tier == procedural2B::PerformanceTier::Med)
        ? RenderQuality::mobile()
        : RenderQuality::high();
    if (cli.tier == procedural2B::PerformanceTier::Med) {
        cfg.enableDirectForward = true;
        cfg.texturedUnlitMaterials = true;
        cfg.maxCullingDrawsPerFrame = 0;
        cfg.postProcess.autoExposureEnabled = false;
        cfg.desktopOutputLayout = PresentationOutputLayout::SingleView;
        cfg.quality.presentationPath = PresentationPath::DirectForward;
        cfg.quality.directForwardSamples = 4;
    }
    cfg.maxMaterials = 256;

    Engine engine(ctx, swap, loop, cfg);

    struct LivingShowcaseSlice {
        scene::SceneHandle handle;
        procedural2B::LivingPhaseChannel channel{};
    };
    scene::SceneHandle staticHandle{};
    scene::SceneHandle windHandle{};
    std::vector<LivingShowcaseSlice> livingSlices{};

    // Partition static opaque objects (`!windSway && Opaque`) from `windSway`/blended
    // objects and merge L3 living objects into <= 4 phase buckets so `StaticSceneDrawCache`
    // caches `staticHandle` cleanly without rejecting on `windSway`:
    std::unordered_set<std::size_t> livingSet;
    for (const auto& lb : compiled.livingObjects) {
        livingSet.insert(lb.objectIndex);
    }
    std::vector<std::size_t> staticIndices;
    std::vector<std::size_t> windIndices;
    for (std::size_t i = 0; i < compiled.scene.objects.size(); ++i) {
        if (livingSet.contains(i)) continue;
        const auto& obj = compiled.scene.objects[i];
        bool isOpaque = true;
        if (obj.material >= 0 && static_cast<std::size_t>(obj.material) < compiled.scene.materials.size()) {
            isOpaque = (compiled.scene.materials[static_cast<std::size_t>(obj.material)].alphaMode ==
                        scene::AlphaMode::Opaque);
        }
        if (!obj.windSway && isOpaque) {
            staticIndices.push_back(i);
        } else {
            windIndices.push_back(i);
        }
    }

    if (!staticIndices.empty()) {
        staticHandle = engine.adopt(
            extractShowcaseSubset(compiled.scene, "#static", staticIndices));
    }
    if (!windIndices.empty()) {
        windHandle = engine.adopt(
            extractShowcaseSubset(compiled.scene, "#wind", windIndices));
    }

    constexpr std::size_t kPhaseBuckets = 4u;
    std::array<std::vector<std::size_t>, kPhaseBuckets> bucketIndices{};
    std::array<procedural2B::LivingPhaseChannel, kPhaseBuckets> bucketChannels{};
    std::array<bool, kPhaseBuckets> bucketUsed{false, false, false, false};

    for (const auto& lb : compiled.livingObjects) {
        if (lb.objectIndex >= compiled.scene.objects.size()) continue;
        const float normPhase = std::max(0.0f, lb.channel.phaseOffsetRadians) /
                                (0.5f * std::numbers::pi_v<float>);
        const std::size_t b = static_cast<std::size_t>(std::floor(normPhase + 0.5f)) % kPhaseBuckets;
        bucketIndices[b].push_back(lb.objectIndex);
        if (!bucketUsed[b]) {
            bucketChannels[b] = lb.channel;
            bucketUsed[b] = true;
        }
    }
    for (std::size_t b = 0; b < kPhaseBuckets; ++b) {
        if (bucketIndices[b].empty()) continue;
        LivingShowcaseSlice slice{};
        slice.handle = engine.adopt(extractShowcaseSubset(
            compiled.scene, "#living_b" + std::to_string(b), bucketIndices[b]));
        slice.channel = bucketChannels[b];
        livingSlices.push_back(std::move(slice));
    }

    scene::StaticSceneDrawCache drawCache(staticHandle);

    if (compiled.scene.atmosphereAuthored) {
        engine.setAtmosphere(compiled.scene.atmosphere);
    }
    if (!compiled.scene.lights.empty()) {
        engine.setLights(compiled.scene.lights);
    }

    const auto startClock = std::chrono::steady_clock::now();
    ShowcaseFrameProgress frameProgress(cli.maxFrames);
    std::printf("[proc2B_showcase] Q closes the showcase\n");
    while (!ctx.shouldClose()) {
        ctx.pollEvents();
        if (glfwGetKey(ctx.window().glfw(), GLFW_KEY_Q) == GLFW_PRESS) {
            glfwSetWindowShouldClose(ctx.window().glfw(), GLFW_TRUE);
            break;
        }
        const float tSec = std::chrono::duration<float>(
            std::chrono::steady_clock::now() - startClock).count();

        // Gentle meditative sanctuary camera orbit across the Engawa & Zen garden:
        const float angle = 0.16f * std::sin(tSec * 0.25f);
        Camera cam{
            .eye    = {std::sin(angle) * 3.2f, 1.75f + 0.15f * std::sin(tSec * 0.4f), 3.6f},
            .target = {0.0f, 1.35f, -4.5f},
            .fovYRad = math::radians(55.0f),
        };

        const auto outcome = engine.runFrame(cam, [&](Drawable& draw) {
            if (!staticIndices.empty()) {
                draw.drawStaticScene(drawCache, math::mat4(1.0f));
            }
            if (!windIndices.empty()) {
                scene::drawSceneHandle(draw, windHandle, math::mat4(1.0f));
            }
            for (const auto& slice : livingSlices) {
                const float strength = procedural2B::surfaces::evaluateLivingChannelStrength(
                    slice.channel, tSec);
                const auto pulse = procedural2B::surfaces::evaluateLivingArcLengthPulse(
                    slice.channel, tSec);
                scene::drawSceneHandle(
                    draw, slice.handle, math::mat4(1.0f), math::vec4(1.0f),
                    strength, true, pulse);
            }
        });

        const auto action = frameProgress.observe(outcome);
        if (action == ShowcaseFrameAction::Failed)
            throw std::runtime_error(frameProgress.failureDiagnostic());
        if (action == ShowcaseFrameAction::Complete) break;
    }

    ctx.device().waitIdle();
    return 0;
#endif
} catch (const std::exception& e) {
    std::fprintf(stderr, "[proc2B_showcase] fatal: %s\n", e.what());
    return 1;
}
