// Device-free exercise of the real frame classifier and specialization maps.
#include "mgfx/FrameDrawIndex.h"
#include "FragmentOutputSpecialization.h"
#include "mgfx/vk/XRSwapchain.h"

#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// Construct real Mesh objects with fixture-only, non-GPU backing. Production
// constructors require a live Vulkan context; these objects exercise only
// vertexFormat() and the frame classifier, never buffer or draw operations.
namespace mgfx::vk {
Context::Context(const CreateInfo&) {}
Context::~Context() = default;
Window::~Window() = default;
XRContext::~XRContext() = default;
Instance::~Instance() = default;
Surface::~Surface() = default;
Device::~Device() = default;
XRSwapchain::~XRSwapchain() = default;
Buffer::~Buffer() = default;
Mesh::Mesh(Context&, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
           std::uint32_t vertices, std::uint32_t indices,
           const math::BoundingSphere& bounds, MeshVertexFormat format)
    : m_vbo(std::move(vbo)), m_ibo(std::move(ibo)), m_vertexCount(vertices),
      m_indexCount(indices), m_bounds(bounds), m_vertexFormat(format) {}
}

namespace {
using namespace mgfx;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void requireEmpty(const FrameDrawIndex& index) {
    for (auto bucket : FrameDrawIndex::opaqueBucketOrder()) {
        require(index.opaqueIndices(OpaqueDrawPhase::Early, bucket).empty(), "early bucket not cleared");
        require(index.opaqueIndices(OpaqueDrawPhase::Late, bucket).empty(), "late bucket not cleared");
        require(!index.opaqueBucketBounds(OpaqueDrawPhase::Early, bucket).hasCullableItems &&
                !index.opaqueBucketBounds(OpaqueDrawPhase::Late, bucket).hasCullableItems,
                "opaque bounds not cleared");
    }
    for (auto bucket : FrameDrawIndex::shadowBucketOrder()) {
        require(index.shadowIndices(bucket).empty(), "shadow bucket not cleared");
        require(!index.shadowBucketBounds(bucket).hasCullableItems, "shadow bounds not cleared");
    }
    require(index.translucentIndices().empty(), "translucent bucket not cleared");
    require(!index.translucentBucketBounds().hasCullableItems, "translucent bounds not cleared");
    require(index.genericCullingIndices().empty(), "culling bucket not cleared");
    const auto culling = index.cullingAdmission();
    require(culling.capacity == 0 && culling.admittedIndirectDraws == 0 &&
            culling.directFallbackDraws == 0 && !culling.overflowed(), "culling admission not cleared");
    require(!index.hasOpaque() && !index.hasTranslucent() && !index.hasShadowCasters() &&
            !index.hasGenericCulling() && !index.opaqueMayReadClusters() &&
            !index.translucentMayReadClusters() && !index.hasRefractionConsumers() &&
            !index.hasPlanarReflectionConsumers() && !index.hasSurfaceOnlyPlanarConsumers(),
            "demand state not cleared");
    require(index.referencesItems({}), "indexed item reference not cleared");
}

std::uint32_t readWord(const VkSpecializationInfo& info, std::uint32_t id) {
    for (std::uint32_t i = 0; i < info.mapEntryCount; ++i) {
        const auto& entry = info.pMapEntries[i];
        if (entry.constantID != id) continue;
        require(entry.size == sizeof(std::uint32_t), "specialization value is not 32 bits");
        require(entry.offset <= info.dataSize && entry.size <= info.dataSize - entry.offset,
                "specialization value outside borrowed data");
        std::uint32_t word = 0;
        std::memcpy(&word, static_cast<const unsigned char*>(info.pData) + entry.offset, sizeof(word));
        return word;
    }
    throw std::runtime_error("specialization ID missing");
}

void specialization() {
    for (bool hasCurve : {false, true}) for (bool translucent : {false, true})
    for (bool terrain : {false, true}) {
        const auto curve = hasCurve ? std::optional{pbr::TonemapCurve::ACES} : std::nullopt;
        const FragmentOutputSpecialization owner(curve, translucent, terrain);
        const VkSpecializationInfo info = owner.meshInfo();
        require(info.pData && info.pMapEntries, "missing borrowed specialization data");
        require(info.mapEntryCount == 1u + unsigned(hasCurve) + unsigned(terrain), "wrong specialization count");
        require(readWord(info, 0) == (translucent ? VK_TRUE : VK_FALSE), "coverage specialization changed");
        bool sawCurve = false, sawTerrain = false;
        for (std::uint32_t i = 0; i < info.mapEntryCount; ++i) {
            const auto id = info.pMapEntries[i].constantID;
            require(id <= 2, "unexpected specialization ID");
            sawCurve |= id == 1;
            sawTerrain |= id == 2;
        }
        require(sawCurve == hasCurve && sawTerrain == terrain, "incorrect specialization map entries");
        if (hasCurve) require(readWord(info, 1) == static_cast<std::uint32_t>(pbr::TonemapCurve::ACES), "curve changed");
        if (terrain) require(readWord(info, 2) == VK_TRUE, "terrain specialization not true");
        if (hasCurve) {
            const VkSpecializationInfo direct = owner.directInfo();
            require(direct.mapEntryCount == 1 && direct.pMapEntries[0].constantID == 1, "direct specialization changed");
            require(readWord(direct, 1) == static_cast<std::uint32_t>(pbr::TonemapCurve::ACES), "direct curve changed");
        }
    }
}

void admission() {
    vk::Context context;
    vk::Mesh canonical(context, {}, {}, 3, 3, {}, vk::MeshVertexFormat::Canonical);
    vk::Mesh water(context, {}, {}, 3, 3, {}, vk::MeshVertexFormat::Water);
    Drawable::Item valid;
    valid.mesh = &canonical;
    valid.featureFlags = pbr::kFeatureFlagLayeredTerrain;
    valid.executionClass = MaterialExecutionClass::ExtendedPbr;
    valid.hasTerrainLayerBindings = true;
    valid.terrainLayersComplete = true;
    valid.bounds.radius = 1.0f;
    valid.indexCount = 3;
    require(DrawQueue::terrainDrawSupported(valid), "complete canonical terrain rejected");
    FrameDrawIndex enabled(8, 8, true, false, false, true);
    for (const auto mode : {pbr::RenderMode::Full, pbr::RenderMode::DiffuseOnly, pbr::RenderMode::Unlit}) {
        auto item = valid;
        item.renderMode = mode;
        std::vector<Drawable::Item> items{item};
        enabled.rebuild(items);
        const auto bucket = FrameDrawIndex::OpaqueBucket::ExtendedSingleFull;
        require(enabled.opaqueIndices(OpaqueDrawPhase::Early, bucket).size() == 1, "terrain not in extended bucket");
        require(enabled.shadowIndices(FrameDrawIndex::ShadowBucket::FullSingleOpaque).size() == 1, "terrain missing opaque shadow");
    }
    auto noShadows = valid;
    noShadows.featureFlags |= pbr::kFeatureFlagNoShadows;
    require(DrawQueue::terrainDrawSupported(noShadows), "no-shadows terrain rejected");
    noShadows.featureFlags |= pbr::kFeatureFlagReflectionSingleSided;
    require(DrawQueue::terrainDrawSupported(noShadows), "reflection terrain rejected");
    auto external = valid;
    external.externalVertexStream = true;
    external.dynamicVbo = reinterpret_cast<VkBuffer>(std::uintptr_t{1});
    require(DrawQueue::terrainDrawSupported(external), "canonical external terrain stream rejected");
    FrameDrawIndex defaultIndex(8, 8);
    std::vector<Drawable::Item> defaultItems{valid};
    bool defaultRejected = false;
    try { defaultIndex.rebuild(defaultItems); }
    catch (const std::invalid_argument&) { defaultRejected = true; }
    require(defaultRejected, "terrain enabled by default");
    requireEmpty(defaultIndex);

    auto reject = [&](const char* label, Drawable::Item bad, bool capability = true) {
        FrameDrawIndex index(8, 8, true, false, false, capability);
        Drawable::Item ordinary;
        ordinary.mesh = &canonical;
        ordinary.bounds.radius = 1.0f;
        Drawable::Item translucent;
        translucent.translucent = true;
        translucent.usesRefraction = true;
        translucent.featureFlags = pbr::kFeatureFlagRefraction;
        std::vector<Drawable::Item> items{ordinary, translucent, bad};
        bool rejected = false;
        try { index.rebuild(items); } catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected) throw std::runtime_error(std::string("terrain case accepted: ") + label);
        requireEmpty(index);
    };
    reject("default-off", valid, false);
    auto bad = valid; bad.featureFlags = 0; reject("flagless typed", bad);
    bad = valid; bad.terrainLayersComplete = false; reject("partial layers", bad);
    bad = valid; bad.hasTerrainLayerBindings = false; reject("missing layer roles", bad);
    bad = valid; bad.executionClass = MaterialExecutionClass::CorePbr; reject("core material", bad);
    bad = valid; bad.isCompact = true; reject("compact instance", bad);
    bad = valid; bad.mesh = &water; reject("water vertex format", bad);
    bad = valid; bad.mesh = nullptr; reject("missing mesh", bad);
    bad = valid; bad.hasSkinning = true; reject("skinning", bad);
    bad = valid; bad.alphaTestedShadow = true; reject("masked", bad);
    bad = valid; bad.translucent = true; reject("translucent", bad);
    bad = valid; bad.waterVertex = true; reject("water vertex", bad);
    bad = valid; bad.usesSceneDepthWater = true; reject("scene-depth water material", bad);
    bad = valid; bad.usesRefraction = true; reject("refractive material", bad);
    bad = valid; bad.nonIndexedIndirect = true; reject("nonindexed", bad);
    bad = valid; bad.renderMode = pbr::RenderMode::ImplicitGBufferInjection; reject("implicit", bad);
    bad = valid; bad.renderMode = static_cast<pbr::RenderMode>(255); reject("unknown mode", bad);
    for (auto bit : {pbr::kFeatureFlagRefraction, pbr::kFeatureFlagWindSway,
                     pbr::kFeatureFlagSkinning, pbr::kFeatureFlagNativeWaterFoam,
                     pbr::kFeatureFlagOceanMicroNormal, pbr::kFeatureFlagInspectBody}) {
        bad = valid; bad.featureFlags |= bit; reject("conflicting payload flag", bad);
    }
}

void pipelineOptOutAdmission() {
    vk::Context context;
    vk::Mesh mesh(context, {}, {}, 3, 3, {}, vk::MeshVertexFormat::Canonical);
    const auto makeItem = [&] {
        Drawable::Item item;
        item.mesh = &mesh;
        item.bounds.radius = 1.0f;
        item.indexCount = 3;
        return item;
    };
    struct ViewCase { std::uint8_t mask; bool translucent; };
    const ViewCase views[] = {{kDrawViewMain, false},
        {std::uint8_t(kDrawViewMain | kDrawViewShadow), false},
        {kDrawViewShadow, false}, {kDrawViewReflection, false},
        {kDrawViewMain, true}};

    for (bool allowCompact : {false, true}) for (bool allowMask : {false, true})
    for (bool compact : {false, true}) for (bool masked : {false, true})
    for (bool sided : {false, true}) for (bool cullable : {false, true})
    for (auto execution : {MaterialExecutionClass::CorePbr, MaterialExecutionClass::ExtendedPbr,
                           MaterialExecutionClass::OpaqueUnlit})
    for (const auto view : views) {
        FrameDrawIndex index(8, 8, true, false, false, false, allowCompact, allowMask);
        auto item = makeItem();
        item.isCompact = compact;
        item.alphaTestedShadow = masked;
        item.doubleSided = sided;
        item.executionClass = execution;
        item.viewMask = view.mask;
        item.translucent = view.translucent;
        item.cullingEligible = cullable;
        std::vector<Drawable::Item> items{item};
        const bool rejectCompact = compact && !allowCompact;
        const bool rejectMask = !view.translucent && (view.mask & kDrawViewMain) && masked && !allowMask;
        bool rejected = false;
        try { index.rebuild(items, 8); }
        catch (const std::invalid_argument& error) {
            rejected = true;
            const std::string message(error.what());
            require(message.find(rejectCompact ? "compact instance draw" : "main-view masked opaque draw")
                        != std::string::npos, "wrong opt-out rejection");
        }
        require(rejected == (rejectCompact || rejectMask), "incorrect opt-out admission");
        if (rejected) { requireEmpty(index); continue; }
        require(index.referencesItems(items), "admitted index does not reference its frame items");
        const bool mainOpaque = !view.translucent && (view.mask & kDrawViewMain);
        const bool shadow = !view.translucent && (view.mask & kDrawViewShadow);
        require(index.hasOpaque() == mainOpaque && index.hasShadowCasters() == shadow &&
                index.hasTranslucent() == view.translucent, "view classification changed");
        require(index.hasGenericCulling() == (mainOpaque && cullable), "generic culling classification changed");
        require(index.cullingAdmission().admittedIndirectDraws == unsigned(mainOpaque && cullable),
                "wrong culling admission count");
        std::size_t opaqueCount = 0, shadowCount = 0;
        for (auto bucket : FrameDrawIndex::opaqueBucketOrder()) {
            const auto n = index.opaqueIndices(OpaqueDrawPhase::Early, bucket).size();
            opaqueCount += n;
            if (n) {
                const auto key = FrameDrawIndex::opaqueBucketKey(bucket);
                const auto expectedClass = execution == MaterialExecutionClass::OpaqueUnlit && (compact || masked)
                    ? MaterialExecutionClass::CorePbr : execution;
                require(key.executionClass == expectedClass && key.doubleSided == sided &&
                        (expectedClass == MaterialExecutionClass::OpaqueUnlit || key.compact == compact),
                        "opaque classification lost execution class, sidedness or ABI");
                require(index.opaqueIndices(OpaqueDrawPhase::Late, bucket).size() == unsigned(cullable),
                        "late bucket does not follow culling eligibility");
            }
        }
        for (auto bucket : FrameDrawIndex::shadowBucketOrder()) {
            const auto n = index.shadowIndices(bucket).size();
            shadowCount += n;
            if (n) {
                const auto key = FrameDrawIndex::shadowBucketKey(bucket);
                require(key.alphaTested == masked && key.doubleSided == sided && key.compact == compact,
                        "shadow classification lost mask, sidedness or ABI");
            }
        }
        require(opaqueCount == unsigned(mainOpaque) && shadowCount == unsigned(shadow) &&
                index.translucentIndices().size() == unsigned(view.translucent), "wrong bucket membership");
    }

    // Defaults continue to admit compact and masked main-view draws.
    FrameDrawIndex defaults(8, 8);
    auto allowed = makeItem();
    allowed.isCompact = true;
    allowed.alphaTestedShadow = true;
    std::vector<Drawable::Item> defaultsItems{allowed};
    defaults.rebuild(defaultsItems, 8);
    require(defaults.hasOpaque() && defaults.hasGenericCulling() && defaults.hasShadowCasters(),
            "default opt-out values changed existing admission");

    for (bool disableCompact : {false, true}) for (bool disableMask : {false, true}) {
        if (!disableCompact && !disableMask) continue;
        FrameDrawIndex index(8, 8, true, false, false, false, !disableCompact, !disableMask);
        auto opaque = makeItem();
        auto translucent = makeItem();
        translucent.translucent = true;
        translucent.usesRefraction = true;
        translucent.featureFlags = pbr::kFeatureFlagRefraction;
        auto water = translucent;
        water.usesSceneDepthWater = true;
        water.featureFlags |= pbr::kFeatureFlagPlanarReflection | pbr::kFeatureFlagWaterSurfaceOnly;
        std::vector<Drawable::Item> seed{opaque, translucent, water};
        index.rebuild(seed, 8);
        require(index.hasGenericCulling() && index.hasShadowCasters() && index.hasRefractionConsumers() &&
                index.hasPlanarReflectionConsumers() && index.hasSurfaceOnlyPlanarConsumers() &&
                index.opaqueMayReadClusters() && index.translucentMayReadClusters(),
                "recovery fixture did not seed culling, shadow and demand");
        auto invalid = makeItem();
        invalid.isCompact = disableCompact;
        invalid.alphaTestedShadow = !disableCompact && disableMask;
        std::vector<Drawable::Item> attempted{opaque, translucent, water, invalid};
        bool rejected = false;
        try { index.rebuild(attempted, 8); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "late unsupported draw was admitted");
        requireEmpty(index);
        // Attempted items can have been mutated; recovery uses fresh items.
        std::vector<Drawable::Item> recovery{makeItem()};
        index.rebuild(recovery, 8);
        require(index.referencesItems(recovery) && index.hasOpaque() && index.hasShadowCasters() &&
                index.hasGenericCulling() && index.cullingAdmission().admittedIndirectDraws == 1 &&
                !index.hasRefractionConsumers(), "clean rebuild did not recover after refusal");
    }
}
}

int main() {
    try {
        admission();
        specialization();
        pipelineOptOutAdmission();
        std::cout << "terrain and pipeline opt-out admission and specialization passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
