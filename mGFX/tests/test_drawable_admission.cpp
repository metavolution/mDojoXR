// Actual production method bodies; native allocation, graph recording and sinks are doubles.
#include "mgfx/RenderBufferView.h"
#include "mgfx/math/Types.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/IndirectDrawBatches.h"
#include "mgfx/IndirectDrawRecordingPolicy.h"
#include "mgfx/DrawCapacity.h"
#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchema.h"
#include <algorithm>
#include <array>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mgfx {
using MaterialHandle = std::uint32_t;
constexpr std::uint8_t kDrawViewAll = 15;
struct TemporalObjectId { std::uint64_t id = 1, revision = 1; bool valid() const { return id != 0; } };
enum class MaterialExecutionClass { CorePbr };
struct MaterialEntry {
    unsigned refCount = 0;
    bool doubleSided = false, alphaTestedShadow = false, usesSceneRefraction = false;
    bool hasTerrainLayerBindings = false, terrainLayersComplete = false;
    MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
    std::uint32_t publishedTextureFlags = 0;
};
class MaterialLibrary {
public:
    std::vector<MaterialEntry> m_materials{{1}, {0}};
    unsigned drawLookups = 0;
    std::size_t count() const { return m_materials.size(); }
    const MaterialEntry& getForDraw(MaterialHandle material) { ++drawLookups; return m_materials.at(material); }
#include "live_bodies.inc"
};
#include "queue_free_bodies.inc"
namespace vk {
struct Device {
    bool multiDraw = false;
    VkPhysicalDeviceProperties facts{};
    Device() { facts.limits.maxDrawIndirectCount = 65535; }
    VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
    bool supportsMultiDrawIndirect() const { return multiDraw; }
    const auto& properties() const { return facts; }
};
struct Context { Device dev; Device& device() { return dev; } };
struct Buffer {
    VkDeviceSize size() const { return 4096; }
    bool belongsTo(Context&) const { return true; }
};
struct Vertex { float values[24]; };
struct WaterVertex { float values[24]; }; // Only role-sized storage is tested, not GPU vertex ABI.
enum class MeshVertexFormat { Canonical, Water };
struct Mesh {
    MeshVertexFormat format = MeshVertexFormat::Canonical;
    bool buffers = true;
    std::vector<int> parts{1};
    std::shared_ptr<Buffer> owner = std::make_shared<Buffer>();
    MeshVertexFormat vertexFormat() const { return format; }
    bool hasBuffers() const { return buffers; }
    bool ownsBuffers() const { return true; }
    const auto& chunks() const { return parts; }
    auto vertexBufferOwner() const { return owner; }
    auto indexBufferOwner() const { return owner; }
    unsigned vertexCount() const { return 3; }
    unsigned indexCount() const { return 3; }
    unsigned vertexStride() const { return sizeof(Vertex); }
    math::BoundingSphere bounds() const { return {}; }
};
struct GraphState { VkImageLayout layout; VkPipelineStageFlags2 stage; VkAccessFlags2 access; unsigned queue; };
struct RenderGraph {
    unsigned reads = 0;
    int registerBuffer(std::string_view, VkBuffer, GraphState, unsigned, VkDeviceSize) { return 0; }
    RenderGraph& addPass(const std::string&) { return *this; }
    RenderGraph& readBuffer(int, VkPipelineStageFlags2, VkAccessFlags2) { ++reads; return *this; }
    template<class F> RenderGraph& execute(F) { return *this; }
    void build() {}
};
}
class MeshPass {
public:
    vk::Context* m_ctx;
    struct { IndirectDrawRecordingPolicy indirectDrawRecording; } m_cfg;
#include "mesh_declarations.inc"
};
#include "mesh_bodies.inc"
struct Loop { bool active = true; bool frameActive() const { return active; } };
class Engine {
public:
    vk::Context ctx;
    Loop loop;
    MaterialLibrary library;
    bool hasMaterials = true;
    unsigned retentions = 0, retainAttempts = 0, refuseAt = 0;
    std::uint64_t attempt = 7;
    std::vector<std::shared_ptr<const void>> owners;
    std::vector<std::function<void(vk::RenderGraph&)>> passes;
    MaterialLibrary* materials() { return hasMaterials ? &library : nullptr; }
    vk::Context& context() { return ctx; }
    Loop& frameLoop() { return loop; }
    std::uint64_t activeFrameAttempt() const { return attempt; }
    unsigned activeFrameIndex() const { return 0; }
    bool retainFramePayloadResources(std::shared_ptr<const void> owner, std::uint64_t) {
        if (++retainAttempts == refuseAt) return false;
        ++retentions; owners.push_back(std::move(owner)); return true;
    }
    template<class F> void deferGraphPass(F f) { passes.emplace_back(std::move(f)); }
};
// Friend named in the real immutable view header. Only the fixture creates views.
class FrameSlotBufferCache {
public:
    struct Publication {
        std::uint64_t generation = 1, readAttempt = 0;
        VkDeviceSize bytes = 4096;
        VkPipelineStageFlags2 stage = 0;
        VkAccessFlags2 access = 0;
    };
    static RenderBufferView view(Engine& engine, Publication& publication, RenderBufferRole role,
                                 std::uint64_t elements = 8) {
        RenderBufferView v;
        v.role_ = role; v.engine_ = &engine; v.device_ = engine.context().device().logical();
        v.attempt_ = engine.attempt; v.frameSlot_ = 0; v.generation_ = publication.generation;
        v.liveGeneration_ = &publication.generation; v.liveBytes_ = &publication.bytes;
        v.buffer_ = reinterpret_cast<VkBuffer>(&publication);
        v.bytes_ = elements * RenderBufferView::elementSize(role);
        if (elements > 8) publication.bytes = std::max(publication.bytes, v.bytes_);
        v.resourceName_ = "fixture"; v.owner_ = std::make_shared<int>(1); v.retainedBytes_ = v.bytes_;
        v.readAttempt_ = &publication.readAttempt; v.readStage_ = &publication.stage;
        v.readAccess_ = &publication.access;
        return v;
    }
    static void empty(RenderBufferView& v) { v.bytes_ = 0; }
};
bool finiteAffine(const math::mat4&) { return true; }
bool finiteVector(const math::vec4&) { return true; }
class DrawQueue {
public:
    struct Item {
        const vk::Mesh* mesh = nullptr;
        MaterialHandle material = 0;
        math::mat4 groupModel{1}; math::vec4 baseColorTint{1}, extraData{0};
        pbr::RenderMode renderMode = pbr::RenderMode::Full;
        std::uint32_t featureFlags = 0, instanceCount = 0, firstIndex = 0, indexCount = 0;
        VkBuffer instanceBuf = VK_NULL_HANDLE, indirectBuf = VK_NULL_HANDLE;
        VkDeviceSize instanceOffset = 0, indirectOffset = 0;
        std::uint32_t indirectDrawCount = 0, indirectStride = 0, firstInstance = 0;
        bool translucent = false, usesRefraction = false, usesSceneDepthWater = false, doubleSided = false,
             alphaTestedShadow = false, isCompact = false, hasSkinning = false,
             isIndirect = false, nonIndexedIndirect = false, externalInstanceStream = false,
             cullingEligible = true, boundsContainWorldWind = false, worldBoundsValid = false,
             hasTerrainLayerBindings = false, terrainLayersComplete = false;
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        math::BoundingSphere bounds{}, worldBounds{};
    };
    struct MaterialDrawTraits {
        bool doubleSided = false, alphaTestedShadow = false, usesSceneRefraction = false,
             usesSceneDepthWater = false;
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        bool hasTerrainLayerBindings = false, terrainLayersComplete = false;
    };
    std::vector<Item> m_items;
    std::size_t m_drawItemCapacity = 1;
    MaterialLibrary* m_matLib;
    MeshPass* m_meshPass;
    unsigned m_maxTemporalInstancesPerFrame = 16, m_currentFrameForArena = 0;
    struct Pose {};
    std::vector<Pose> m_temporalInstancePoses;
    struct Arena { VkDeviceSize byteOffset = 0, capacity = 4096; };
    std::vector<Arena> m_instanceArenas{{}};
    bool translucentAccepted = true;
    VkBuffer lastVertices = VK_NULL_HANDLE, lastCommands = VK_NULL_HANDLE;
    bool lastTranslucent = false;
    DrawQueue(MaterialLibrary* lib, MeshPass* pass) : m_matLib(lib), m_meshPass(pass) { m_items.reserve(m_drawItemCapacity); }
    template<class... T> void draw(T&&...) { m_items.emplace_back(); }
    template<class... T> void drawTranslucent(T&&...) { m_items.emplace_back(); }
    template<class... T> void drawExternalInstanced(T&&...) { m_items.emplace_back(); }
    template<class... T> void drawExternalCompactInstanced(T&&...) { m_items.emplace_back(); }
    template<class... T> void drawExternalVertexStream(T&&...) { m_items.emplace_back(); }
    template<class... T> bool drawExternalTranslucentVertexStream(T&&...) { m_items.emplace_back(); return true; }
    template<class... T> bool drawTemporalInstances(T&&...) { m_items.emplace_back(); return true; }
    void drawExternalVertexIndirect(MaterialHandle material, VkBuffer vertices, VkDeviceSize vo,
        VkBuffer commands, VkDeviceSize co, const math::BoundingSphere& bounds,
        const math::mat4& model, const math::vec4& tint, pbr::RenderMode mode,
        std::uint32_t flags, bool ds, const math::vec4& extra) {
        lastVertices = vertices; lastCommands = commands; lastTranslucent = false;
        Item i; i.material = material; i.indirectOffset = co; i.instanceOffset = vo;
        i.bounds = bounds; i.groupModel = model; i.baseColorTint = tint; i.renderMode = mode;
        i.featureFlags = flags; i.doubleSided = ds; i.extraData = extra;
        m_items.push_back(i);
    }
    template<class... T> bool drawExternalTranslucentVertexIndirect(T&&... args) {
        if (!translucentAccepted) return false;
        drawExternalVertexIndirect(std::forward<T>(args)...); lastTranslucent = true; return true;
    }
#include "queue_declarations.inc"
};
class Drawable {
public:
    Engine* m_engine;
    DrawQueue* m_dq;
#include "draw_declarations.inc"
};
#include "view_bodies.inc"
#include "queue_bodies.inc"
#include "draw_bodies.inc"
} // namespace mgfx

namespace {
using namespace mgfx;
unsigned checks = 0;
void check(bool ok, const char* message) { ++checks; if (!ok) throw std::runtime_error(message); }
struct Fixture {
    Engine e;
    MeshPass pass{&e.ctx, {}};
    DrawQueue q{&e.library, &pass};
    Drawable d{&e, &q};
    FrameSlotBufferCache::Publication vp, cp;
    RenderBufferView vertices = FrameSlotBufferCache::view(e, vp, RenderBufferRole::Vertices);
    RenderBufferView command = FrameSlotBufferCache::view(e, cp, RenderBufferRole::DrawIndirect);
    std::shared_ptr<vk::Mesh> mesh = std::make_shared<vk::Mesh>();
    math::mat4 model{2}; math::vec4 tint{0.2f, 0.3f, 0.4f, 0.5f}, extra{3, 4, 5, 6};
    bool indirect(bool translucent, MaterialHandle material = 0) {
        const auto method = translucent ? &Drawable::tryDrawTranslucentVertexIndirect : &Drawable::tryDrawVertexIndirect;
        return (d.*method)(material, vertices, command, {}, model, tint, pbr::RenderMode::Unlit, 37, true, extra);
    }
    bool indexed(bool owning, bool compact = false, MaterialHandle material = 0,
                 std::uint32_t count = 2, std::uint32_t first = 2,
                 std::uint64_t commandElements = 8) {
        auto instances = FrameSlotBufferCache::view(e, vp, compact ? RenderBufferRole::CompactInstances : RenderBufferRole::Instances);
        auto commands = FrameSlotBufferCache::view(e, cp, RenderBufferRole::DrawIndexedIndirect, commandElements);
        if (owning) return d.tryDrawIndexedIndirect(mesh, material, instances, 1, 3, commands, first, count,
            model, tint, pbr::RenderMode::Unlit, 37, true, extra);
        return d.tryDrawIndexedIndirect(*mesh, material, instances, 1, 3, commands, first, count,
            model, tint, pbr::RenderMode::Unlit, 37, true, extra);
    }
    bool checked(unsigned route, MaterialHandle material) {
        auto instances = FrameSlotBufferCache::view(e, vp, RenderBufferRole::Instances);
        const std::array<vk::InstanceData, 1> poses{};
        const std::array<TemporalObjectId, 1> ids{};
        switch (route) {
        case 0: return d.tryDrawMesh(mesh, material, model, tint, pbr::RenderMode::Full, 0, false, false, extra, {});
        case 1: return d.tryDrawTranslucentMesh(mesh, material, model, tint, pbr::RenderMode::Full, 0, false, false, extra, {});
        case 2: return d.tryDrawInstanceStream(mesh, material, instances, 0, 1, model, tint, pbr::RenderMode::Full, 0, false, extra, 1);
        case 3: return d.tryDrawTemporalInstances(mesh, material, poses, ids, model, tint, false);
        case 4: return d.tryDrawVertexStream(mesh, material, vertices, model, tint, pbr::RenderMode::Full, 0, false, extra);
        case 5: return d.tryDrawTranslucentVertexStream(mesh, material, vertices, model, tint, pbr::RenderMode::Full, 0, false, extra);
        case 6: return indirect(false, material);
        case 7: return indirect(true, material);
        default: return indexed(route == 9, false, material);
        }
    }
    void noEffects(const char* reason) {
        check(e.retentions == 0 && e.retainAttempts == 0 && e.passes.empty() && q.m_items.empty()
            && vp.readAttempt == 0 && cp.readAttempt == 0 && vp.stage == 0 && cp.stage == 0
            && vp.access == 0 && cp.access == 0 && e.library.drawLookups == 0, reason);
    }
    void rawIndexed(VkDeviceSize offset, std::uint32_t count, std::uint32_t stride) {
        q.drawExternalIndexedIndirect(*mesh, 0, reinterpret_cast<VkBuffer>(1), offset, count, stride,
            reinterpret_cast<VkBuffer>(2), 0, model, tint, pbr::RenderMode::Full,
            0, false, false, extra, false);
    }
};
}

int main() try {
    using namespace mgfx;
    for (bool translucent : {false, true}) {
        for (bool invalidCommand : {true, false}) for (unsigned fault = 0; fault < 7; ++fault) {
            Fixture f;
            auto& view = invalidCommand ? f.command : f.vertices;
            auto& publication = invalidCommand ? f.cp : f.vp;
            Engine foreign;
            switch (fault) {
            case 0: ++publication.generation; break;
            case 1: view = FrameSlotBufferCache::view(foreign, publication, view.role()); break;
            case 2: ++f.e.attempt; break;
            case 3: f.e.loop.active = false; break;
            case 4: publication.bytes = 0; break;
            case 5: FrameSlotBufferCache::empty(view); break;
            default: view = FrameSlotBufferCache::view(f.e, publication, RenderBufferRole::IndexBuffer); break;
            }
            check(!f.indirect(translucent), "invalid indirect input admitted");
            f.noEffects(invalidCommand ? "invalid command prepared resources" : "invalid vertices prepared resources");
        }
        Fixture f;
        check(f.indirect(translucent), "valid indirect draw refused");
        check(f.e.retentions == 2 && f.e.passes.size() == 2 && f.q.m_items.size() == 1, "valid stream preparation changed");
        const auto& item = f.q.m_items.back();
        check(item.groupModel == f.model && item.baseColorTint == f.tint && item.extraData == f.extra
            && item.featureFlags == 37 && item.doubleSided && item.renderMode == pbr::RenderMode::Unlit
            && item.instanceOffset == 0 && item.indirectOffset == 0 && f.q.lastTranslucent == translucent
            && f.q.lastVertices == reinterpret_cast<VkBuffer>(&f.vp)
            && f.q.lastCommands == reinterpret_cast<VkBuffer>(&f.cp),
            "valid indirect payload changed");
        vk::RenderGraph graph;
        for (auto& pass : f.e.passes) pass(graph);
        check(graph.reads == 2 && f.vp.readAttempt == f.e.attempt && f.cp.readAttempt == f.e.attempt
            && f.vp.stage == VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT && f.cp.stage == VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            "stream read declarations changed");
        Fixture budget; budget.e.refuseAt = 2;
        check(!budget.indirect(translucent) && budget.q.m_items.empty() && budget.e.retentions == 1
            && budget.e.passes.size() == 1, "budget refusal lost allowed partial preparation");
    }
    Fixture refused; refused.q.translucentAccepted = false;
    check(!refused.indirect(true) && refused.q.m_items.empty(), "translucent queue refusal ignored");
    for (unsigned route = 0; route < 10; ++route) {
        for (unsigned bad = 0; bad < 3; ++bad) {
            Fixture f;
            if (bad == 2) { f.e.hasMaterials = false; f.q.m_matLib = nullptr; }
            check(!f.checked(route, bad == 1 ? 100 : 1), bad == 0 ? "released material admitted" : "invalid material admitted");
            f.noEffects("material rejection prepared resources");
        }
        Fixture f;
        check(f.checked(route, 0) && f.q.m_items.size() == 1, "live material draw refused");
        Fixture reused; reused.e.library.m_materials[1].refCount = 1;
        check(reused.checked(route, 1), "live recycled numeric slot rejected");
    }
    for (bool owning : {false, true}) {
        for (unsigned bad = 0; bad < 4; ++bad) {
            Fixture f;
            if (bad == 0) f.mesh->format = vk::MeshVertexFormat::Water;
            if (bad == 1) f.mesh->parts.clear();
            if (bad == 2) f.mesh->buffers = false;
            if (bad == 3) f.cp.bytes = 0;
            check(!f.indexed(owning), "unsupported indexed topology admitted");
            f.noEffects("indexed rejection prepared resources");
        }
        for (bool compact : {false, true}) {
            Fixture f;
            std::weak_ptr<vk::Mesh> weak = f.mesh;
            check(f.indexed(owning, compact) && f.q.m_items.size() == 1, "valid indexed input refused");
            const auto& i = f.q.m_items.back();
            check(i.isCompact == compact && i.indirectOffset == 2 * sizeof(VkDrawIndexedIndirectCommand)
                && i.instanceOffset == RenderBufferView::elementSize(compact ? RenderBufferRole::CompactInstances : RenderBufferRole::Instances)
                && i.indirectDrawCount == 2 && i.groupModel == f.model && i.baseColorTint == f.tint,
                "indexed stream selection changed");
            f.mesh.reset();
            check(weak.expired() != owning, "indexed borrowed/shared ownership changed");
        }
    }
    for (unsigned bad = 0; bad < 3; ++bad) {
        Fixture f;
        if (bad == 0) f.mesh->format = vk::MeshVertexFormat::Water;
        if (bad == 1) f.mesh->parts.clear();
        if (bad == 2) f.mesh->buffers = false;
        f.q.drawExternalIndexedIndirect(*f.mesh, 0, reinterpret_cast<VkBuffer>(1), 0, 1, 20,
            reinterpret_cast<VkBuffer>(2), 0, f.model, f.tint, pbr::RenderMode::Full, 0, false, false, f.extra, false);
        check(f.q.m_items.empty(), "raw queue admitted unsupported topology");
    }
    // Device capabilities are controlled facts; capacity resolution, interval
    // checks and admission ordering are the actual production implementations.
    struct CapacityCase {
        bool context, multiDraw;
        std::uint32_t maximum, calls, capacity;
    };
    constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
    const std::array cases{
        CapacityCase{true, false, 65535, 4096, 4096},
        CapacityCase{true, true, 2, 4096, 8192},
        CapacityCase{true, false, 2, 3, 3},
        CapacityCase{true, true, 2, 3, 6},
        CapacityCase{true, true, 2, 0, 0},
        CapacityCase{true, true, 0, 4096, 0},
        CapacityCase{true, false, 0, 4096, 0},
        CapacityCase{false, true, 2, 4096, 0},
        CapacityCase{true, true, maxCount, 2, maxCount},
        CapacityCase{true, true, maxCount, maxCount, maxCount},
    };
    auto configure = [](Fixture& f, const CapacityCase& c) {
        f.pass.m_ctx = c.context ? &f.e.ctx : nullptr;
        f.e.ctx.dev.multiDraw = c.multiDraw;
        f.e.ctx.dev.facts.limits.maxDrawIndirectCount = c.maximum;
        f.pass.m_cfg.indirectDrawRecording.maxCallsPerBatch = c.calls;
    };
    for (const auto& c : cases) {
        Fixture policy; configure(policy, c);
        check(policy.pass.indirectDrawCountLimit() == c.capacity, "device-qualified capacity changed");
        for (bool owning : {false, true}) for (bool compact : {false, true}) {
            if (c.capacity) {
                Fixture f; configure(f, c);
                check(f.indexed(owning, compact, 0, c.capacity, 2, std::uint64_t{c.capacity} + 2),
                      "exact-capacity checked draw refused");
                check(f.q.m_items.size() == 1 && f.q.m_items[0].indirectDrawCount == c.capacity
                    && f.q.m_items[0].indirectOffset == 2 * sizeof(VkDrawIndexedIndirectCommand)
                    && f.e.retentions == (owning ? 3U : 2U) && f.e.passes.size() == 2
                    && f.e.library.drawLookups == 1,
                      "exact-capacity checked draw truncated or changed preparation");
            }
            if (c.capacity < maxCount) {
                Fixture f; configure(f, c);
                const auto refusedCount = c.capacity + 1;
                check(!f.indexed(owning, compact, 0, refusedCount, 2, std::uint64_t{refusedCount} + 2),
                      "over-capacity checked draw admitted");
                f.noEffects("capacity rejection prepared resources");
            }
        }
        if (c.capacity) {
            Fixture f; configure(f, c); f.rawIndexed(0, c.capacity, 20);
            check(f.q.m_items.size() == 1 && f.q.m_items[0].indirectDrawCount == c.capacity
                && f.e.library.drawLookups == 1, "exact-capacity raw draw changed");
        }
        Fixture raw; configure(raw, c);
        raw.rawIndexed(0, c.capacity < maxCount ? c.capacity + 1 : 0, 20);
        raw.noEffects("raw indexed refusal changed");
    }
    for (bool owning : {false, true}) {
        Fixture missing; missing.q.m_meshPass = nullptr;
        check(!missing.indexed(owning), "missing recorder admitted checked draw");
        missing.noEffects("missing recorder prepared resources");
        missing.rawIndexed(0, 1, 20);
        missing.noEffects("missing recorder admitted raw draw");
        for (const auto range : {std::pair{maxCount, 1U}, std::pair{7U, 2U}, std::pair{0U, 0U}}) {
            Fixture f;
            check(!f.indexed(owning, false, 0, range.second, range.first), "invalid checked range admitted");
            f.noEffects("invalid checked range prepared resources");
        }
    }
    constexpr auto maxOffset = std::numeric_limits<VkDeviceSize>::max();
    struct Interval { VkDeviceSize offset; std::uint32_t count, stride; bool valid; };
    const std::array intervals{
        Interval{2, 1, 20, false}, Interval{0, 2, 16, false}, Interval{0, 2, 22, false},
        Interval{maxOffset - 3, 1, 0, false}, Interval{maxOffset - 35, 2, 32, false},
        Interval{0, 0, 20, false}, Interval{0, 1, 1, true}, Interval{0, 2, 0, true},
        Interval{maxOffset - 55, 2, 32, true}, Interval{VkDeviceSize{1} << 33, 2, 32, true},
    };
    for (const auto& i : intervals) {
        Fixture f;
        check(f.q.canDrawIndexedIndirect(i.offset, i.count, i.stride) == i.valid,
              "indexed interval preflight changed");
        f.noEffects("pure indexed preflight caused effects");
        f.rawIndexed(i.offset, i.count, i.stride);
        if (!i.valid) f.noEffects("raw indexed interval refusal changed");
        else check(f.q.m_items.size() == 1 && f.e.library.drawLookups == 1
            && f.q.m_items[0].indirectOffset == i.offset && f.q.m_items[0].indirectStride == i.stride
            && f.q.m_items[0].indirectDrawCount == i.count, "raw indexed interval payload changed");
    }
    std::cout << checks << " actual-body draw admission checks passed\n";
    return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
