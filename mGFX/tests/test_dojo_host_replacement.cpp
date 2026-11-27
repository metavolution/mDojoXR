#include "mgfx/procedural/SpaceshipDojoRoomHost.h"
#include "mgfx/Drawable.h"
#include "mgfx/vk/Context.h"
#include "mgfx/scene/EmbeddedImageStore.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/scene/TextureMipChain.h"
#include "mgfx/vk/AsyncUploader.h"
#include "../src/scene_adopt/ScenePayloadAdmission.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
bool failNextAllocation = false;
}
void* operator new(std::size_t size) {
    if (failNextAllocation) { failNextAllocation = false; throw std::bad_alloc(); }
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {
bool replayFixture = false;
bool allVisible = true;
bool failStagingAllocation = false;
bool failGeneration = false;
bool invalidScene = false;
bool corruptTexture = false;
std::string lastSource;
int destroyed[256]{};
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
mgfx::procedural::DojoRoomRecipe recipe(std::uint64_t seed) {
    mgfx::procedural::DojoRoomRecipe r;
    r.baseRoom.seed = seed;
    return r;
}
}

namespace mgfx::vk {
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_buffer(reinterpret_cast<VkBuffer>(this)), m_size(size), m_usage(usage), m_location(location) {}
Buffer::~Buffer() = default;
Mesh::Mesh(Context&, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
           std::uint32_t vertices, std::uint32_t indices, const math::BoundingSphere& bounds, MeshVertexFormat format)
    : m_vbo(std::move(vbo)), m_ibo(std::move(ibo)), m_vertexCount(vertices), m_indexCount(indices), m_bounds(bounds), m_vertexFormat(format) {}
}
namespace mgfx {
void MaterialLibrary::releaseMaterial(MaterialHandle) noexcept {}
scene::SceneHandle Engine::adopt(const scene::Scene& scene) {
    ++adoptCalls;
    if (failAdopt) throw std::runtime_error("injected adoption failure");
    require(!scene.objects.empty() && scene.objects[0].preserveIndividualReplay,
            "source replay classification missing before adoption");
    if (replayFixture) {
        static vk::Context context;
        scene::SceneHandle h;
        auto buffer = std::make_shared<vk::Buffer>(context, 4096, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                   vk::BufferLocation::DeviceLocal);
        h.meshes.push_back(std::make_unique<vk::Mesh>(context, buffer, buffer, 3, 3, math::BoundingSphere{}));
        h.staticInstanceBuffer = buffer;
        for (std::size_t i = 1; i != 6; ++i) {
            require(scene.objects[i].preserveIndividualReplay, "missing replay opt-in");
            h.materials.push_back(static_cast<MaterialHandle>(100 + i));
            scene::SceneHandle::Object object{};
            object.meshIndex = 0; object.materialIndex = static_cast<std::uint32_t>(i - 1);
            object.sourceObjectIndex = i;
            object.transform = glm::translate(math::mat4(1), math::vec3(static_cast<float>(i), 0, 0));
            object.baseColorTint = math::vec4(.5f, .6f, .7f, .8f);
            object.windSway = true; object.castShadows = false;
            object.temporalObject = TemporalObjectId{500 + i, 7};
            if (i == 2 || i == 4) {
                object.instances.emplace_back();
                object.instances.back().velocity = math::vec4(static_cast<float>(i));
            }
            object.translucent = (i == 3 || i == 4);
            object.hasSkinning = (i == 3);
            if (i == 5) {
                object.staticBatched = true; object.firstStaticBatch = 0; object.staticBatchCount = 1;
                scene::SceneHandle::StaticBatch batch{};
                batch.meshIndex = 0; batch.materialIndex = 4; batch.firstInstance = 9; batch.instanceCount = 3;
                batch.bounds = {math::vec3(2, 3, 4), 5}; batch.windSway = true; batch.castShadows = false;
                batch.chunkBounds.push_back({math::vec3(6, 7, 8), 9});
                h.staticOpaqueBatches.push_back(std::move(batch));
            }
            h.objects.push_back(std::move(object));
        }
        return h;
    }
    const auto id = static_cast<int>(scene.objects[0].sourceNodeIndex);
    scene::SceneHandle h;
    h.materials.push_back(static_cast<MaterialHandle>(id));
    scene::SceneHandle::Object object{};
    object.sourceObjectIndex = static_cast<std::size_t>(id);
    h.objects.push_back(std::move(object));
    h.textures->emplace_back(nullptr, [id](vk::Image*) { ++destroyed[id]; });
    if (failAllocationOnReturn) failNextAllocation = true;
    return h;
}
bool Engine::tryRetireScene(scene::SceneHandle& handle) {
    ++retireCalls;
    const auto decision = decisions.empty() ? Retirement::Ready : decisions.front();
    if (!decisions.empty()) decisions.pop_front();
    if (decision == Retirement::Throw) throw std::runtime_error("injected retirement failure");
    if (decision == Retirement::Busy) return false;
    handle = scene::SceneHandle{};
    return true;
}
}

namespace mgfx::procedural {
static ProceduralRoomState generated(std::uint64_t seed) {
    if (failGeneration) throw std::runtime_error("injected generation failure");
    ProceduralRoomState state;
    state.params.seed = seed;
    state.report.masterSeed = seed;
    state.report.totalInstances = static_cast<std::size_t>(seed % 7 + 1);
    state.report.worldBoundsMax = math::vec3(static_cast<float>(seed));
    state.scene.meshes.emplace_back();
    auto& mesh = state.scene.meshes.back();
    mesh.name = replayFixture ? "Monolith" : "triangle";
    mesh.vertices.resize(3);
    for (auto& vertex : mesh.vertices) {
        vertex.position = math::vec3(0);
        vertex.normal = math::vec3(0, 0, 1);
        vertex.uv = math::vec2(0);
    }
    mesh.vertices[1].position.x = 1.0f;
    mesh.vertices[2].position.y = 1.0f;
    mesh.indices = {0, 1, 2};
    state.scene.materials.resize(12);
    // One registered raw source is deliberately aliased across independent
    // color and normal slots, with distinct sampling and mip semantics.
    const std::array<std::uint8_t, 24> raw = {2,0,0,0, 2,0,0,0,
        255,0,0,255, 0,255,0,255, 0,0,255,255, 128,128,255,255};
    lastSource = scene::EmbeddedImageStore::instance().store(
        corruptTexture ? "image/png" : "image/x-mgfx-raw-rgba", raw.data(), raw.size());
    scene::TextureSource color;
    color.uri = lastSource;
    color.wrapU = scene::TextureSource::Wrap::ClampToEdge;
    color.mag = scene::TextureSource::Filter::Nearest;
    state.scene.textures.push_back(color);
    auto normal = color;
    normal.role = scene::TextureSource::Role::Normal;
    normal.sRGB = false;
    normal.wrapV = scene::TextureSource::Wrap::MirrorRepeat;
    normal.mip = scene::TextureSource::MipFilter::Nearest;
    state.scene.textures.push_back(normal);
    state.scene.materials[3].baseColor = 0;
    state.scene.materials[3].normal = 1;
    scene::SceneObject object;
    object.name = "source-" + std::to_string(seed);
    object.sourceNodeIndex = static_cast<int>(seed);
    object.mesh = invalidScene ? 999 : 0;
    object.material = static_cast<scene::MaterialIndex>(DojoMaterialKind::CrimsonPlasmaLight);
    state.scene.objects.push_back(std::move(object));
    if (replayFixture) {
        const DojoMaterialKind kinds[] = {DojoMaterialKind::CrimsonPlasmaLight,
            DojoMaterialKind::HolographicMandala, DojoMaterialKind::MossBasaltZenStone,
            DojoMaterialKind::PiezoelectricCrystal, DojoMaterialKind::CrimsonPlasmaLight};
        for (int i = 1; i != 6; ++i) {
            scene::SceneObject extra;
            extra.sourceNodeIndex = i; extra.mesh = 0;
            extra.material = i == 5 ? -1 : static_cast<scene::MaterialIndex>(kinds[i - 1]);
            state.scene.objects.push_back(std::move(extra));
        }
    }
    if (failStagingAllocation) failNextAllocation = true;
    return state;
}
ProceduralRoomState generateSpaceshipDojoRoom(const DojoRoomRecipe& r) { return generated(r.baseRoom.seed); }
ProceduralTempleComplexState generateSpaceshipTempleComplex(const DojoTempleComplexRecipe& r) {
    ProceduralTempleComplexState result;
    result.recipe = r;
    result.mergedState = generated(r.seed);
    result.placedRooms.emplace_back();
    result.placedRooms.back().nodeId = static_cast<std::uint32_t>(r.seed);
    if (replayFixture) {
        result.placedRooms[0].firstObjectIndex = 0; result.placedRooms[0].objectCount = 3;
        result.placedRooms.emplace_back(); result.placedRooms[1].firstObjectIndex = 3;
        result.placedRooms[1].objectCount = 2;
        result.portals.emplace_back(); result.portals[0].firstObjectIndex = 5; result.portals[0].objectCount = 1;
    }
    return result;
}
std::vector<bool> evaluateTempleComplexVisibility(const ProceduralTempleComplexState&,
    const math::vec3&, const math::vec3&, float, float) noexcept { return {true, allVisible}; }
DojoRoomRecipe makeCanonicalRoom01Recipe(std::uint64_t seed, DojoPerformanceTier tier) {
    auto r = recipe(seed); r.baseRoom.tier = tier; return r;
}
DojoRoomRecipe makeZenSanctuaryDojoRecipe(std::uint64_t seed, DojoPerformanceTier tier, float density) {
    auto r = makeCanonicalRoom01Recipe(seed, tier); r.baseRoom.featureDensity = density; return r;
}
DojoRoomRecipe makeCrystalOvergrowthRecipe(std::uint64_t seed, DojoPerformanceTier tier, float density) {
    return makeZenSanctuaryDojoRecipe(seed, tier, density);
}
DojoTempleComplexRecipe makeCanonicalTempleComplexRecipe(std::uint64_t seed, DojoPerformanceTier tier, float density) {
    DojoTempleComplexRecipe r; r.seed = seed; r.tier = tier; r.featureDensity = density; return r;
}
DojoTempleComplexRecipe makeCruciformTempleComplexRecipe(std::uint64_t seed, DojoPerformanceTier tier, float density) {
    return makeCanonicalTempleComplexRecipe(seed, tier, density);
}
}

namespace {
using namespace mgfx;
using namespace mgfx::procedural;
void check(const SpaceshipDojoRoomHost& host, int id, bool complex) {
    require(host.hasAdoptedScene(), "active handle lost");
    require(host.sceneHandle().objects.at(0).sourceObjectIndex == static_cast<std::size_t>(id), "active handle changed");
    require(host.report().masterSeed == static_cast<std::uint64_t>(id), "room state changed");
    require(host.semanticConfig().seed == static_cast<std::uint64_t>(id), "semantic state changed");
    require(host.instanceVelocities().size() == static_cast<std::size_t>(id % 7 + 1), "velocities changed");
    require(host.isMultiRoomComplex() == complex, "complex flag changed");
    if (complex) require(host.complexState().placedRooms.at(0).nodeId == static_cast<unsigned>(id), "complex state changed");
    require(destroyed[id] == 0, "active resource destroyed");
}
void checkContribution(SpaceshipDojoRoomHost& host, int id) {
    scene::Scene out;
    host.contribute(out);
    require(out.objects.size() == 1 && out.objects[0].sourceNodeIndex == id && out.objects[0].preserveIndividualReplay,
            "contribution changed");
}
template<class F> void throws(F&& f) {
    bool caught = false;
    try { f(); } catch (const std::exception&) { caught = true; }
    require(caught, "expected injected failure");
}
void checkPrepared(const scene::Scene& snapshot, bool mean, bool decoded = true) {
    using Source = scene::TextureSource;
    require(snapshot.textures.size() == 2, "retained texture slots missing");
    for (const auto& t : snapshot.textures) {
        require(bool(t.preparedPayload), "retained texture payload missing");
        require(t.uri.empty(), "retained texture still refers to registration");
        require(t.preparedPayload->sourceDecodeSucceeded() == decoded,
                "retained texture decoded bytes lost");
        require(scene::validateTexturePayload(*t.preparedPayload).ok, "retained texture payload invalid");
        require(t.preparedPayload->width() == (decoded ? 2u : 1u), "retained texture extent changed");
        if (decoded) {
            require(t.preparedPayload->bytes().size() == 20, "retained texture decoded bytes lost");
        }
    }
    const auto& color = snapshot.textures[0];
    const auto& normal = snapshot.textures[1];
    if (decoded) {
        const auto b = color.preparedPayload->bytes();
        require(b[0] == 255 && b[4] == 0 && b[5] == 255, "retained texture decoded bytes lost");
        const auto n = normal.preparedPayload->bytes();
        if (mean) {
            const auto component = [&](std::size_t i) { return 2.0f * n[i] / 255.0f - 1.0f; };
            const float x = component(16), y = component(17), z = component(18);
            const float lengthSquared = x * x + y * y + z * z;
            require(n[0] > 190 && n[0] < 210 && n[1] > 45 && n[1] < 65 &&
                    lengthSquared > .01f && lengthSquared < .16f,
                    "mean normal payload did not retain variance");
        } else require(n[0] == 255 && n[1] == 0, "direction normal base bytes changed");
    }
    require(color.role == Source::Role::Color && color.sRGB &&
            color.preparedPayload->format() == scene::TexturePayloadFormat::Rgba8Srgb &&
            color.wrapU == Source::Wrap::ClampToEdge && color.mag == Source::Filter::Nearest,
            "color texture semantics changed");
    require(normal.role == Source::Role::Normal && !normal.sRGB &&
            normal.preparedPayload->format() == scene::TexturePayloadFormat::Rgba8Unorm &&
            normal.wrapV == Source::Wrap::MirrorRepeat && normal.mip == Source::MipFilter::Nearest &&
            normal.preparedPayload->normalEncoding() == (mean && decoded ? scene::TextureNormalEncoding::Rgba8Mean :
                                                               scene::TextureNormalEncoding::Direction),
            "normal texture semantics changed");
    require(color.preparedPayload != normal.preparedPayload, "different roles unexpectedly share a payload");
    if (!decoded) {
        const auto c = color.preparedPayload->bytes();
        const auto n = normal.preparedPayload->bytes();
        require(c.size() == 4 && c[0] == 255 && c[1] == 255 && c[2] == 255 && c[3] == 255 &&
                n.size() == 4 && n[0] == 128 && n[1] == 128 && n[2] == 255 && n[3] == 255,
                "fallback texture identities changed");
    }
    require(snapshot.materials[3].baseColor == 0 && snapshot.materials[3].normal == 1,
            "material texture bindings changed");
}
void retainedTextures() {
    auto& store = scene::EmbeddedImageStore::instance();
    const std::array<std::uint8_t, 1> sentinelBytes{42};
    const auto sentinel = store.store("sentinel", sentinelBytes.data(), sentinelBytes.size());
    const auto entries = store.entryCount(), bytes = store.totalBytes();
    Engine engine;
    engine.config().adoptNormalMeanMips = true;
    engine.config().maxDecodedTextureBytes = 16;
    engine.config().maxConcurrentDecodedTextureBytes = 16;
    const std::size_t workspace = 16 + 20 + 2 * (sizeof(scene::TextureMipSlice) +
        sizeof(vk::ImageUploadRegion) + sizeof(VkBufferImageCopy)) + scene::normalMeanScratchBytes(2, 2);
    engine.config().maxTexturePreparationWorkspaceBytes = workspace;
    SpaceshipDojoRoomHost host;
    for (bool complex : {false, true}) {
        if (complex) {
            DojoTempleComplexRecipe r; r.seed = 81;
            require(host.rebuildComplex(engine, r), "retained complex rebuild failed");
        } else require(host.rebuild(engine, recipe(80)), "retained single rebuild failed");
        scene::Scene first, second;
        host.contribute(first); host.contribute(second);
        checkPrepared(first, true); checkPrepared(second, true);
        require(store.entryCount() == entries && store.totalBytes() == bytes && !store.acquire(lastSource),
                "candidate registration survived cooking");
        for (std::size_t i = 0; i < first.textures.size(); ++i) {
            require(first.textures[i].preparedPayload == second.textures[i].preparedPayload,
                    "contributor payload owners differ");
            if (complex) require(first.textures[i].preparedPayload ==
                host.complexState().mergedState.scene.textures[i].preparedPayload,
                "complex retained copy lost payload owner");
        }
        require(!scene::validateScene(first).hasErrors(), "first contributor validation failed");
        auto admitted = scene_adopt::admitScenePayload(first, engine.config().quality.refractionEnabled,
            engine.config().maxSceneAdoptionPayloadBytes, {16, 16384});
        require(admitted.textureInputs.size() == 2 && !admitted.textureInputs[0].probe.valid,
                "prepared contributor did not use payload admission");
        first = {};
        require(!scene::validateScene(second).hasErrors(), "second contributor validation failed");
        (void)scene_adopt::admitScenePayload(second, engine.config().quality.refractionEnabled,
            engine.config().maxSceneAdoptionPayloadBytes, {16, 16384});
        checkPrepared(second, true);
    }
    host.drainRetiredHandles(engine);
    check(host, 81, true);
    const auto pending = host.pendingRetirementCount();
    const auto adopted = engine.adoptCalls;
    const auto rejected = [&] {
        check(host, 81, true);
        require(host.pendingRetirementCount() == pending && engine.adoptCalls == adopted,
                "preparation failure changed adoption or retirement");
        require(store.entryCount() == entries && store.totalBytes() == bytes && store.acquire(sentinel),
                "rejected candidate leaked registrations");
    };
    invalidScene = true;
    throws([&] { host.rebuild(engine, recipe(82)); });
    invalidScene = false; rejected();
    engine.config().maxDecodedTextureBytes = 15;
    throws([&] { host.rebuild(engine, recipe(82)); });
    engine.config().maxDecodedTextureBytes = 16; rejected();
    engine.config().maxConcurrentDecodedTextureBytes = 15;
    throws([&] { host.rebuild(engine, recipe(82)); });
    engine.config().maxConcurrentDecodedTextureBytes = 16; rejected();
    engine.config().maxTexturePreparationWorkspaceBytes = workspace - 1;
    throws([&] { host.rebuild(engine, recipe(82)); });
    engine.config().maxTexturePreparationWorkspaceBytes = workspace; rejected();
    engine.config().maxSceneAdoptionPayloadBytes = 0;
    throws([&] { host.rebuild(engine, recipe(82)); });
    DojoTempleComplexRecipe rejectedComplex; rejectedComplex.seed = 82;
    throws([&] { host.rebuildComplex(engine, rejectedComplex); });
    engine.config().maxSceneAdoptionPayloadBytes = 1024ULL * 1024ULL * 1024ULL; rejected();
    engine.failAdopt = true;
    throws([&] { host.rebuild(engine, recipe(82)); });
    throws([&] { host.rebuildComplex(engine, rejectedComplex); });
    engine.failAdopt = false;
    check(host, 81, true);
    require(engine.adoptCalls == adopted + 2 && host.pendingRetirementCount() == pending && store.entryCount() == entries &&
            store.totalBytes() == bytes && store.acquire(sentinel), "adoption failure leaked candidate");
    corruptTexture = true;
    require(host.rebuild(engine, recipe(83)), "corrupt texture fallback failed");
    corruptTexture = false;
    scene::Scene fallback; host.contribute(fallback); checkPrepared(fallback, true, false);
    require(store.entryCount() == entries && store.totalBytes() == bytes, "fallback leaked candidate");
    engine.config().adoptNormalMeanMips = false;
    require(host.rebuild(engine, recipe(84)), "direction normal rebuild failed");
    scene::Scene direction; host.contribute(direction); checkPrepared(direction, false);
    store.release(sentinel);
}
void failuresAndReplacement() {
    Engine engine;
    SpaceshipDojoRoomHost host;
    require(host.rebuild(engine, recipe(1)), "initial rebuild failed");
    check(host, 1, false);
    failGeneration = true;
    throws([&] { host.rebuild(engine, recipe(2)); });
    failGeneration = false;
    check(host, 1, false); checkContribution(host, 1);
    require(engine.adoptCalls == 1 && host.pendingRetirementCount() == 0, "generation failure changed ownership");
    failStagingAllocation = true;
    throws([&] { host.rebuild(engine, recipe(2)); });
    failStagingAllocation = false;
    check(host, 1, false); checkContribution(host, 1);
    require(host.pendingRetirementCount() == 0, "staging allocation queued active handle");
    engine.failAdopt = true;
    throws([&] { host.rebuild(engine, recipe(2)); });
    engine.failAdopt = false;
    check(host, 1, false); checkContribution(host, 1);
    require(host.pendingRetirementCount() == 0, "adoption failure queued active handle");
    engine.failAllocationOnReturn = true;
    const bool rebuilt = host.rebuild(engine, recipe(2));
    engine.failAllocationOnReturn = false;
    const bool allocationUnused = failNextAllocation;
    failNextAllocation = false;
    require(rebuilt && allocationUnused, "publication allocated after adoption");
    check(host, 2, false);
    require(host.pendingRetirementCount() == 1 && destroyed[1] == 0 && engine.retireCalls == 0,
            "replacement retired old resource early");
    engine.decisions = {Engine::Retirement::Busy};
    host.drainRetiredHandles(engine);
    require(host.pendingRetirementCount() == 1 && destroyed[1] == 0, "busy owner lost");
    host.drainRetiredHandles(engine);
    require(host.pendingRetirementCount() == 0 && destroyed[1] == 1, "retry did not release old owner");
}
void guards() {
    Engine owner;
    SpaceshipDojoRoomHost host;
    require(host.rebuild(owner, recipe(20)), "guard setup failed");
    Engine other;
    alignas(MaterialLibrary) unsigned char tag[sizeof(MaterialLibrary)]{};
    other.materialOwner = reinterpret_cast<MaterialLibrary*>(tag);
    throws([&] { host.rebuild(other, recipe(21)); });
    const auto sameConfig = host.semanticConfig();
    throws([&] { host.configure(other, sameConfig); });
    require(other.adoptCalls == 0, "wrong engine adopted");
    check(host, 20, false);
    owner.frame.active = true;
    throws([&] { host.rebuild(owner, recipe(21)); });
    throws([&] { host.configure(owner, sameConfig); });
    require(owner.adoptCalls == 1, "active frame adopted");
    owner.frame.active = false;
    check(host, 20, false);
}
void complexAndDrain() {
    Engine engine;
    SpaceshipDojoRoomHost host;
    DojoTempleComplexRecipe complex; complex.seed = 10;
    require(host.rebuildComplex(engine, complex), "complex rebuild failed");
    check(host, 10, true);
    complex.seed = 15;
    failGeneration = true;
    throws([&] { host.rebuildComplex(engine, complex); });
    failGeneration = false;
    check(host, 10, true); checkContribution(host, 10);
    engine.failAdopt = true;
    throws([&] { host.rebuildComplex(engine, complex); });
    check(host, 10, true); checkContribution(host, 10);
    throws([&] { host.rebuild(engine, recipe(11)); });
    engine.failAdopt = false;
    check(host, 10, true); checkContribution(host, 10);
    require(host.rebuild(engine, recipe(11)), "complex to single failed");
    complex.seed = 12;
    engine.decisions = {Engine::Retirement::Busy};
    require(host.rebuildComplex(engine, complex), "single to complex failed");
    check(host, 12, true);
    require(host.pendingRetirementCount() == 2 && destroyed[10] == 0 && destroyed[11] == 0,
            "superseded owners lost");
    engine.decisions = {Engine::Retirement::Busy, Engine::Retirement::Busy};
    require(host.rebuild(engine, recipe(14)), "third replacement failed");
    engine.decisions = {Engine::Retirement::Ready, Engine::Retirement::Busy, Engine::Retirement::Throw};
    throws([&] { host.drainRetiredHandles(engine); });
    require(destroyed[10] == 1 && destroyed[11] == 0 && destroyed[12] == 0,
            "drain exception lost survivor");
    engine.decisions = {Engine::Retirement::Ready, Engine::Retirement::Ready};
    host.drainRetiredHandles(engine);
    require(host.pendingRetirementCount() == 0 && destroyed[10] == 1 && destroyed[11] == 1 && destroyed[12] == 1,
            "drain retry lost owner");
    DojoSanctuarySemanticConfig config; config.preset = DojoSanctuaryPreset::CanonicalRoom01; config.seed = 13;
    require(host.configure(engine, config), "configure failed");
    check(host, 13, false);
}
bool near(float a, float b) { return std::abs(a - b) < 0.0001f; }
bool same(const math::vec4& a, const math::vec4& b) {
    for (int i = 0; i < 4; ++i) if (!near(a[i], b[i])) return false;
    return true;
}
bool same(const math::mat4& a, const math::mat4& b) {
    for (int i = 0; i < 4; ++i) if (!same(a[i], b[i])) return false;
    return true;
}
void drawReplay() {
    replayFixture = true;
    Engine engine;
    SpaceshipDojoRoomHost host;
    DojoTempleComplexRecipe complex; complex.seed = 70;
    require(host.rebuildComplex(engine, complex), "draw setup failed");
    DojoSanctuaryDynamicModulation mod;
    mod.crimsonPlasmaPulse = 2.0f; mod.mandalaAngularPhase = .5f;
    mod.monolithHoverOffsetY = 1.25f; mod.karesansuiWavePhase = .4f;
    host.setDynamicModulation(mod);
    const auto world = glm::translate(math::mat4(1), math::vec3(10, 20, 30));
    Drawable full, portal;
    host.draw(full, world);
    Camera camera{};
    require(host.drawPortalCulled(portal, camera, 1.5f, world) == 2, "all-visible room count wrong");
    require(full.calls.size() == 5 && portal.calls.size() == 5, "full/portal draw count wrong");
    const Drawable::Kind kinds[] = {Drawable::Kind::Opaque, Drawable::Kind::Instanced,
        Drawable::Kind::Translucent, Drawable::Kind::TranslucentInstanced, Drawable::Kind::Resident};
    const auto tint = math::vec4(.5f, .6f, .7f, .8f);
    for (std::size_t i = 0; i < 5; ++i) {
        const auto& c = full.calls[i]; const auto& p = portal.calls[i];
        require(c.material == 101 + i && p.material == c.material && c.mesh && p.mesh == c.mesh,
                "source ordinal or mesh/material changed");
        require(c.kind == kinds[i] && p.kind == c.kind, "draw dispatch changed");
        require(same(c.model, p.model) && same(c.tint, p.tint), "full and portal presentation differ");
        require(c.options.features.windSway && !c.options.features.shadows &&
                p.options.features.windSway && !p.options.features.shadows, "typed features lost");
        require(c.options.hasSkinning == (i == 2), "skinning option lost");
        if (i == 0) require(c.options.temporalObject == TemporalObjectId{501, 7}, "rigid temporal identity lost");
        else require(!c.options.temporalObject.valid(), "temporal identity assigned to unsupported draw");
        math::mat4 placement = world;
        if (i == 1) placement = glm::rotate(world, .5f, math::vec3(0, 1, 0));
        if (i == 2) placement = glm::translate(world, math::vec3(0, 1.25f, 0));
        const auto expectedModel = i == 4 ? placement : glm::translate(placement, math::vec3(static_cast<float>(i + 1), 0, 0));
        require(same(c.model, expectedModel), "role transform changed");
        const float scale = i == 0 ? 2.0f : (i == 3 ? 1.0f + .12f * std::sin(.8f) : 1.0f);
        const auto expectedTint = i == 4 ? math::vec4(1) : tint * math::vec4(scale, scale, scale, 1);
        require(same(c.tint, expectedTint), "role tint changed");
        if (i == 1 || i == 3) {
            require(c.instances.size() == 1 && near(c.instances[0].velocity.x, static_cast<float>(i + 1)),
                    "instance data changed");
        }
    }
    const auto& resident = full.calls[4];
    require(resident.buffer && resident.offset == 0 && resident.first == 9 && resident.count == 3 &&
            near(resident.bounds.radius, 5) && resident.chunks.size() == 1 && near(resident.chunks[0].radius, 9),
            "resident range or bounds changed");
    allVisible = false;
    Drawable culled;
    require(host.drawPortalCulled(culled, camera, 1.5f, world) == 1, "culled room count wrong");
    require(culled.calls.size() == 3 && culled.calls[0].material == 101 &&
            culled.calls[1].material == 102 && culled.calls[2].material == 105,
            "visible source range or adjacent collar changed");
    allVisible = true;
    replayFixture = false;
}

}
int main() {
    retainedTextures();
    failuresAndReplacement();
    complexAndDrain();
    guards();
    drawReplay();
    std::cout << "dojo host replacement contract passed\n";
}
