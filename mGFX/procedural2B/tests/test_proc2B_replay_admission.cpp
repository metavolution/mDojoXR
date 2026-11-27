#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>

#include "mgfx/procedural2B/core/ReplayPartition.h"
#include "mgfx/procedural2B/core/ReplayUploadBudget.h"

namespace {
namespace scene = mgfx::scene;
namespace math = mgfx::math;
using namespace mgfx::procedural2B;

int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }
}

template<class F>
void admissionFailure(F&& operation, AdmissionFailure reason,
                      const char* message = "over-budget or unsupported input must reject") {
    try {
        operation();
        require(false, message);
    } catch (const GenerationAdmissionError& error) {
        require(error.reason == reason, "admission must retain its typed failure reason");
    }
}

template<class F>
void invalidInput(F&& operation) {
    try {
        operation();
        require(false, "invalid replay input must reject");
    } catch (const std::invalid_argument&) {
        require(true, "invalid replay input rejected");
    }
}

template<class F>
void admissionSuccess(F&& operation, const char* message) {
    try {
        operation();
        require(true, message);
    } catch (const std::exception& error) {
        require(false, message);
        std::cerr << "  unexpected rejection: " << error.what() << '\n';
    }
}

std::shared_ptr<const scene::TexturePayload> payload(std::uint32_t edge = 1) {
    std::vector<std::uint8_t> bytes;
    std::vector<scene::TextureMipSlice> mips;
    for (std::uint32_t size = edge, level = 0; ; size /= 2, ++level) {
        const auto count = std::size_t(size) * size * 4u;
        mips.push_back({level, size, size, bytes.size(), count});
        bytes.resize(bytes.size() + count, 127);
        if (size == 1) break;
    }
    return std::make_shared<const scene::TexturePayload>(scene::TexturePayload::fromPreparedMipData(
        scene::TexturePayloadFormat::Rgba8Srgb, scene::TextureSource::Role::Color,
        edge, edge, std::move(bytes), std::move(mips)));
}

CompiledWorld fixture(std::size_t objects = 4) {
    CompiledWorld world;
    auto& s = world.scene;
    s.sourcePath = "fixture://replay-contract";
    s.sourceFormat = "contract";
    s.metadata["fixture"] = "immutable-source";
    s.preferStaticChunkReplay = true;
    scene::MeshData mesh;
    mesh.name = "one-triangle";
    for (auto position : {math::vec3(0, 0, 0), math::vec3(0, 0, 1), math::vec3(1, 0, 0)}) {
        scene::Vertex vertex{};
        vertex.position = position;
        vertex.normal = {0, 1, 0};
        vertex.uv = {position.x, position.z};
        mesh.vertices.push_back(vertex);
    }
    mesh.indices = {0, 1, 2};
    mesh.chunks.push_back({0, 3, {{0.5f, 0, 0.5f}, 1.0f}});
    mesh.preparedTriangleSourceOrdinals = {17};
    s.meshes.push_back(std::move(mesh));
    scene::TextureSource texture;
    texture.preparedPayload = payload();
    s.textures = {texture, texture}; // Two references, one immutable CPU payload.
    scene::MaterialDef material;
    material.name = "authored-emission";
    material.baseColor = 0;
    material.emissive = 1;
    material.emissiveFactor = {0.25f, 0.5f, 0.125f};
    s.materials.push_back(material);
    for (std::size_t i = 0; i < objects; ++i) {
        scene::SceneObject object;
        object.name = "object-" + std::to_string(i);
        object.mesh = 0;
        object.material = 0;
        object.transform[3].x = static_cast<float>(i);
        object.metadata["source"] = object.name;
        object.sourcePrimitiveIndex = static_cast<std::int32_t>(i);
        s.objects.push_back(std::move(object));
    }
    if (objects > 1) s.objects[1].windSway = true;
    if (objects > 2) world.livingObjects.push_back({2, LivingPhaseChannel{}});
    if (objects > 3) world.livingObjects.push_back({3, LivingPhaseChannel{}});
    // This unit fixture supplies the partition's existing admitted-scene receipt;
    // it does not synthesize a world or attest native/compiler qualification.
    world.receipt.sceneValidationPassed = true;
    return world;
}

void testPartitionPreservesObjectsAndResources() {
    const auto world = fixture();
    const auto result = partitionReplay(world);
    require(result.staticScene.objects.size() == 1 && result.dynamicScene.objects.size() == 1 &&
                result.livingGroups.size() == 1 && result.livingGroups[0].scene.objects.size() == 2,
            "equal living channels must group while static and wind stay separate");
    std::map<std::string, unsigned> inventory;
    const auto inspect = [&](const scene::Scene& s) {
        const bool completeResources = s.meshes.size() == 1 && s.materials.size() == 1 && s.textures.size() == 2;
        require(completeResources,
                "each partition must compact shared resources exactly once");
        if (!completeResources) return; // Report a broken partition without indexing missing resources.
        require(s.metadata == world.scene.metadata && s.preferStaticChunkReplay,
                "partition must retain scene metadata and replay preference");
        require(s.meshes[0].indices == world.scene.meshes[0].indices &&
                    s.meshes[0].preparedTriangleSourceOrdinals == std::vector<std::uint32_t>{17} &&
                    s.meshes[0].chunks.size() == 1,
                "copied mesh must retain topology, chunk and derivative provenance");
        require(s.materials[0].baseColor == 0 && s.materials[0].emissive == 1 &&
                    s.textures[0].preparedPayload == world.scene.textures[0].preparedPayload &&
                    s.textures[1].preparedPayload == s.textures[0].preparedPayload,
                "remapping must preserve immutable payload sharing and material references");
        for (const auto& object : s.objects) {
            ++inventory[object.name];
            require(object.mesh == 0 && object.material == 0 &&
                        object.metadata.at("source") == object.name &&
                        object.transform[3].x == static_cast<float>(object.sourcePrimitiveIndex),
                    "object remapping must preserve authored placement and source identity");
        }
    };
    inspect(result.staticScene);
    inspect(result.dynamicScene);
    if (!result.livingGroups.empty()) inspect(result.livingGroups[0].scene);
    require(inventory.size() == world.scene.objects.size(), "partition may not lose or invent objects");
    for (const auto& object : world.scene.objects)
        require(inventory[object.name] == 1, "each source object must occur in exactly one partition");
    require(world.scene.objects[2].mesh == 0 && world.scene.textures.size() == 2 &&
                world.scene.meshes[0].preparedTriangleSourceOrdinals[0] == 17,
            "partition must not mutate its source");

    auto s = world.scene;
    s.meshes.insert(s.meshes.begin(), scene::MeshData{});
    s.materials.insert(s.materials.begin(), scene::MaterialDef{});
    s.textures.insert(s.textures.begin(), scene::TextureSource{});
    for (auto& object : s.objects) { object.mesh = 1; object.material = 1; }
    s.materials[1].baseColor = 1;
    s.materials[1].emissive = 2;
    const std::array<std::size_t, 2> selected{3, 2};
    auto extracted = extractReplaySubScene(s, selected, "#selected");
    require(extracted.objects.size() == 2 && extracted.meshes.size() == 1 && extracted.materials.size() == 1 &&
                extracted.textures.size() == 2 && extracted.objects[0].name == "object-3" &&
                extracted.objects[1].name == "object-2" && extracted.objects[0].mesh == 0 &&
                extracted.materials[0].baseColor == 0 && extracted.materials[0].emissive == 1,
            "nonzero source indices must compact and retain requested object order");
    if (!extracted.meshes.empty() && !extracted.meshes[0].vertices.empty())
        extracted.meshes[0].vertices[0].position.x = 123.0f;
    require(s.meshes[1].vertices[0].position.x == 0.0f,
            "extracted mutable mesh containers must be independently owned");
}

void testCompleteLivingGrouping() {
    const auto split = [](LivingPhaseChannel channel) {
        auto world = fixture();
        world.livingObjects[1].channel = channel;
        require(partitionReplay(world).livingGroups.size() == 2,
                "changing any living-channel field must split groups");
    };
    for (auto field : {&LivingPhaseChannel::pulseAmplitude, &LivingPhaseChannel::pulseFrequencyHz,
                       &LivingPhaseChannel::phaseOffsetRadians, &LivingPhaseChannel::solitonSpeed,
                       &LivingPhaseChannel::solitonWidth}) {
        LivingPhaseChannel c;
        c.*field += 0.125f;
        split(c);
    }
    for (unsigned component = 0; component < 3; ++component) {
        LivingPhaseChannel c;
        c.baseEmissive[component] = 0.125f;
        split(c);
    }
    LivingPhaseChannel c;
    c.phaseGroup = 1; split(c);
    c = {}; c.mode = LivingAnimationMode::Breathing; split(c);
    for (unsigned change = 0; change < 8; ++change) {
        auto world = fixture();
        auto material = world.scene.materials[0];
        switch (change) {
            case 0: material.alphaMode = scene::AlphaMode::Blend; break;
            case 1: material.unlit = true; break;
            case 2: material.analyticUnlitGuides = true; break;
            case 3: material.transmission = 0.5f; break;
            case 4: material.emissiveStrength += 0.25f; break;
            default: material.emissiveFactor[change - 5] += 0.25f; break;
        }
        world.scene.materials.push_back(material);
        world.scene.objects[3].material = 1;
        require(partitionReplay(world).livingGroups.size() == 2,
                "different baseline emission or shader capability must split living groups");
    }
    auto precedence = fixture();
    precedence.scene.objects[2].windSway = true;
    require(partitionReplay(precedence).dynamicScene.objects.size() == 1,
            "living binding takes precedence over dynamic hints without duplicating objects");
    for (unsigned hint = 0; hint < 4; ++hint) {
        auto world = fixture(1);
        switch (hint) {
            case 0: world.scene.objects[0].metadata["mgfx:wind_sway"] = "1"; break;
            case 1: world.scene.materials[0].alphaMode = scene::AlphaMode::Mask; break;
            case 2: world.scene.materials[0].alphaMode = scene::AlphaMode::Blend; break;
            case 3: world.scene.materials[0].transmission = 0.25f; break;
        }
        auto result = partitionReplay(world);
        require(result.staticScene.objects.empty() && result.dynamicScene.objects.size() == 1,
                "wind, alpha and transmission must retain dynamic replay classification");
    }
}

void testPartitionRejectionsAndCopyBudget() {
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    for (unsigned mutation = 0; mutation < 7; ++mutation) {
        auto world = fixture();
        switch (mutation) {
            case 0: world.receipt.sceneValidationPassed = false; break;
            case 1: world.livingObjects.push_back(world.livingObjects[0]); break;
            case 2: world.livingObjects[0].objectIndex = 99; break;
            case 3: world.scene.objects[2].material = -1; break;
            case 4: world.scene.materials[0].emissive = 99; break;
            case 5: world.livingObjects[0].channel.solitonWidth = std::numeric_limits<float>::quiet_NaN(); break;
            case 6: world.livingObjects[0].channel.mode = static_cast<LivingAnimationMode>(255); break;
        }
        invalidInput([&] { (void)partitionReplay(world); });
    }
    auto world = fixture(3); // One shared mesh copied into static, wind and living scenes.
    const auto& mesh = world.scene.meshes[0];
    const auto geometry = mesh.vertices.size() * sizeof(scene::Vertex) + mesh.indices.size() * sizeof(std::uint32_t);
    const auto derivatives = sizeof(scene::MeshChunk) + sizeof(std::uint32_t);
    const auto totalCopies = 3 * (geometry + derivatives);
    policy.compiler.maxUniqueTriangles = 1;
    policy.compiler.maxGeometryBytes = (totalCopies - 2 * derivatives) / 2;
    policy.compiler.maxInstances = 3;
    policy.budget.maxTextureBytes = 4; // Both texture references share the same four bytes.
    require(partitionReplay(world, &policy).livingGroups.size() == 1,
            "exact copied geometry, instances and unique CPU texture boundary must pass");
    --policy.compiler.maxGeometryBytes;
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::GeometryBudget);
    ++policy.compiler.maxGeometryBytes;
    policy.compiler.maxInstances = 2;
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::InstanceBudget);
    policy.compiler.maxInstances = 3;
    policy.budget.maxTextureBytes = 3;
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::TextureBudget);
    policy.budget.maxTextureBytes = 4;
    policy.maxLivingGroups = 0;
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::ObjectBudget);
    policy.maxLivingGroups = 1;
    auto unsupported = world;
    unsupported.scene.nodes.resize(1);
    admissionFailure([&] { (void)partitionReplay(unsupported, &policy); }, AdmissionFailure::InvalidInput);
    unsupported = world;
    unsupported.scene.textures[0].preparedPayload.reset();
    admissionFailure([&] { (void)partitionReplay(unsupported, &policy); }, AdmissionFailure::InvalidInput);
    policy.compiler.maxGeometryBytes = std::numeric_limits<std::size_t>::max();
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::InvalidInput);
}

void testUploadBoundariesAndRollback() {
    auto world = fixture(1);
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    const auto& mesh = world.scene.meshes[0];
    const auto geometry = mesh.vertices.size() * sizeof(scene::Vertex) + mesh.indices.size() * sizeof(std::uint32_t);
    policy.compiler.maxGeometryBytes = geometry / 2;
    policy.compiler.maxInstances = 2;
    ReplayUploadBudget geometryBudget(policy);
    geometryBudget.admit(world.scene); // Exactly 2*maxGeometryBytes.
    admissionFailure([&] { geometryBudget.admit(world.scene); }, AdmissionFailure::GeometryBudget);
    geometryBudget.admit(scene::Scene{}); // Rejection must not poison committed accounting.
    require(true, "rejected geometry upload must leave committed allowances intact");

    policy.compiler.maxGeometryBytes = 4096;
    ReplayUploadBudget instances(policy);
    auto two = world.scene;
    two.objects[0].instanceTransforms.assign(2, math::mat4(1));
    instances.admit(two);
    admissionFailure([&] { instances.admit(world.scene); }, AdmissionFailure::InstanceBudget);
    instances.admit(scene::Scene{});
    require(true, "rejected instance upload must leave committed allowances intact");

    ReplayUploadBudget rollback(policy);
    auto tooMany = world.scene;
    tooMany.objects[0].instanceTransforms.assign(3, math::mat4(1));
    admissionFailure([&] { rollback.admit(tooMany); }, AdmissionFailure::InstanceBudget);
    rollback.admit(two);
    require(true, "rejected candidate must leave room for an admissible smaller candidate");
    auto encoded = world.scene;
    encoded.textures[0].preparedPayload.reset();
    ReplayUploadBudget invalid(policy);
    admissionFailure([&] { invalid.admit(encoded); }, AdmissionFailure::InvalidInput);
    invalid.admit(two);
    require(true, "invalid payload rejection must consume no allowance");

    // Only ~342 KiB resident payload: repeated logical uploads exercise the 4 MiB
    // allowance without allocating/uploading native images or duplicating pixels.
    policy.budget.maxTextureBytes = 0;
    policy.compiler.maxInstances = 17;
    ReplayUploadBudget textures(policy);
    auto big = world.scene;
    big.textures.resize(1);
    big.materials[0].emissive = 0;
    big.textures[0].preparedPayload = payload(256);
    require(big.textures[0].preparedPayload->bytes().size() == 349524,
            "complete mip fixture must have the independent expected byte count");
    for (unsigned i = 0; i < 12; ++i) textures.admit(big);
    auto tiny = big;
    tiny.textures[0].preparedPayload = payload();
    for (unsigned i = 0; i < 4; ++i) textures.admit(tiny); // 12*349524 + 4*4 == 4 MiB.
    admissionFailure([&] { textures.admit(tiny); }, AdmissionFailure::TextureBudget);
    auto noTexture = tiny;
    noTexture.textures.clear();
    noTexture.materials[0].baseColor = noTexture.materials[0].emissive = scene::kNoTexture;
    textures.admit(noTexture); // The failed seventeenth upload must not spend instance #17.
    require(true, "shared CPU payloads must count per upload without charging rejected candidates");

    for (unsigned overflow = 0; overflow < 3; ++overflow) {
        auto huge = policy;
        if (overflow == 0) huge.compiler.maxGeometryBytes = std::numeric_limits<std::size_t>::max();
        if (overflow == 1) huge.budget.maxTextureBytes = std::numeric_limits<std::size_t>::max();
        if (overflow == 2) huge.compiler.maxInstances = std::numeric_limits<std::size_t>::max();
        admissionFailure([&] { ReplayUploadBudget budget(huge); }, AdmissionFailure::InvalidInput);
    }
}

void testUploadLimitsAreOwned() {
    constexpr std::size_t MiB = 1024u * 1024u;
    const std::array tiers{PerformanceTier::Low, PerformanceTier::Med, PerformanceTier::High};
    const std::array<std::size_t, 3> expectedImageLimits{20u * MiB, 52u * MiB, 196u * MiB};
    for (std::size_t i = 0; i < tiers.size(); ++i) {
        ReplayUploadBudget temporary(resolveGenerationPolicy(tiers[i], 1, true));
        require(temporary.textureByteLimit() == expectedImageLimits[i],
                "temporary policy must retain the independently specified tier image allowance");
        admissionSuccess([&] { temporary.admit(fixture(1).scene); },
                         "admission must work after the temporary policy is destroyed");
    }

    auto world = fixture(1);
    const auto ownedPolicy = [] {
        auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
        policy.compiler.maxGeometryBytes = 150; // One 300-byte triangle upload.
        policy.compiler.maxInstances = 1;
        policy.budget.maxTextureBytes = 0;
        return policy;
    };
    ReplayUploadBudget detached = [&] {
        auto local = ownedPolicy();
        return ReplayUploadBudget(local);
    }();
    admissionSuccess([&] { detached.admit(world.scene); },
                     "returned budget must not borrow a destroyed local policy");
    admissionFailure([&] { detached.admit(world.scene); }, AdmissionFailure::GeometryBudget);

    auto policy = ownedPolicy();
    ReplayUploadBudget frozen(policy);
    policy.compiler.maxGeometryBytes = 0;
    policy.compiler.maxInstances = 0;
    policy.budget.maxTextureBytes = std::numeric_limits<std::size_t>::max();
    require(frozen.textureByteLimit() == 4u * MiB,
            "later policy mutation must not change the owned texture allowance");
    admissionSuccess([&] { frozen.admit(world.scene); },
                     "later policy mutation must not invalidate an existing budget");
    admissionFailure([&] { frozen.admit(world.scene); }, AdmissionFailure::GeometryBudget);

    policy = ownedPolicy();
    policy.compiler.maxGeometryBytes = 4096;
    ReplayUploadBudget instances(policy);
    policy.compiler.maxInstances = 100;
    auto two = world.scene;
    two.objects[0].instanceTransforms.assign(2, math::mat4(1));
    admissionFailure([&] { instances.admit(two); }, AdmissionFailure::InstanceBudget);
    admissionSuccess([&] { instances.admit(world.scene); },
                     "rejected widened-policy input must leave the original instance slot available");
}

void testUploadPartitionAtomicity() {
    auto world = fixture();
    world.scene.textures.clear();
    world.scene.materials[0].baseColor = world.scene.materials[0].emissive = scene::kNoTexture;
    const auto partition = partitionReplay(world);
    auto prefix = partition.staticScene;
    require(prefix.meshes[0].vertices.size() == 3 && prefix.meshes[0].indices.size() == 3 &&
                sizeof(scene::Vertex) == 96,
            "partition fixture must retain the independent 300-byte triangle inventory");
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    policy.compiler.maxGeometryBytes = 600; // Prefix + three partition meshes: 1200 bytes.
    policy.compiler.maxInstances = 5; // Prefix + static + dynamic + two living objects.
    policy.budget.maxTextureBytes = 0;

    scene::TextureSource tinyTexture;
    tinyTexture.preparedPayload = payload();
    scene::TextureSource largeTexture;
    largeTexture.preparedPayload = payload(256);
    scene::Scene fillTextures;
    fillTextures.textures.assign(12, largeTexture);
    fillTextures.textures.insert(fillTextures.textures.end(), 4, tinyTexture);
    // 12*349524 + 4*4 = 4 MiB, with only one shared large CPU payload.
    require(largeTexture.preparedPayload->bytes().size() == 349524,
            "texture rollback oracle must fill the independent four-MiB allowance exactly");
    scene::Scene extraTexture;
    extraTexture.textures.push_back(tinyTexture);
    scene::Scene extraInstance;
    extraInstance.objects.emplace_back();

    const std::array reasons{AdmissionFailure::GeometryBudget, AdmissionFailure::InstanceBudget,
                             AdmissionFailure::InvalidInput, AdmissionFailure::TextureBudget};
    for (std::size_t mutation = 0; mutation < reasons.size(); ++mutation) {
        auto rejected = partition;
        // Earlier scenes spend both geometry and texture allowance in the
        // speculative copy. Later rejection must leave both live counters unchanged.
        rejected.staticScene.textures.push_back(tinyTexture);
        rejected.staticScene.materials[0].baseColor = 0;
        rejected.dynamicScene.textures.push_back(tinyTexture);
        rejected.dynamicScene.materials[0].baseColor = 0;
        auto& living = rejected.livingGroups[0].scene;
        switch (mutation) {
            case 0: rejected.dynamicScene.meshes[0].vertices.resize(9); break;
            case 1: living.objects[0].instanceTransforms.assign(4, math::mat4(1)); break;
            case 2: living.textures.emplace_back(); break; // Missing prepared payload.
            case 3: living.textures.assign(13, largeTexture); break;
        }
        ReplayUploadBudget subject(policy), control(policy);
        subject.admit(prefix);
        control.admit(prefix);
        admissionFailure([&] { subject.admitPartition(rejected); }, reasons[mutation]);
        for (auto* budget : {&subject, &control}) {
            admissionSuccess([&] { budget->admitPartition(partition); },
                             "valid partition must fill remaining geometry/instances after late rejection");
            admissionFailure([&] { budget->admit(prefix); }, AdmissionFailure::GeometryBudget);
            admissionFailure([&] { budget->admit(extraInstance); }, AdmissionFailure::InstanceBudget);
            admissionSuccess([&] { budget->admit(fillTextures); },
                             "late rejection must leave the entire texture allowance available");
            admissionFailure([&] { budget->admit(extraTexture); }, AdmissionFailure::TextureBudget);
        }
    }

    ReplayPartition skipped;
    skipped.staticScene = prefix;
    skipped.dynamicScene = prefix;
    skipped.staticScene.objects.clear();
    skipped.dynamicScene.objects.clear();
    // Resources belonging to unadopted empty scenes must not spend anything,
    // even when their textures would reject single-scene upload admission.
    skipped.staticScene.textures.emplace_back();
    skipped.dynamicScene.textures.emplace_back();
    ReplayUploadBudget budget(policy);
    admissionSuccess([&] { budget.admitPartition(skipped); },
                     "empty static/dynamic partitions must match the hosts' skip behavior");
    admissionSuccess([&] { budget.admitPartition(ReplayPartition{}); },
                     "an entirely empty partition must spend no allowance");
    budget.admit(prefix);
    admissionSuccess([&] { budget.admitPartition(partition); },
                     "skipped resources must leave the full fitting reservation available");
}

void testPartitionStagingIsPerAdoption() {
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    policy.compiler.maxGeometryBytes = 450; // Three 300-byte scene meshes.
    policy.compiler.maxInstances = 3;
    policy.budget.maxTextureBytes = 0;
    ReplayUploadBudget budget(policy);
    auto source = fixture(1).scene;
    const auto texture = source.textures[0];
    {
        auto oversized = source;
        oversized.textures.assign(300000, texture);
        // 1.2 MB of shared logical payload fits, but 300000 aligned uploads
        // exceed the five-MiB-plus-small-geometry/instance staging allowance.
        admissionFailure([&] { budget.admit(oversized); }, AdmissionFailure::ScratchBudget);
    }
    source.textures.assign(100000, texture);
    ReplayPartition partition;
    partition.staticScene = source;
    partition.dynamicScene = source;
    partition.livingGroups.push_back({std::move(source), {}});
    // Same total inventory, now three sequential adoptions. Each needs less
    // than two MB of staging; summing their staging would incorrectly reject.
    admissionSuccess([&] { budget.admitPartition(partition); },
                     "partition staging is per adoption, and scratch rejection must spend no counters");
    scene::Scene extraInstance;
    extraInstance.objects.emplace_back();
    admissionFailure([&] { budget.admit(extraInstance); }, AdmissionFailure::InstanceBudget);
}

void testLogicalUploadSummary() {
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    policy.compiler.maxGeometryBytes = 2000;
    policy.compiler.maxInstances = 8;
    policy.budget.maxTextureBytes = 0;
    ReplayUploadBudget budget(policy);
    const auto zero = budget.summary();
    constexpr std::size_t MiB = 1024u * 1024u;
    const auto instanceSize = sizeof(scene::InstanceData);
    require(zero.geometryBytes == 0 && zero.textureBytes == 0 && zero.instanceBytes == 0 &&
            zero.maxAdoptionStagingBytes == 0 && zero.geometryByteLimit == 4000 &&
            zero.textureByteLimit == 4u * MiB && zero.instanceByteLimit == 8u * instanceSize &&
            zero.stagingByteLimit == 4000 + 4u * MiB + 8u * instanceSize + MiB,
            "summary must copy independently calculated empty charges and limits");
    const auto first = fixture(1).scene; // 288 vertex + 12 index + two 4-byte textures.
    budget.admit(first);
    const auto initial = budget.summary();
    require(initial.geometryBytes == 300 && initial.textureBytes == 8 &&
            initial.instanceBytes == instanceSize && initial.maxAdoptionStagingBytes == 383 + instanceSize,
            "one adoption must report logical payloads and independent padded staging");
    auto second = first;
    second.textures.resize(1);
    second.objects[0].instanceTransforms.assign(2, math::mat4(1));
    ReplayPartition accepted;
    accepted.staticScene = first;
    accepted.dynamicScene = second;
    budget.admitPartition(accepted);
    const auto accumulated = budget.summary();
    require(accumulated.geometryBytes == 900 && accumulated.textureBytes == 20 &&
            accumulated.instanceBytes == 4 * instanceSize &&
            accumulated.maxAdoptionStagingBytes == std::max(383 + instanceSize, 364 + 2 * instanceSize),
            "sequential partition uploads must sum payload charges and retain only maximum staging");

    auto rejected = accepted;
    rejected.staticScene.objects[0].instanceTransforms.assign(3, math::mat4(1));
    rejected.dynamicScene.objects[0].instanceTransforms.assign(3, math::mat4(1));
    admissionFailure([&] { budget.admitPartition(rejected); }, AdmissionFailure::InstanceBudget,
                     "a later partition scene must reject");
    require(budget.summary() == accumulated,
            "late rejection must roll back every copied charge including staging maximum");
    auto overflowing = policy;
    overflowing.compiler.maxInstances = std::numeric_limits<std::size_t>::max();
    admissionFailure([&] { ReplayUploadBudget impossible(overflowing); }, AdmissionFailure::InvalidInput,
                     "overflowing limit multiplication must reject without allocation");
    require(budget.summary() == accumulated, "overflow rejection must not modify existing summary");
}

void testRichAdmission() {
    auto world = fixture(1);
    auto& object = world.scene.objects[0];
    object.instanceAttributes.resize(3);
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    policy.compiler.maxInstances = 3;
    policy.budget.maxTriangles = 3;
    const std::array<const CompiledWorld*, 1> domains{&world};
    const auto generation = [&] { return admitGeneration(policy, domains); };
    admissionSuccess([&] {
        const auto cost = generation();
        require(cost.geometry.instances == 3 && cost.geometry.expandedTriangles == 3,
                "rich generation must count all records and expanded triangles");
    }, "rich generation exact cap must pass");
    admissionSuccess([&] {
        const auto result = partitionReplay(world, &policy);
        require(result.staticScene.objects[0].instanceAttributes.size() == 3,
                "rich partition must preserve the exact-cap records");
    }, "rich partition exact cap must fit the 112-byte copy envelope");
    admissionSuccess([&] { ReplayUploadBudget budget(policy); budget.admit(world.scene); },
                     "rich upload exact cap must pass");

    object.instanceAttributes.resize(4);
    admissionFailure([&] { (void)generation(); }, AdmissionFailure::InstanceBudget,
                     "rich generation above cap must reject");
    try {
        (void)partitionReplay(world, &policy);
        require(false, "rich partition population must reject before byte accounting");
    } catch (const GenerationAdmissionError& error) {
        require(error.reason == AdmissionFailure::InstanceBudget &&
                    std::string(error.what()).find("partition instances") != std::string::npos,
                "rich partition population must reject before byte accounting");
    }
    admissionFailure([&] { ReplayUploadBudget budget(policy); budget.admit(world.scene); },
                     AdmissionFailure::InstanceBudget, "rich upload above cap must reject");

    object.instanceAttributes.resize(3);
    object.instanceTransforms.assign(1, math::mat4(1));
    object.instanceTints.assign(2, math::vec4(1));
    object.instancePbrOverrides.assign(2, math::vec4(0));
    const auto richCost = generation();
    require(richCost.geometry.instances == 3 && richCost.geometry.expandedTriangles == 3,
            "rich generation must override shorter legacy streams");
    policy.budget.maxTriangles = 2;
    admissionFailure([&] { (void)generation(); }, AdmissionFailure::GeometryBudget,
                     "rich expanded triangles above cap must reject");
    policy.budget.maxTriangles = 3;
    object.instanceAttributes.resize(1);
    object.instanceTransforms.assign(2, math::mat4(1));
    const auto shorterRichCost = generation();
    require(shorterRichCost.geometry.instances == 1 && shorterRichCost.geometry.expandedTriangles == 1,
            "rich generation must override longer legacy streams");
    admissionSuccess([&] { (void)partitionReplay(world, &policy); },
                     "partition must use shorter rich population");
    object.instanceTransforms.assign(4, math::mat4(1));
    try {
        (void)partitionReplay(world, &policy);
        require(false, "partition must charge longer shadowed streams as bytes, not population");
    } catch (const GenerationAdmissionError& error) {
        require(error.reason == AdmissionFailure::InstanceBudget &&
                    std::string(error.what()).find("partition instance bytes") != std::string::npos,
                "partition must charge longer shadowed streams as bytes, not population");
    }
    policy.compiler.maxInstances = 1;
    admissionSuccess([&] { ReplayUploadBudget budget(policy); budget.admit(world.scene); },
                     "upload must use shorter rich population");
    policy.compiler.maxInstances = 3;

    // A full rich envelope leaves no room for even one shadowed legacy element.
    object.instanceAttributes.resize(3);
    object.instanceTransforms.clear(); object.instanceTints.clear(); object.instancePbrOverrides.clear();
    const std::array messages{"partition must charge shadowed transforms", "partition must charge shadowed tints",
                              "partition must charge shadowed PBR overrides"};
    for (unsigned field = 0; field < messages.size(); ++field) {
        if (field == 0) object.instanceTransforms.assign(1, math::mat4(1));
        if (field == 1) object.instanceTints.assign(1, math::vec4(1));
        if (field == 2) object.instancePbrOverrides.assign(1, math::vec4(0));
        admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::InstanceBudget,
                         messages[field]);
        object.instanceTransforms.clear(); object.instanceTints.clear(); object.instancePbrOverrides.clear();
    }
    // 224 rich + 64 transform + 32 tints + 16 PBR = 336 bytes.
    // Each individual legacy stream also fits alongside the rich records.
    object.instanceAttributes.resize(2);
    object.instanceTransforms.assign(1, math::mat4(1));
    object.instanceTints.assign(2, math::vec4(1));
    object.instancePbrOverrides.assign(1, math::vec4(0));
    admissionSuccess([&] { (void)partitionReplay(world, &policy); },
                     "combined rich and legacy arrays must fit the exact byte envelope");
    object.instancePbrOverrides.push_back(math::vec4(0));
    admissionFailure([&] { (void)partitionReplay(world, &policy); }, AdmissionFailure::InstanceBudget,
                     "partition must sum all retained rich and legacy bytes");
}

void testRichUploadRollback() {
    auto policy = resolveGenerationPolicy(PerformanceTier::Med, 1, true);
    policy.compiler.maxGeometryBytes = 300; // Two 300-byte meshes.
    policy.compiler.maxInstances = 4;
    policy.budget.maxTextureBytes = 0; // Four MiB logical upload allowance.
    auto prefix = fixture(1).scene;
    prefix.textures.clear();
    prefix.materials[0].baseColor = prefix.materials[0].emissive = scene::kNoTexture;
    auto rejected = prefix;
    rejected.objects[0].instanceAttributes.resize(4);
    scene::TextureSource tiny;
    tiny.preparedPayload = payload();
    rejected.textures.push_back(tiny);
    auto exact = prefix;
    exact.objects[0].instanceAttributes.resize(3);
    ReplayUploadBudget budget(policy), control(policy);
    budget.admit(prefix);
    control.admit(prefix);
    admissionFailure([&] { budget.admit(rejected); }, AdmissionFailure::InstanceBudget,
                     "rich upload over remaining instance cap must reject");
    scene::Scene extraInstance;
    extraInstance.objects.emplace_back();
    scene::TextureSource large;
    large.preparedPayload = payload(256);
    scene::Scene fillTextures;
    fillTextures.textures.assign(12, large);
    fillTextures.textures.insert(fillTextures.textures.end(), 4, tiny);
    scene::Scene extraTexture;
    extraTexture.textures.push_back(tiny);
    for (auto* candidate : {&budget, &control}) {
        admissionSuccess([&] { candidate->admit(exact); },
                         "rich rejection must preserve remaining geometry and instance allowances");
        admissionFailure([&] { candidate->admit(extraInstance); }, AdmissionFailure::InstanceBudget);
        admissionFailure([&] { candidate->admit(prefix); }, AdmissionFailure::GeometryBudget);
        admissionSuccess([&] { candidate->admit(fillTextures); },
                         "rich rejection must preserve the full texture allowance");
        admissionFailure([&] { candidate->admit(extraTexture); }, AdmissionFailure::TextureBudget);
    }
}
} // namespace

int main() {
    try {
        testPartitionPreservesObjectsAndResources();
        testCompleteLivingGrouping();
        testPartitionRejectionsAndCopyBudget();
        testUploadBoundariesAndRollback();
        testUploadLimitsAreOwned();
        testUploadPartitionAtomicity();
        testPartitionStagingIsPerAdoption();
        testLogicalUploadSummary();
        testRichAdmission();
        testRichUploadRollback();
    } catch (const std::exception& error) {
        require(false, error.what());
    }
    std::cout << "Replay admission: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
