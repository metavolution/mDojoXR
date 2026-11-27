// Actual StaticSceneDrawCache and DrawQueue::drawStaticScene, with host sinks.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

using VkBuffer = std::uintptr_t;
constexpr VkBuffer VK_NULL_HANDLE = 0;
namespace mgfx {
using MaterialHandle = unsigned;
constexpr std::size_t kDefaultDrawItemCapacity = 100;
enum class MaterialExecutionClass { CorePbr, ExtendedPbr };
namespace pbr {
enum class AlphaMode { Opaque, Mask, Blend };
constexpr unsigned kFeatureFlagEmissiveScale = 1;
}
namespace math {
struct vec4 {
    float x, y, z, w;
    explicit vec4(float value = 0) : x(value), y(value), z(value), w(value) {}
    bool operator==(const vec4&) const = default;
    vec4& operator*=(const vec4& rhs) { x*=rhs.x; y*=rhs.y; z*=rhs.z; w*=rhs.w; return *this; }
};
struct mat4 {
    float columns[4][4]{};
    explicit mat4(float v = 0) { for (int i=0; i<4; ++i) columns[i][i]=v; }
    const float* operator[](int i) const { return columns[i]; }
};
struct BoundingSphere { float radius=1; };
struct AffineSphereTransform {};
}
struct MaterialEntry {
    bool live=true, doubleSided=false, alphaTestedShadow=false, usesSceneRefraction=false;
    bool usesSceneDepthWater=false, hasTerrainLayerBindings=false, terrainLayersComplete=false;
    MaterialExecutionClass executionClass=MaterialExecutionClass::CorePbr;
    pbr::AlphaMode alphaMode=pbr::AlphaMode::Opaque;
};
struct MaterialLibrary {
    std::vector<MaterialEntry> desired, frozen;
    std::vector<bool> isFrozen;
    unsigned lookups=0;
    explicit MaterialLibrary(unsigned n) : desired(n), frozen(n), isFrozen(n) {}
    bool isLive(MaterialHandle h) const { return h<desired.size() && desired[h].live; }
    const MaterialEntry& getForDraw(MaterialHandle h) {
        ++lookups;
        if (!isFrozen.at(h)) { frozen[h]=desired[h]; isFrozen[h]=true; }
        return frozen[h];
    }
    void beginFrame() { std::fill(isFrozen.begin(), isFrozen.end(), false); lookups=0; }
};
bool mayUseSceneDepthWater(const MaterialEntry& material) { return material.usesSceneDepthWater; }
void requireFiniteTint(const math::vec4& c) {
    if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || !std::isfinite(c.w))
        throw std::invalid_argument("tint");
}
namespace detail { void requireFinite(float x, const char*) {
    if (!std::isfinite(x)) throw std::invalid_argument("nonfinite");
} }
namespace scene { class StaticSceneDrawCache; struct SceneHandle; }
class DrawQueue {
public:
    struct StaticWorldBounds {
        math::mat4 m_placement{}; math::BoundingSphere m_local{}, m_world{};
        VkBuffer m_instanceBuffer=0; bool m_valid=false, m_initialized=false;
    };
    struct Item {
        MaterialHandle material=0; math::vec4 baseColorTint{1}, extraData{};
        math::mat4 groupModel{1}; math::BoundingSphere bounds{}, worldBounds{};
        StaticWorldBounds* staticWorldBounds=nullptr;
        VkBuffer instanceBuf=1, dynamicVbo=0;
        unsigned featureFlags=0;
        bool doubleSided=false, alphaTestedShadow=false, usesRefraction=false, usesSceneDepthWater=false;
        bool hasTerrainLayerBindings=false, terrainLayersComplete=false;
        MaterialExecutionClass executionClass=MaterialExecutionClass::CorePbr;
        bool translucent=false, hasSkinning=false, isCompact=false, isIndirect=false;
        bool boundsContainWorldWind=false, multiDrawPacketEligible=true, worldBoundsValid=true;
    };
    explicit DrawQueue(MaterialLibrary& library) : m_matLib(&library) { m_items.reserve(100); }
    void admitItems(std::size_t n, int, const char*) const {
        if (n>capacity || m_items.size()>capacity-n) throw std::runtime_error("capacity");
    }
    void rollbackItems(std::size_t n) { m_items.resize(n); }
    void prepareItemWorldBounds(Item& item, math::AffineSphereTransform&) { item.worldBounds=item.bounds; }
    void drawStaticScene(scene::StaticSceneDrawCache&, const math::mat4&, const math::vec4&, float);
    MaterialLibrary* m_matLib;
    struct InstanceArena { std::size_t byteOffset=0; };
    std::vector<InstanceArena> m_instanceArenas{{}};
    std::size_t m_currentFrameForArena=0;
    std::vector<Item> m_items;
    std::size_t capacity=100;
};
namespace scene {
struct Buffer { VkBuffer handle() const { return 1; } };
struct Batch {
    unsigned meshIndex=0, materialIndex=0, instanceCount=1;
    bool windSway=false, authoredDoubleSided=false;
    std::vector<math::BoundingSphere> chunkBounds;
};
struct Object { bool staticBatched=true; };
struct SceneHandle {
    std::shared_ptr<Buffer> staticInstanceBuffer=std::make_shared<Buffer>();
    std::vector<Object> objects;
    std::vector<Batch> staticOpaqueBatches;
    std::vector<std::shared_ptr<int>> meshes{std::make_shared<int>(1)};
    std::vector<MaterialHandle> materials;
};
#include "actual_cache.inc"
unsigned submissions=0;
int failAfter=-1;
void drawSceneHandle(DrawQueue& q, const SceneHandle& s, const math::mat4& placement,
                     const math::vec4& tint=math::vec4(1), float=1) {
    ++submissions;
    for (const auto& batch : s.staticOpaqueBatches) {
        if (failAfter == 0) throw std::runtime_error("injected");
        if (failAfter > 0) --failAfter;
        const auto handle=s.materials[batch.materialIndex];
        const auto& material=q.m_matLib->getForDraw(handle);
        DrawQueue::Item item{};
        item.material=handle; item.groupModel=placement; item.baseColorTint=tint;
        item.doubleSided=batch.authoredDoubleSided || material.doubleSided;
        item.alphaTestedShadow=material.alphaTestedShadow; item.usesRefraction=material.usesSceneRefraction;
        item.usesSceneDepthWater=material.usesSceneDepthWater; item.executionClass=material.executionClass;
        item.hasTerrainLayerBindings=material.hasTerrainLayerBindings;
        item.terrainLayersComplete=material.terrainLayersComplete;
        q.m_items.push_back(item);
    }
}
}
#include "actual_replay.inc"
}

int main() try {
    using namespace mgfx;
    auto check=[](bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); };
    auto rejects=[&](auto&& f) { try { f(); } catch (const std::exception&) { return true; } return false; };
    MaterialLibrary library(2); DrawQueue queue(library); scene::SceneHandle source;
    source.materials={0,1}; source.staticOpaqueBatches.resize(3);
    source.staticOpaqueBatches[0].authoredDoubleSided=true;
    source.staticOpaqueBatches[2].materialIndex=1;
    scene::StaticSceneDrawCache cache(source);
    const math::mat4 placement(1); const math::vec4 tint(1);
    queue.drawStaticScene(cache,placement,tint,1);
    check(scene::submissions==1 && cache.cachedItemCount()==3,"cold submission");
    queue.m_items.clear(); library.beginFrame();
    queue.drawStaticScene(cache,placement,tint,1);
    check(scene::submissions==1 && library.lookups==2 && queue.m_items[0].doubleSided,
          "warm replay or authored sidedness caused cache miss");
    library.desired[0].hasTerrainLayerBindings=true;
    library.desired[0].executionClass=MaterialExecutionClass::ExtendedPbr;
    queue.m_items.clear(); queue.drawStaticScene(cache,placement,tint,1);
    check(scene::submissions==1 && !queue.m_items[0].hasTerrainLayerBindings,"mid-frame freeze");
    queue.m_items.clear(); library.beginFrame(); queue.drawStaticScene(cache,placement,tint,1);
    check(scene::submissions==2 && queue.m_items[0].hasTerrainLayerBindings,"next-frame rebuild");
    queue.m_items.clear(); library.beginFrame(); queue.capacity=2;
    check(rejects([&]{queue.drawStaticScene(cache,placement,tint,1);}) && queue.m_items.empty() &&
          library.lookups==0 && cache.cachedItemCount()==3,"capacity mutation");
    queue.capacity=100; library.desired[0].live=false;
    check(rejects([&]{queue.drawStaticScene(cache,placement,tint,1);}) && queue.m_items.empty(),"released admission");
    library.desired[0].live=true; library.desired[0].alphaMode=pbr::AlphaMode::Blend;
    library.beginFrame();
    check(rejects([&]{queue.drawStaticScene(cache,placement,tint,1);}) && queue.m_items.empty(),"blend admission");
    library.desired[0].alphaMode=pbr::AlphaMode::Opaque; library.beginFrame();
    queue.m_items.push_back({}); scene::failAfter=1;
    check(rejects([&]{queue.drawStaticScene(cache,math::mat4(2),tint,1);}) && queue.m_items.size()==1,
          "cold failure did not roll back");
    scene::failAfter=-1; queue.m_items.clear(); library.beginFrame();
    scene::StaticSceneDrawCache fallback(source, false);
    library.desired[1].alphaMode=pbr::AlphaMode::Blend;
    check(rejects([&]{queue.drawStaticScene(fallback,placement,tint,1);}) && queue.m_items.empty(),
          "non-cacheable static blend admission");
    library.desired[1].alphaMode=pbr::AlphaMode::Opaque; library.desired.resize(1); library.beginFrame();
    check(rejects([&]{queue.drawStaticScene(cache,placement,tint,1);}) && queue.m_items.empty(),
          "missing static material admission");
    std::cout << "static scene material snapshot checks passed\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
